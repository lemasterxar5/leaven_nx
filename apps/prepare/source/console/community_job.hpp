// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Downloads the list of the community's profiles (app/community.hpp). Only
// when the player opens the page, and once: again when it is asked for.

#include "worker.hpp"

#include "../app/host.hpp"

#include <atomic>
#include <mutex>

namespace leaven::console {

class CommunityJob {
public:
    void look();
    void stop() noexcept {
        stop_ = true;
        worker_.wait();
    }
    [[nodiscard]] app::CommunityWork work();

private:
    void end(app::CommunityWork work) {
        const std::lock_guard lock(mutex_);
        work_ = std::move(work);
    }

    Worker worker_;
    std::atomic<bool> stop_{};
    std::mutex mutex_;
    app::CommunityWork work_;
};

} // namespace leaven::console
