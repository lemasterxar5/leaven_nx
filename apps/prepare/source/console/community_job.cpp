// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "community_job.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/network.hpp>

#include <memory>
#include <string>
#include <utility>

namespace leaven::console {
namespace {

namespace network = lsfg::network;
using lsfg::language::english;
using State = app::CommunityWork::State;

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
        const network::Answer answer = network::fetch(lsfg::community::list_address, text, most_text, stop_);
        // No list yet is an empty one.
        if (!answer.problem.empty() && answer.status != 404) {
            end({State::failed, before.list, answer.problem});
            return;
        }
        auto list = std::make_shared<lsfg::community::List>();
        if (answer.status != 404) {
            *list = lsfg::community::read_list(text);
            if (!list->known) {
                end({State::failed, before.list, english("GitHub's answer could not be read.")});
                return;
            }
        }
        end({State::ready, std::move(list), {}});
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
