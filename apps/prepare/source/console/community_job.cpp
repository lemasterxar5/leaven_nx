// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "community_job.hpp"

#include "network.hpp"

#include <lsfg/common/language.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace leaven::console {
namespace {

using lsfg::language::english;
using State = app::CommunityWork::State;

constexpr const char* address = "https://raw.githubusercontent.com/lemasterxar5/leaven_nx/community/index.json";
constexpr std::size_t most_text = 4U << 20U;

} // namespace

void CommunityJob::look() {
    if (worker_.busy()) {
        return;
    }
    worker_.wait();
    const app::CommunityWork before = work();
    end({State::looking, before.list, {}});
    const bool started = worker_.start([this, before] {
        std::string text;
        const network::Answer answer = network::fetch(address, text, most_text, stop_);
        // No list yet is an empty one.
        if (!answer.problem.empty() && answer.status != 404) {
            end({State::failed, before.list, answer.problem});
            return;
        }
        bool known = false;
        std::vector<app::SharedProfile> list;
        if (answer.status != 404) {
            list = app::read_shared(text, known);
            if (!known) {
                end({State::failed, before.list, english("GitHub's answer could not be read.")});
                return;
            }
        }
        end({State::ready, std::make_shared<const std::vector<app::SharedProfile>>(std::move(list)), {}});
    });
    if (!started) {
        end({State::failed, before.list, english("There is not enough memory to look.")});
    }
}

app::CommunityWork CommunityJob::work() {
    if (worker_.failed()) {
        end({State::failed, {},
            english("There was not enough memory. Open the homebrew menu by holding R while you open any game, and try again.")});
    }
    const std::lock_guard lock(mutex_);
    return work_;
}

} // namespace leaven::console
