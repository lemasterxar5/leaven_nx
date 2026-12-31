// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "updater.hpp"

#include "../app/install.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/sha256.hpp>

#include <curl/curl.h>
#include <switch.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace leaven::console {
namespace {

using lsfg::language::english;
using lsfg::language::format;

constexpr const char* releases = "https://api.github.com/repos/lemasterxar5/leaven_nx/releases?per_page=20";
constexpr std::size_t most_text = 4U << 20U;
constexpr std::size_t most_package = 64U << 20U;

} // namespace

struct Updater::Transfer {
    Updater* updater;
    std::string* out;
    std::size_t most;
    bool progress;

    static std::size_t write(char* const data, std::size_t, const std::size_t size, void* const self) {
        auto* const transfer = static_cast<Transfer*>(self);
        if (transfer->out->size() + size > transfer->most) {
            return 0;
        }
        transfer->out->append(data, size);
        if (transfer->progress) {
            transfer->updater->change([transfer](app::UpdateWork& work) { work.received = transfer->out->size(); });
        }
        return size;
    }
    static int going(void* const self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        return static_cast<Transfer*>(self)->updater->stop_ ? 1 : 0;
    }
};

// Empty when it went well; what to tell the player otherwise.
std::string Updater::fetch(const std::string& url, std::string& out, const std::size_t most, const bool progress) {
    CURL* const curl = curl_easy_init();
    if (curl == nullptr) {
        return english("There is not enough memory to use the network.");
    }
    Transfer transfer{this, &out, most, progress};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "leaven_nx");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    // Never without encryption, nor with a certificate nobody vouches for.
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 200L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &Transfer::write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &Transfer::going);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
    const CURLcode code = curl_easy_perform(curl);
    long answer = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &answer);
    curl_easy_cleanup(curl);
    switch (code) {
    case CURLE_OK:
        return {};
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_OPERATION_TIMEDOUT:
        return english("GitHub does not answer. Is the console connected to the internet?");
    case CURLE_HTTP_RETURNED_ERROR:
        return answer == 403 || answer == 429
            ? english("GitHub asks to wait: too many checks from this network. Try again in an hour.")
            : format(english("GitHub answered with an error (%s)."), std::to_string(answer).c_str());
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
        return english("The secure connection could not be checked. Look at the console's date and time.");
    default:
        return format(english("The connection failed: %s."), curl_easy_strerror(code));
    }
}

void Updater::fail(std::string why) {
    change([&why](app::UpdateWork& work) {
        work.state = app::UpdateWork::State::failed;
        work.problem = std::move(why);
    });
}

void Updater::check() {
    if (busy()) {
        return;
    }
    worker_.wait();
    change([](app::UpdateWork& work) {
        work = app::UpdateWork{};
        work.state = app::UpdateWork::State::checking;
    });
    const bool started = worker_.start([this] {
        std::string answer;
        if (std::string why = fetch(releases, answer, most_text, false); !why.empty()) {
            fail(std::move(why));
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
    if (busy()) {
        return;
    }
    worker_.wait();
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
        if (std::string why = fetch(release.url, package, most_package, true); !why.empty()) {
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

} // namespace leaven::console
