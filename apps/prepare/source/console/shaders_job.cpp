// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "shaders_job.hpp"

#include "../../../../runtime/plugin/source/sd_card.hpp"
#include "../app/install.hpp"

#include <lsfg/common/cache_pack.hpp>
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/image_graph.hpp>
#include <lsfg/common/language.hpp>
#include <lsfg/common/prepare.hpp>
#include <lsfg/common/sha256.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace leaven::console {
namespace {

using lsfg::language::english;
using lsfg::language::format;

constexpr const char* cache_root = "sdmc:/switch/leaven_nx/cache";

struct Configuration {
    bool performance;
    std::uint32_t flow;
};

// What most games use first: stopped halfway, those can already generate.
constexpr std::array<Configuration, app::Health::configurations> configurations{{
    {true, 4},
    {true, 2},
    {true, 1},
    {true, 3},
    {false, 4},
    {false, 2},
    {false, 1},
    {false, 3},
}};

[[nodiscard]] bool is_for(const lsfg::cache::ManifestHeader& header, const Configuration& wanted) noexcept {
    return ((header.options & 1U) != 0) == wanted.performance && header.flow_numerator == 1U
        && header.flow_denominator == wanted.flow;
}

[[nodiscard]] std::vector<lsfg::cache::ManifestHeader> on_the_card() {
    std::vector<lsfg::cache::ManifestHeader> out;
    for (const std::string& name : lsfg::plugin::sd_card::directories(cache_root)) {
        lsfg::cache::ManifestHeader header;
        if (lsfg::succeeded(lsfg::cache::read_header(std::string(cache_root).append("/").append(name), header))) {
            out.push_back(header);
        }
    }
    return out;
}

[[nodiscard]] std::string words_for(const lsfg::ErrorCode code) {
    switch (code) {
    case lsfg::ErrorCode::out_of_memory:
        return english("There was not enough memory. Open the homebrew menu by holding R while you open any game, and try again.");
    case lsfg::ErrorCode::io_error:
        return english("The card could not be written. Look at the space left on it.");
    default:
        return format(english("leaven_nx cannot read this Lossless.dll (%s). Use version 3.2.2."),
            std::string(lsfg::error_name(code)).c_str());
    }
}

// In words for app.log.
[[nodiscard]] const char* keep_in_one_file() {
    try {
        // As much as the plugin sets aside for them.
        constexpr std::size_t room = 4U << 20U;
        const auto index = std::make_unique<lsfg::cache_pack::Index>();
        std::vector<std::uint8_t> data(room);
        const lsfg::cache_pack::Loaded loaded
            = lsfg::cache_pack::load(lsfg::cache_pack::plain_card(), lsfg::cache_pack::console_places(), *index, data);
        return loaded.from_pack ? "up to date" : loaded.written ? "made" : "not made";
    } catch (const std::bad_alloc&) {
        return "not made, no memory";
    }
}

} // namespace

unsigned prepared_configurations() {
    const std::vector<lsfg::cache::ManifestHeader> found = on_the_card();
    return static_cast<unsigned>(std::count_if(configurations.begin(), configurations.end(), [&found](const Configuration& each) {
        return std::any_of(found.begin(), found.end(), [&each](const lsfg::cache::ManifestHeader& h) { return is_for(h, each); });
    }));
}

void ShadersJob::pack() {
    if (!busy()) {
        worker_.wait();
        static_cast<void>(worker_.start([this] { packed_ = keep_in_one_file(); }));
    }
}

void ShadersJob::start(const bool again) {
    if (busy() && work().state == app::ShaderWork::State::running) {
        return;
    }
    worker_.wait();  // for pack(), a second or two at most
    stop_ = false;
    change([](app::ShaderWork& work) {
        work = app::ShaderWork{};
        work.state = app::ShaderWork::State::running;
        work.doing = english("Reading Lossless.dll");
    });
    if (!worker_.start([this, again] { run(again); })) {
        change([](app::ShaderWork& work) {
            work.state = app::ShaderWork::State::failed;
            work.problem = english("There was not enough memory to start.");
        });
    }
}

void ShadersJob::run(const bool again) {
    std::string problem;
    unsigned done = 0;
    try {
        const std::vector<std::uint8_t> dll = app::read_file(dll_path);
        if (dll.empty()) {
            problem = english("Lossless.dll is not in /switch/leaven_nx/ or cannot be read.");
        } else {
            // Made again at the end, from what there is then.
            static_cast<void>(std::remove(lsfg::cache_pack::console_places().pack));
            const lsfg::Digest hash = lsfg::sha256(dll);
            const std::vector<lsfg::cache::ManifestHeader> before = on_the_card();
            for (const Configuration& each : configurations) {
                if (stop_) {
                    break;
                }
                const bool there = std::any_of(before.begin(), before.end(),
                    [&](const lsfg::cache::ManifestHeader& h) { return is_for(h, each) && h.dll_hash == hash; });
                if (!there || again) {
                    change([&each](app::ShaderWork& work) {
                        work.doing = format(
                            english(each.performance ? "Performance network, flow 1/%u" : "Full network, flow 1/%u"), each.flow);
                        work.modules = 0;
                    });
                    lsfg::prepare::Options options;
                    options.graph.performance = each.performance;
                    options.graph.flow_numerator = 1;
                    options.graph.flow_denominator = each.flow;
                    lsfg::prepare::Result result;
                    lsfg::ErrorCode code = lsfg::prepare::run(dll, options, result, [this](const lsfg::prepare::ModuleReport&) {
                        change([](app::ShaderWork& work) { ++work.modules; });
                    });
                    if (lsfg::succeeded(code)) {
                        const std::string directory = lsfg::prepare::directory_for(cache_root, result);
                        code = lsfg::cache::write(directory, result.contents);
                        // Read back: a game has to find what was made.
                        lsfg::cache::Loaded written;
                        if (lsfg::succeeded(code)
                            && (!lsfg::succeeded(lsfg::cache::read(directory, written))
                                || !lsfg::cache::same_modules(written, result.contents))) {
                            code = lsfg::ErrorCode::io_error;
                        }
                        change([&result](app::ShaderWork& work) {
                            work.modules_each = std::max(1U, static_cast<unsigned>(result.reports.size()));
                        });
                    }
                    if (!lsfg::succeeded(code)) {
                        // The others are tried all the same, unless none can be.
                        problem = problem.empty() ? words_for(code) : problem;
                        if (done == 0) {
                            break;
                        }
                        continue;
                    }
                }
                ++done;
                change([done](app::ShaderWork& work) {
                    work.prepared = done;
                    work.modules = 0;
                });
            }
        }
    } catch (const std::bad_alloc&) {
        problem = words_for(lsfg::ErrorCode::out_of_memory);
    } catch (const std::exception& error) {
        problem = format(english("The shader compiler stopped: %s"), error.what());
    }
    const unsigned on_card = prepared_configurations();
    packed_ = keep_in_one_file();
    change([&](app::ShaderWork& work) {
        work.prepared = on_card;
        work.problem = problem;
        work.doing.clear();
        work.state = problem.empty() ? app::ShaderWork::State::done : app::ShaderWork::State::failed;
    });
}

app::ShaderWork ShadersJob::work() {
    const std::lock_guard lock(mutex_);
    return work_;
}

} // namespace leaven::console
