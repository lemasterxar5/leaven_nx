// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Looks for a newer release on GitHub, once when the app opens and when the
// player asks, and downloads its package, checks it and puts it on the card
// (app/install.hpp) only when they say so.

#include "worker.hpp"

#include "../app/host.hpp"

#include <atomic>
#include <mutex>
#include <string>

namespace leaven::console {

class Updater {
public:
    Updater(std::string root, std::string version) : root_(std::move(root)), version_(std::move(version)) {}

    // quiet: by itself. It keeps nothing awake, and a failure is not told.
    void check(bool quiet = false);
    void install(bool saltynx_too);
    [[nodiscard]] bool busy() const noexcept {
        return worker_.busy() && !quiet_;
    }
    void stop() noexcept {
        stop_ = true;
        worker_.wait();
    }
    [[nodiscard]] app::UpdateWork work();
    [[nodiscard]] std::string newer();  // the version found, empty for none

private:
    void fail(std::string why);
    template <typename Change>
    void change(const Change& how) {
        const std::lock_guard lock(mutex_);
        how(work_);
    }

    std::string root_;
    std::string version_;
    Worker worker_;
    std::atomic<bool> stop_{};
    std::atomic<bool> quiet_{};
    std::mutex mutex_;
    app::UpdateWork work_;
};

} // namespace leaven::console
