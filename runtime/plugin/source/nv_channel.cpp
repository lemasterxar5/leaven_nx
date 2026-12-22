// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nv_channel.hpp"

#include "imports.hpp"
#include "link.hpp"

#include <lsfg/common/protocol.hpp>

#include <switch.h>

#include <atomic>
#include <cstdint>

namespace lsfg::plugin::nv_channel {
namespace {

constexpr const char* symbol = "NvRmChannelOpen";

using ChannelOpen = std::uint32_t (*)(void*, void*, std::uint32_t, const std::uint32_t*);

ChannelOpen g_original{};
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

[[noreturn]] void stop(const std::uint32_t error, const std::uint32_t module, const std::uint32_t tries) noexcept {
    register std::uint64_t x0 asm("x0") = 0x4C53'4647'4E56'4443ULL;
    register std::uint64_t x1 asm("x1") = error;
    register std::uint64_t x2 asm("x2") = module;
    register std::uint64_t x3 asm("x3") = tries;
    asm volatile("udf #0" : : "r"(x0), "r"(x1), "r"(x2), "r"(x3) : "memory");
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
    int tries = 1;
    for (; tries < attempts && error != 0; ++tries) {
        svcSleepThread(pause_ns);
        error = g_original(device, channel, count, modules);
    }
    if (error == 0) {
        // Opened on a retry: what failed was momentary.
        publish(0x8000U | static_cast<std::uint32_t>(tries));
        return 0;
    }
    stop(error, (count != 0 && modules != nullptr) ? modules[0] : 0xFFFF'FFFFU, static_cast<std::uint32_t>(tries));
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
    g_original = reinterpret_cast<ChannelOpen>(current);
    imports::redirect(sites, reinterpret_cast<void*>(&channel_open));
    return true;
}

} // namespace lsfg::plugin::nv_channel
