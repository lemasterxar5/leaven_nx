// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "updater.hpp"

#include "../app/install.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/network.hpp>
#include <lsfg/common/sha256.hpp>

#include <switch.h>

#include <cstdint>
#include <span>
#include <utility>
#include <string_view>

namespace leaven::console {
namespace {

namespace network = lsfg::network;
using lsfg::language::english;

constexpr const char* releases = "https://api.github.com/repos/lemasterxar5/leaven_nx/releases?per_page=20";
constexpr std::size_t most_text = 4U << 20U;
constexpr std::size_t most_package = 64U << 20U;

} // namespace

void Updater::fail(std::string why) {
    change([&why](app::UpdateWork& work) {
        work.state = app::UpdateWork::State::failed;
        work.problem = std::move(why);
    });
}

void Updater::check(const bool quiet) {
    if (worker_.busy()) {
        quiet_ = quiet_ && quiet;  // asked for now: it says how it goes
        return;
    }
    worker_.wait();
    quiet_ = quiet;
    change([](app::UpdateWork& work) {
        work = app::UpdateWork{};
        work.state = app::UpdateWork::State::checking;
    });
    const bool started = worker_.start([this] {
        // By itself, it says nothing when there is no internet.
        if (quiet_ && !network::connected()) {
            change([](app::UpdateWork& work) { work = app::UpdateWork{}; });
            return;
        }
        std::string answer;
        if (std::string why = network::fetch(releases, answer, most_text, stop_).problem; !why.empty()) {
            if (quiet_) {
                change([](app::UpdateWork& work) { work = app::UpdateWork{}; });
            } else {
                fail(std::move(why));
            }
            return;
        }
        bool known = false;
        std::optional<app::Release> found = app::newest(answer, known);
        if (!known || !found) {
            fail(english(known ? "There is no published version to install." : "GitHub's answer could not be read."));
            return;
        }
        const bool newer = app::compare_versions(found->version, version_) > 0;
        change([&](app::UpdateWork& work) {
            work.release = std::move(found);
            work.state = newer ? app::UpdateWork::State::available : app::UpdateWork::State::current;
        });
    });
    if (!started) {
        fail(english("There is not enough memory to look."));
    }
}

void Updater::install(const bool saltynx_too) {
    if (worker_.busy()) {
        return;
    }
    worker_.wait();
    quiet_ = false;
    app::Release release;
    {
        const std::lock_guard lock(mutex_);
        if (!work_.release) {
            return;
        }
        release = *work_.release;
        work_.state = app::UpdateWork::State::downloading;
        work_.received = 0;
        work_.total = release.size;
    }
    const bool started = worker_.start([this, release, saltynx_too] {
        std::string package;
        const auto received = [this](const std::size_t size) {
            change([size](app::UpdateWork& work) { work.received = size; });
        };
        if (std::string why = network::fetch(release.url, package, most_package, stop_, received).problem; !why.empty()) {
            fail(std::move(why));
            return;
        }
        const std::span<const std::uint8_t> bytes{reinterpret_cast<const std::uint8_t*>(package.data()), package.size()};
        const lsfg::DigestHex digest = lsfg::to_hex(lsfg::sha256(bytes));
        if ((release.size != 0 && release.size != package.size())
            || (!release.sha256.empty() && release.sha256 != std::string_view{digest.data()})) {
            fail(english("The download is not the published file. Nothing was changed: try again."));
            return;
        }
        change([](app::UpdateWork& work) { work.state = app::UpdateWork::State::installing; });
        const app::Installed result = app::install(bytes, root_, saltynx_too);
        fsdevCommitDevice("sdmc");
        if (!result.done) {
            fail(result.problem);
            return;
        }
        change([&result](app::UpdateWork& work) {
            work.state = app::UpdateWork::State::done;
            work.other_saltynx = result.other_saltynx;
            work.restart = result.saltynx_changed;
        });
    });
    if (!started) {
        fail(english("There is not enough memory to download it."));
    }
}

app::UpdateWork Updater::work() {
    if (worker_.failed()) {
        fail(english("There was not enough memory. Open the homebrew menu by holding R while you open any game, and try again."));
    }
    const std::lock_guard lock(mutex_);
    return work_;
}

std::string Updater::newer() {
    const std::lock_guard lock(mutex_);
    return work_.state == app::UpdateWork::State::available && work_.release ? work_.release->version : std::string{};
}

} // namespace leaven::console
