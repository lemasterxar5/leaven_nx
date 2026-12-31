// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "worker.hpp"

#include <exception>
#include <utility>

namespace leaven::console {

void Worker::run(void* const self) {
    auto* const worker = static_cast<Worker*>(self);
    try {
        worker->job_();
    } catch (const std::exception&) {
        // Memory, nearly always: what waited for it looks at failed().
        worker->failed_ = true;
    }
    worker->done_.store(true, std::memory_order_release);
}

bool Worker::start(std::function<void()> job) {
    if (busy()) {
        return false;
    }
    wait();
    job_ = std::move(job);
    failed_ = false;
    done_.store(false, std::memory_order_relaxed);
    // Away from the core that draws, where the process may use another.
    std::uint64_t cores = 0;
    static_cast<void>(svcGetInfo(&cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0));
    const int core = (cores & 2U) != 0 ? 1 : (cores & 4U) != 0 ? 2 : -2;
    Result made = threadCreate(&thread_, &Worker::run, this, nullptr, stack_, 0x2D, core);
    if (R_FAILED(made)) {
        made = threadCreate(&thread_, &Worker::run, this, nullptr, stack_, 0x2C, -2);
    }
    if (R_FAILED(made)) {
        return false;
    }
    if (R_FAILED(threadStart(&thread_))) {
        threadClose(&thread_);
        return false;
    }
    made_ = true;
    return true;
}

void Worker::wait() noexcept {
    if (made_) {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        made_ = false;
    }
}

} // namespace leaven::console
