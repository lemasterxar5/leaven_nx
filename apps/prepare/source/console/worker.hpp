// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A thread for what takes long: the shaders, the network, the card. One job
// at a time.

#include <switch.h>

#include <atomic>
#include <cstddef>
#include <functional>

namespace leaven::console {

class Worker {
public:
    // The shader compiler goes deep: more than libnx's usual 128 KiB.
    explicit Worker(const std::size_t stack = 1U << 20U) noexcept : stack_(stack) {}
    ~Worker() {
        wait();
    }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    // False when it is busy or the system gives no thread.
    [[nodiscard]] bool start(std::function<void()> job);
    [[nodiscard]] bool busy() const noexcept {
        return made_ && !done_.load(std::memory_order_acquire);
    }
    void wait() noexcept;
    // The last job, once it is not busy: it stopped halfway.
    [[nodiscard]] bool failed() const noexcept {
        return !busy() && failed_;
    }

private:
    static void run(void* self);

    std::size_t stack_;
    std::function<void()> job_;
    Thread thread_{};
    std::atomic<bool> done_{};
    bool failed_{};
    bool made_{};
};

} // namespace leaven::console
