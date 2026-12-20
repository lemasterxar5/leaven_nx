// Copyright 2026 lsfg switch contributors
// Copyright 2026 masagrator (FPSLocker, SaltyNX), used with permission
// SPDX-License-Identifier: GPL-3.0-or-later

#include "limiter.hpp"

#include <saltysd_ipc.h>
#include <ipc.h>

#include <switch.h>

#include <cstddef>
#include <cstring>

namespace lsfg::plugin::limiter {
namespace {

// The leading part of SaltyNX's NxFpsSharedBlock (NX-FPS-Common.hpp) up to
// the fields this runtime touches. Packed exactly as the core compiles it.
struct NxFpsHead {
    std::uint32_t magic;
    std::uint8_t fps;
    float fps_avg;
    bool plugin_active;
    std::uint8_t fps_locked;
    std::uint8_t fps_mode;
    std::uint8_t zero_sync;
    std::uint8_t patch_applied;
    std::uint8_t api;
    std::uint32_t fps_ticks[10];
    std::uint8_t buffers;
    std::uint8_t set_buffers;
    std::uint8_t active_buffers;
    std::uint8_t set_active_buffers;
    std::uint8_t display_sync;  // bit 0 handheld, bit 1 docked
};
static_assert(offsetof(NxFpsHead, fps_locked) == 13);
static_assert(offsetof(NxFpsHead, display_sync) == 64);

struct ResolutionCalls {
    std::uint16_t width;
    std::uint16_t height;
    std::uint16_t calls;
};

struct NxFpsTail {
    ResolutionCalls render_calls[8];
    ResolutionCalls viewport_calls[8];
    bool force_original_refresh_rate;
    bool dont_force_60_in_docked;
    bool force_suspend;
    std::uint8_t current_refresh_rate;
    float read_speed_per_second;
    std::uint8_t fps_locked_docked;
};

constexpr std::uint32_t nxfps_magic = 0x465053;
constexpr std::size_t tail_offset = offsetof(NxFpsHead, display_sync) + 1;
constexpr std::uint64_t sfci_magic = SFCI_MAGIC;
constexpr std::uint64_t command_end_session = 0;
constexpr std::uint64_t command_get_refresh = 10;
constexpr std::uint64_t command_set_refresh = 11;
constexpr std::size_t shared_memory_size = 0x1000;

std::uint8_t* g_block{};
bool g_engaged{};
bool g_set_refresh{};
std::uint8_t g_saved_locked{};
std::uint8_t g_saved_locked_docked{};
std::uint32_t g_saved_refresh{};

[[nodiscard]] NxFpsHead* head() noexcept {
    return reinterpret_cast<NxFpsHead*>(g_block);
}

[[nodiscard]] NxFpsTail* tail() noexcept {
    return reinterpret_cast<NxFpsTail*>(g_block + tail_offset);
}

[[nodiscard]] bool send(const Handle session, const std::uint64_t command, const std::uint64_t value,
    std::uint64_t* const out) noexcept {
    IpcCommand c;
    ipcInitialize(&c);
    ipcSendPid(&c);
    struct Raw {
        std::uint64_t magic;
        std::uint64_t command;
        std::uint64_t value;
        std::uint64_t reserved;
    };
    auto* const raw = static_cast<Raw*>(ipcPrepareHeader(&c, sizeof(Raw)));
    raw->magic = sfci_magic;
    raw->command = command;
    raw->value = value;
    raw->reserved = 0;
    if (R_FAILED(ipcDispatch(session))) {
        return false;
    }
    IpcParsedCommand parsed;
    ipcParse(&parsed);
    const auto* const response = static_cast<const std::uint64_t*>(parsed.Raw);
    if (out != nullptr) {
        *out = response[2];
    }
    return response[1] == 0;
}

// SaltySD's port takes one session at a time and SaltyNX's core gives its
// own back once the plugins are loaded, so each request opens one, as
// FPSLocker's overlay does, and ends it.
[[nodiscard]] bool transact(const std::uint64_t command, const std::uint64_t value, std::uint64_t* const out) noexcept {
    Handle session = INVALID_HANDLE;
    if (R_FAILED(svcConnectToNamedPort(&session, "SaltySD"))) {
        return false;
    }
    const bool done = send(session, command, value, out);
    static_cast<void>(send(session, command_end_session, 0, nullptr));
    svcCloseHandle(session);
    return done;
}

} // namespace

bool attach() noexcept {
    if (g_block != nullptr) {
        return true;
    }
    Handle handle = INVALID_HANDLE;
    if (R_FAILED(SaltySD_GetSharedMemoryHandle(&handle))) {
        return false;
    }
    static SharedMemory memory{};
    if (memory.map_addr == nullptr) {
        shmemLoadRemote(&memory, handle, shared_memory_size, Perm_Rw);
        if (R_FAILED(shmemMap(&memory))) {
            return false;
        }
    }
    auto* const base = static_cast<std::uint8_t*>(shmemGetAddr(&memory));
    for (std::size_t offset = 0; offset + sizeof(NxFpsHead) + sizeof(NxFpsTail) <= shared_memory_size; offset += 4) {
        std::uint32_t magic = 0;
        std::memcpy(&magic, base + offset, sizeof(magic));
        if (magic == nxfps_magic) {
            g_block = base + offset;
            return true;
        }
    }
    return false;
}

bool attached() noexcept {
    return g_block != nullptr;
}

bool set_refresh(const std::uint32_t hz) noexcept {
    return transact(command_set_refresh, hz, nullptr);
}

bool get_refresh(std::uint32_t& hz) noexcept {
    std::uint64_t value = 0;
    if (!transact(command_get_refresh, 0, &value)) {
        return false;
    }
    hz = static_cast<std::uint32_t>(value);
    return hz != 0;
}

void engage(const std::uint32_t output_fps, const bool docked, const bool display_sync) noexcept {
    const auto fps = static_cast<std::uint8_t>(output_fps > 255 ? 255 : output_fps);
    if (!g_engaged) {
        if (g_block != nullptr) {
            g_saved_locked = head()->fps_locked;
            g_saved_locked_docked = tail()->fps_locked_docked;
        }
        g_saved_refresh = 0;
        static_cast<void>(get_refresh(g_saved_refresh));
        g_engaged = true;
    }
    if (g_block != nullptr) {
        head()->fps_locked = fps;
        tail()->fps_locked_docked = fps;
    }
    // Display Sync follows the lock by itself; otherwise the refresh is ours.
    const bool synced = g_block != nullptr && display_sync
        && (head()->display_sync & (docked ? 0x2U : 0x1U)) != 0;
    if (!synced) {
        g_set_refresh = set_refresh(output_fps) || g_set_refresh;
    }
}

void release() noexcept {
    if (!g_engaged) {
        return;
    }
    if (g_block != nullptr) {
        head()->fps_locked = g_saved_locked;
        tail()->fps_locked_docked = g_saved_locked_docked;
    }
    if (g_set_refresh) {
        static_cast<void>(set_refresh(g_saved_refresh != 0 ? g_saved_refresh : 60U));
    }
    g_set_refresh = false;
    g_engaged = false;
}

bool engaged() noexcept {
    return g_engaged;
}

void set_target(const std::uint32_t fps) noexcept {
    if (g_block == nullptr || g_engaged) {
        return;
    }
    const auto value = static_cast<std::uint8_t>(fps > 255 ? 255 : fps);
    head()->fps_locked = value;
    tail()->fps_locked_docked = value;
}

std::uint32_t presented_fps() noexcept {
    return g_block != nullptr ? head()->fps : 0U;
}

} // namespace lsfg::plugin::limiter
