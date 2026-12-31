// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Looks for a newer release on GitHub, downloads its package, checks it and
// puts it on the card (app/install.hpp). Only when the player opens the page.

#include "worker.hpp"

#include "../app/host.hpp"

#include <atomic>
#include <mutex>
#include <string>

namespace leaven::console {

class Updater {
public:
    Updater(std::string root, std::string version) : root_(std::move(root)), version_(std::move(version)) {}

    void check();
    void install(bool saltynx_too);
    [[nodiscard]] bool busy() const noexcept {
        return worker_.busy();
    }
    void stop() noexcept {
        stop_ = true;
        worker_.wait();
    }
    [[nodiscard]] app::UpdateWork work();

private:
    struct Transfer;
    [[nodiscard]] std::string fetch(const std::string& url, std::string& out, std::size_t most, bool progress);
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
    std::mutex mutex_;
    app::UpdateWork work_;
};

} // namespace leaven::console
