// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Whether an overlay's threads start and run beside the game, for the dump:
// Status Monitor reads each core, the clocks and the memory from threads of
// its own, and in games showed zeros for all but the first one or three.

#include <switch.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace lsfg_switch::thread_check {

struct Probe {
    Thread thread{};
    std::atomic<std::uint64_t> ran{};
    Result result{};
    bool created{};
    bool left{};  // never ended: its stack stays, and it is not tried again
};

// Every core as Status Monitor's readers (0x10), then the overlay's own core
// at the lowest priority.
struct Place {
    int core;
    int priority;
};
inline constexpr std::array<Place, 7> places{{{0, 0x10}, {1, 0x10}, {2, 0x10}, {3, 0x10}, {3, 0x3B}, {3, 0x3F}, {3, 0x3F}}};
inline std::array<Probe, places.size()> g_probes{};

inline void note(void* const argument) {
    static_cast<Probe*>(argument)->ran.store(armGetSystemTick(), std::memory_order_release);
}

inline void write(std::FILE* const file) {
    for (const Probe& probe : g_probes) {
        if (probe.left) {
            std::fprintf(file, "threads: a thread of an earlier check never ran\n");
            return;
        }
    }
    // All made before any starts, so that they are there at the same time.
    for (std::size_t index = 0; index < places.size(); ++index) {
        Probe& probe = g_probes[index];
        probe.ran.store(0, std::memory_order_relaxed);
        probe.result = threadCreate(&probe.thread, &note, &probe, nullptr, 0x1000, places[index].priority, places[index].core);
        probe.created = R_SUCCEEDED(probe.result);
    }
    std::array<std::uint64_t, places.size()> started{};
    for (std::size_t index = 0; index < places.size(); ++index) {
        Probe& probe = g_probes[index];
        if (probe.created) {
            started[index] = armGetSystemTick();
            probe.result = threadStart(&probe.thread);
        }
    }
    for (std::size_t index = 0; index < places.size(); ++index) {
        Probe& probe = g_probes[index];
        std::fprintf(file, "thread core %d priority 0x%x: ", places[index].core, places[index].priority);
        if (R_FAILED(probe.result)) {
            std::fprintf(file, "%s 0x%x\n", probe.created ? "not started" : "not created", probe.result);
            if (probe.created) {
                threadClose(&probe.thread);
            }
            continue;
        }
        const bool ended = R_SUCCEEDED(svcWaitSynchronizationSingle(probe.thread.handle, 200'000'000ULL));
        if (!ended) {
            svcSetThreadPriority(probe.thread.handle, 0x10);
        }
        if (ended || R_SUCCEEDED(svcWaitSynchronizationSingle(probe.thread.handle, 500'000'000ULL))) {
            const std::uint64_t ticks = probe.ran.load(std::memory_order_acquire) - started[index];
            std::fprintf(file, "ran after %llu us%s\n", static_cast<unsigned long long>(armTicksToNs(ticks) / 1000U),
                ended ? "" : " (only once raised to 0x10)");
            threadClose(&probe.thread);
        } else {
            std::fprintf(file, "did not run\n");
            probe.left = true;
        }
    }
    u64 limit = 0;
    if (R_SUCCEEDED(svcGetInfo(&limit, InfoType_ResourceLimit, INVALID_HANDLE, 0))) {
        const auto handle = static_cast<Handle>(limit);
        static constexpr const char* names[] = {"memory", "threads", "events", "transfer memories", "sessions"};
        for (std::uint32_t which = 0; which < std::size(names); ++which) {
            s64 used = 0;
            s64 most = 0;
            if (R_SUCCEEDED(svcGetResourceLimitCurrentValue(&used, handle, static_cast<LimitableResource>(which)))
                && R_SUCCEEDED(svcGetResourceLimitLimitValue(&most, handle, static_cast<LimitableResource>(which)))) {
                std::fprintf(file, "limit %s: %lld of %lld\n", names[which], static_cast<long long>(used),
                    static_cast<long long>(most));
            }
        }
        svcCloseHandle(handle);
    }
}

} // namespace lsfg_switch::thread_check
