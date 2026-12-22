// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sync.hpp"

#include "symbols.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace {

// svc #0x34 and svc #0x35 as instructions.
constexpr std::uint32_t svc_wait_for_address = 0xD4000681U;
constexpr std::uint32_t svc_signal_to_address = 0xD40006A1U;

// 0 not looked at yet, 1 the kernel's address arbiter, 2 sleeps.
constexpr std::uint32_t mode_unknown = 0;
constexpr std::uint32_t mode_arbiter = 1;
constexpr std::uint32_t mode_sleep = 2;
std::atomic<std::uint32_t> g_mode{mode_unknown};

// The sleeps of the polling waits: a bounded wait is the game's thread
// waiting for its frame, an unbounded one a thread with nothing to do.
constexpr std::uint64_t first_sleep_ns = 20'000;
constexpr std::uint64_t bounded_sleep_ns = 100'000;
constexpr std::uint64_t unbounded_sleep_ns = 1'000'000;
constexpr std::uint64_t lock_sleep_ns = 20'000;
constexpr int lock_spins = 64;

// The SDK that has svcWaitForAddress and svcSignalToAddress calls them, and
// the game's own permissions then allow them; nnSdk's code without either
// instruction says nothing, and the plugin sleeps instead of asking.
[[nodiscard]] bool sdk_calls_arbiter() noexcept {
    std::uintptr_t start = 0;
    std::size_t size = 0;
    const auto inside = reinterpret_cast<std::uintptr_t>(
        lsfg::plugin::symbols::function("_ZN2nn2os12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mii"));
    if (!lsfg::plugin::symbols::executable(inside, &start, &size)) {
        return false;
    }
    const auto* const words = reinterpret_cast<const std::uint32_t*>(start);
    bool wait = false;
    bool signal = false;
    for (std::size_t index = 0; index < size / sizeof(std::uint32_t) && !(wait && signal); ++index) {
        wait = wait || words[index] == svc_wait_for_address;
        signal = signal || words[index] == svc_signal_to_address;
    }
    return wait && signal;
}

[[nodiscard]] bool arbiter() noexcept {
    std::uint32_t mode = g_mode.load(std::memory_order_acquire);
    if (mode == mode_unknown) {
        mode = sdk_calls_arbiter() ? mode_arbiter : mode_sleep;
        g_mode.store(mode, std::memory_order_release);
    }
    return mode == mode_arbiter;
}

[[nodiscard]] std::uint64_t now_ns() noexcept {
    return armTicksToNs(armGetSystemTick());
}

// 0 free, 1 held, 2 held with waiters (with the arbiter only).
[[nodiscard]] std::atomic_ref<std::uint32_t> word(Mutex* const m) noexcept {
    return std::atomic_ref<std::uint32_t>{*reinterpret_cast<std::uint32_t*>(m)};
}

[[nodiscard]] bool try_lock(Mutex* const m) noexcept {
    std::uint32_t expected = 0;
    return word(m).compare_exchange_strong(expected, 1, std::memory_order_acquire);
}

void lock(Mutex* const m) noexcept {
    auto state = word(m);
    std::uint32_t expected = 0;
    if (state.compare_exchange_strong(expected, 1, std::memory_order_acquire)) {
        return;
    }
    if (!arbiter()) {
        // A sleep, not a yield: the holder may run at a lower priority on
        // this core.
        for (int spin = 0;; ++spin) {
            if (try_lock(m)) {
                return;
            }
            if (spin >= lock_spins) {
                svcSleepThread(static_cast<s64>(lock_sleep_ns));
            }
        }
    }
    std::uint32_t seen = expected == 2 ? 2U : state.exchange(2, std::memory_order_acquire);
    while (seen != 0) {
        svcWaitForAddress(m, ArbitrationType_WaitIfEqual, 2, -1);
        seen = state.exchange(2, std::memory_order_acquire);
    }
}

void unlock(Mutex* const m) noexcept {
    // 2 only comes from a lock that used the arbiter.
    if (word(m).exchange(0, std::memory_order_release) == 2) {
        svcSignalToAddress(m, SignalType_Signal, 0, 1);
    }
}

[[nodiscard]] std::atomic_ref<std::uint32_t> sequence(CondVar* const c) noexcept {
    return std::atomic_ref<std::uint32_t>{*reinterpret_cast<std::uint32_t*>(c)};
}

// Until the sequence moves on from seen or timeout_ns pass.
void sleep_until_moved(CondVar* const c, const std::uint32_t seen, const std::uint64_t timeout_ns) noexcept {
    const bool bounded = timeout_ns != UINT64_MAX;
    const std::uint64_t longest = bounded ? bounded_sleep_ns : unbounded_sleep_ns;
    const std::uint64_t start = bounded ? now_ns() : 0U;
    std::uint64_t pause = first_sleep_ns;
    while (sequence(c).load(std::memory_order_acquire) == seen) {
        std::uint64_t step = pause;
        if (bounded) {
            const std::uint64_t spent = now_ns() - start;
            if (spent >= timeout_ns) {
                return;
            }
            step = step < timeout_ns - spent ? step : timeout_ns - spent;
        }
        svcSleepThread(static_cast<s64>(step));
        pause = pause * 2U < longest ? pause * 2U : longest;
    }
}

} // namespace

extern "C" {

void __wrap_mutexLock(Mutex* const m) {
    lock(m);
}

bool __wrap_mutexTryLock(Mutex* const m) {
    return try_lock(m);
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

bool detect() noexcept {
    return arbiter();
}

void wait(CondVar* const c, Mutex* const m, const std::uint64_t timeout_ns) noexcept {
    const std::uint32_t seen = sequence(c).load(std::memory_order_acquire);
    unlock(m);
    if (arbiter()) {
        svcWaitForAddress(c, ArbitrationType_WaitIfEqual, static_cast<s32>(seen),
            timeout_ns > static_cast<std::uint64_t>(INT64_MAX) ? -1 : static_cast<s64>(timeout_ns));
    } else {
        sleep_until_moved(c, seen, timeout_ns);
    }
    lock(m);
}

void wake_one(CondVar* const c) noexcept {
    sequence(c).fetch_add(1, std::memory_order_release);
    if (arbiter()) {
        svcSignalToAddress(c, SignalType_Signal, 0, 1);
    }
}

void wake_all(CondVar* const c) noexcept {
    sequence(c).fetch_add(1, std::memory_order_release);
    if (arbiter()) {
        svcSignalToAddress(c, SignalType_Signal, 0, -1);
    }
}

} // namespace lsfg::plugin::sync
