// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "runtime_log.hpp"

#include "sd_card.hpp"
#include "sync.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <sys/reent.h>

namespace lsfg::plugin::runtime_log {
namespace {

constexpr const char* path = "sdmc:/SaltySD/lsfg-switch.log";
constexpr std::size_t line_capacity = 192;
constexpr std::size_t ring_lines = 16;
constexpr std::size_t stack_size = 0x4000;
constexpr std::size_t newlib_reent_tls_offset = 0x1f0;

bool g_enabled{};
Mutex g_lock = 0;
CondVar g_wake = 0;
std::array<std::array<char, line_capacity>, ring_lines> g_ring{};
std::array<std::size_t, ring_lines> g_sizes{};
std::size_t g_head{};  // next to write out
std::size_t g_count{};
std::uint32_t g_dropped{};

alignas(0x1000) std::array<std::byte, stack_size> g_stack{};
Thread g_thread{};
std::atomic<bool> g_started{false};

void writer(void*) {
    static std::array<char, line_capacity * ring_lines + 64> batch{};
    // The core holds SaltySD's session until the plugins' main returns.
    svcSleepThread(3'000'000'000);
    for (;;) {
        std::size_t size = 0;
        mutexLock(&g_lock);
        while (g_count == 0) {
            sync::wait(&g_wake, &g_lock);
        }
        if (g_dropped != 0) {
            const int written = std::snprintf(batch.data(), batch.size(), "lsfg switch: %u lines dropped\n",
                static_cast<unsigned>(g_dropped));
            size = written > 0 ? static_cast<std::size_t>(written) : 0U;
            g_dropped = 0;
        }
        while (g_count != 0) {
            std::memcpy(batch.data() + size, g_ring[g_head].data(), g_sizes[g_head]);
            size += g_sizes[g_head];
            g_head = (g_head + 1U) % ring_lines;
            --g_count;
        }
        mutexUnlock(&g_lock);
        static_cast<void>(sd_card::append(path, batch.data(), size));
        // At most a write every half second.
        svcSleepThread(500'000'000);
    }
}

void start() noexcept {
    bool expected = false;
    if (!g_started.compare_exchange_strong(expected, true)) {
        return;
    }
    // The thread inherits newlib's global state, not the hooking thread's.
    auto** const reent_slot
        = reinterpret_cast<_reent**>(static_cast<std::byte*>(armGetTls()) + newlib_reent_tls_offset);
    _reent* const saved = *reent_slot;
    *reent_slot = _impure_ptr != nullptr ? _impure_ptr : &_impure_data;
    const ::Result created = threadCreate(&g_thread, &writer, nullptr, g_stack.data(), g_stack.size(), 0x3b, -2);
    *reent_slot = saved;
    if (R_FAILED(created) || R_FAILED(threadStart(&g_thread))) {
        g_enabled = false;
    }
}

} // namespace

void enable(const bool on) noexcept {
    g_enabled = on;
}

bool enabled() noexcept {
    return g_enabled;
}

void line(const char* const format, ...) noexcept {
    if (!g_enabled) {
        return;
    }
    start();
    std::array<char, line_capacity> text{};
    va_list args;
    va_start(args, format);
    int written = std::vsnprintf(text.data(), text.size() - 1, format, args);
    va_end(args);
    if (written < 0) {
        return;
    }
    std::size_t size = std::min(static_cast<std::size_t>(written), text.size() - 2);
    text[size++] = '\n';

    mutexLock(&g_lock);
    if (g_count == ring_lines) {
        ++g_dropped;
    } else {
        const std::size_t slot = (g_head + g_count) % ring_lines;
        std::memcpy(g_ring[slot].data(), text.data(), size);
        g_sizes[slot] = size;
        ++g_count;
        sync::wake_one(&g_wake);
    }
    mutexUnlock(&g_lock);
}

} // namespace lsfg::plugin::runtime_log
