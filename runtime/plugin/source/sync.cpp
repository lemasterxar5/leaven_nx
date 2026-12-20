// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sync.hpp"

#include <atomic>
#include <cstdint>

namespace {

// 0 free, 1 held, 2 held with waiters.
[[nodiscard]] std::atomic_ref<std::uint32_t> word(Mutex* const m) noexcept {
    return std::atomic_ref<std::uint32_t>{*reinterpret_cast<std::uint32_t*>(m)};
}

void lock(Mutex* const m) noexcept {
    auto state = word(m);
    std::uint32_t expected = 0;
    if (state.compare_exchange_strong(expected, 1, std::memory_order_acquire)) {
        return;
    }
    std::uint32_t seen = expected == 2 ? 2U : state.exchange(2, std::memory_order_acquire);
    while (seen != 0) {
        svcWaitForAddress(m, ArbitrationType_WaitIfEqual, 2, -1);
        seen = state.exchange(2, std::memory_order_acquire);
    }
}

void unlock(Mutex* const m) noexcept {
    if (word(m).exchange(0, std::memory_order_release) == 2) {
        svcSignalToAddress(m, SignalType_Signal, 0, 1);
    }
}

} // namespace

extern "C" {

void __wrap_mutexLock(Mutex* const m) {
    lock(m);
}

bool __wrap_mutexTryLock(Mutex* const m) {
    std::uint32_t expected = 0;
    return word(m).compare_exchange_strong(expected, 1, std::memory_order_acquire);
}

void __wrap_mutexUnlock(Mutex* const m) {
    unlock(m);
}

bool __wrap_mutexIsLockedByCurrentThread(const Mutex* const m) {
    return word(const_cast<Mutex*>(m)).load(std::memory_order_relaxed) != 0;
}

// libnx's own waits: their wakes are kernel calls these do not hear, so they
// poll, a millisecond at a time (spurious wakes are allowed).
Result __wrap_condvarWaitTimeout(CondVar* const, Mutex* const m, const u64 timeout) {
    unlock(m);
    svcSleepThread(static_cast<s64>(timeout < 1'000'000ULL ? timeout : 1'000'000ULL));
    lock(m);
    return 0;
}

} // extern "C"

namespace lsfg::plugin::sync {

void wait(CondVar* const c, Mutex* const m, const std::uint64_t timeout_ns) noexcept {
    std::atomic_ref<std::uint32_t> sequence{*reinterpret_cast<std::uint32_t*>(c)};
    const std::uint32_t seen = sequence.load(std::memory_order_acquire);
    unlock(m);
    svcWaitForAddress(c, ArbitrationType_WaitIfEqual, static_cast<s32>(seen),
        timeout_ns > static_cast<std::uint64_t>(INT64_MAX) ? -1 : static_cast<s64>(timeout_ns));
    lock(m);
}

void wake_one(CondVar* const c) noexcept {
    std::atomic_ref<std::uint32_t>{*reinterpret_cast<std::uint32_t*>(c)}.fetch_add(1, std::memory_order_release);
    svcSignalToAddress(c, SignalType_Signal, 0, 1);
}

void wake_all(CondVar* const c) noexcept {
    std::atomic_ref<std::uint32_t>{*reinterpret_cast<std::uint32_t*>(c)}.fetch_add(1, std::memory_order_release);
    svcSignalToAddress(c, SignalType_Signal, 0, -1);
}

} // namespace lsfg::plugin::sync
