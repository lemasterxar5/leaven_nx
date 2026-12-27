// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A notice on the screen when the generator starts, or starts again with
// other lines because the memory bar was moved. From a thread of its own:
// the pages do nothing while the overlay is out of sight, and that is when a
// game starts. Only while this overlay is loaded, on screen or hidden.

#include "lsfg_switch_menu.hpp"

#include <lsfg/common/policy.hpp>

#include <cstdint>
#include <cstdio>
#include <string>

namespace lsfg_switch::start_notice {

// What to tell, empty for nothing. status and diag: the open game's.
inline std::string text(lsfg::policy::StartNotice& notice, bool& looked, const std::uint64_t process,
    const protocol::StatusBlock& status, const protocol::DiagBlock& diag, const std::uint16_t bar_mb) {
    const bool generating = process != 0 && status.state == protocol::RuntimeState::active
        && status.active_mode != protocol::GenerationMode::off && status.generated_fps_millis != 0;
    const std::uint32_t lines = diag.counters[protocol::diag_memory_lines] & 0xFFFFU;
    const std::uint64_t with = process ^ (std::uint64_t{bar_mb != 0 ? lines : 0U} << 48U);
    // The overlay opened over a game that has generated for a while: not a
    // start.
    const bool first = !looked;
    looked = true;
    if (!notice.look(generating, with) || (first && diag.counters[protocol::diag_history_seconds] > 60U)) {
        return {};
    }
    char out[96];
    std::snprintf(out, sizeof(out), "Generating: %u lines, %u MB", static_cast<unsigned>(status.generator_height),
        memory_bar::megabytes(diag.counters[protocol::diag_heap_bytes]));
    return out;
}

inline Thread g_thread{};
inline UEvent g_stop{};
inline bool g_running = false;
alignas(0x1000) inline std::uint8_t g_stack[0x4000];

inline void watch(void*) {
    lsfg::policy::StartNotice notice;
    bool looked = false;
    constexpr std::uint64_t half_second = 500'000'000ULL;
    while (R_FAILED(waitSingle(waiterForUEvent(&g_stop), half_second))) {
        protocol::LinkBlock* const block = link();
        protocol::StatusBlock status;
        protocol::ControlBlock control;
        if (block == nullptr || !read_block(block->status, status) || !read_block(block->control, control)) {
            continue;
        }
        const std::string told = text(notice, looked, game_process(), status, block->diag, control.memory_mb);
        if (!told.empty() && tsl::notification != nullptr) {
            tsl::notification->show(told, 26, 20, "", "lsfg switch", 4000);
        }
    }
}

// The shared memory mapped, and until stop().
inline void start() {
    if (g_running) {
        return;
    }
    ueventCreate(&g_stop, false);
    // The overlay's own core, as its lowest priorities ran in the dumps.
    if (R_FAILED(threadCreate(&g_thread, &watch, nullptr, g_stack, sizeof(g_stack), 0x3B, 3))) {
        return;
    }
    g_running = R_SUCCEEDED(threadStart(&g_thread));
    if (!g_running) {
        threadClose(&g_thread);
    }
}

inline void stop() {
    if (!g_running) {
        return;
    }
    g_running = false;
    ueventSignal(&g_stop);
    threadWaitForExit(&g_thread);
    threadClose(&g_thread);
}

} // namespace lsfg_switch::start_notice
