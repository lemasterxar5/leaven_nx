// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nv_channel.hpp"

#include "imports.hpp"
#include "link.hpp"
#include "framegen/presenter.hpp"

#include <lsfg/common/protocol.hpp>

#include <switch.h>

#include <atomic>
#include <cstdint>

namespace lsfg::plugin::nv_channel {
namespace {

constexpr const char* symbol = "NvRmChannelOpen";

using ChannelOpen = std::uint32_t (*)(void*, void*, std::uint32_t, const std::uint32_t*);
using ChannelClose = void (*)(void*);

constexpr const char* close_symbol = "NvRmChannelClose";

ChannelOpen g_original{};
ChannelClose g_close{};
// The channel opened once the runtime gave its own back: its close lets the
// runtime take it again.
std::atomic<void*> g_yielded_for{};
std::atomic<std::uint32_t> g_opens{};
std::atomic<std::uint32_t> g_failures{};

constexpr int attempts = 50;
constexpr std::int64_t pause_ns = 2'000'000;

void publish(const std::uint32_t error) noexcept {
    const auto byte = [](const std::uint32_t value) noexcept { return value > 0xFFU ? 0xFFU : value; };
    link::set(protocol::diag_nv_channel,
        byte(g_opens.load(std::memory_order_acquire)) | (byte(g_failures.load(std::memory_order_acquire)) << 8U) |
            ((error & 0xFFFFU) << 16U));
}

[[noreturn]] void stop(const std::uint32_t error, const std::uint32_t module, const std::uint32_t tries,
    const std::uint32_t yielded) noexcept {
    register std::uint64_t x0 asm("x0") = 0x4C53'4647'4E56'4443ULL;
    register std::uint64_t x1 asm("x1") = error;
    register std::uint64_t x2 asm("x2") = module;
    register std::uint64_t x3 asm("x3") = tries;
    register std::uint64_t x4 asm("x4") = yielded;
    asm volatile("udf #0" : : "r"(x0), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
    __builtin_unreachable();
}

std::uint32_t channel_open(void* const device, void* const channel, const std::uint32_t count,
    const std::uint32_t* const modules) {
    g_opens.fetch_add(1, std::memory_order_acq_rel);
    std::uint32_t error = g_original(device, channel, count, modules);
    if (error == 0) {
        publish(0);
        return 0;
    }
    g_failures.fetch_add(1, std::memory_order_acq_rel);
    publish(error);
    // Refused while the runtime's GPU channel exists: given back for as
    // long as the game keeps this one open.
    const bool yielded = framegen::yield_channel(1'500'000'000ULL);
    int tries = 1;
    for (; tries < attempts && error != 0; ++tries) {
        error = g_original(device, channel, count, modules);
        if (error != 0) {
            svcSleepThread(pause_ns);
        }
    }
    if (error == 0) {
        if (yielded && channel != nullptr) {
            g_yielded_for.store(*static_cast<void**>(channel), std::memory_order_release);
        }
        publish(0x8000U | (yielded ? 0x4000U : 0U) | static_cast<std::uint32_t>(tries));
        return 0;
    }
    if (yielded) {
        framegen::reclaim_channel();
    }
    stop(error, (count != 0 && modules != nullptr) ? modules[0] : 0xFFFF'FFFFU, static_cast<std::uint32_t>(tries),
        yielded ? 1U : 0U);
}

void channel_close(void* const channel) {
    g_close(channel);
    void* expected = channel;
    if (channel != nullptr && g_yielded_for.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel)) {
        framegen::reclaim_channel();
    }
}

} // namespace

bool arm() noexcept {
    const imports::Sites sites = imports::find(symbol);
    if (sites.empty() || sites.overflow != 0) {
        return false;
    }
    void* const current = imports::bound_target(symbol);
    if (current == nullptr) {
        return false;
    }
    // The close first: without it the channel would never be taken back.
    const imports::Sites close_sites = imports::find(close_symbol);
    void* const close_current = imports::bound_target(close_symbol);
    if (close_sites.empty() || close_sites.overflow != 0 || close_current == nullptr) {
        return false;
    }
    g_close = reinterpret_cast<ChannelClose>(close_current);
    imports::redirect(close_sites, reinterpret_cast<void*>(&channel_close));
    g_original = reinterpret_cast<ChannelOpen>(current);
    imports::redirect(sites, reinterpret_cast<void*>(&channel_open));
    return true;
}

} // namespace lsfg::plugin::nv_channel
