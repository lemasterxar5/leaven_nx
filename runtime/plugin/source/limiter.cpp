// Copyright 2026 leaven_nx contributors
// Copyright 2026 masagrator (FPSLocker, SaltyNX), used with permission
// SPDX-License-Identifier: GPL-3.0-or-later

#include "limiter.hpp"

#include "link.hpp"
#include "salty_session.hpp"

#include <saltysd_ipc.h>
#include <ipc.h>

#include <switch.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace lsfg::plugin::limiter {
namespace {

// SaltyNX's NxFpsSharedBlock (NX-FPS-Common.hpp) is packed (NX_PACKED,
// 310 bytes); these are the offsets of the fields this runtime touches:
// MAGIC u32, FPS u8, FPSavg f32, pluginActive, FPSlocked, FPSmode, ZeroSync,
// patchApplied, API, FPSticks u32[10], Buffers, SetBuffers, ActiveBuffers,
// SetActiveBuffers, displaySync, renderCalls[8] and viewportCalls[8] of three
// u16, forceOriginalRefreshRate, dontForce60InDocked, forceSuspend,
// currentRefreshRate, readSpeedPerSecond f32, FPSlockedDocked.
constexpr std::size_t offset_fps = 4;
constexpr std::size_t offset_fps_avg = 5;
constexpr std::size_t offset_plugin_active = 9;
constexpr std::size_t offset_fps_locked = 10;
constexpr std::size_t offset_display_sync = 59;
constexpr std::size_t offset_current_refresh = 159;
constexpr std::size_t offset_fps_locked_docked = 164;
constexpr std::size_t nxfps_size = 310;
static_assert(offset_display_sync == 15 + 40 + 4);
static_assert(offset_fps_locked_docked == offset_display_sync + 1 + 2 * 8 * 6 + 4 + 4);

constexpr std::uint32_t nxfps_magic = 0x465053;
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
bool g_engaged_docked{};

[[nodiscard]] std::uint8_t read(const std::size_t offset) noexcept {
    return reinterpret_cast<volatile std::uint8_t*>(g_block)[offset];
}

void write(const std::size_t offset, const std::uint8_t value) noexcept {
    reinterpret_cast<volatile std::uint8_t*>(g_block)[offset] = value;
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
    if (R_FAILED(salty_session::connect(session, false))) {
        return false;
    }
    const bool done = send(session, command, value, out);
    static_cast<void>(send(session, command_end_session, 0, nullptr));
    salty_session::release(session);
    return done;
}

} // namespace

static std::uint8_t* g_shared{};
static std::uint32_t g_scans{};

bool map() noexcept {
    if (g_shared == nullptr) {
        g_shared = static_cast<std::uint8_t*>(link::shared_memory());
    }
    if (g_shared != nullptr) {
        return true;
    }
    // The overlay's block had no room in it: NX-FPS's may be there all the same.
    Handle handle = INVALID_HANDLE;
    if (R_FAILED(SaltySD_GetSharedMemoryHandle(&handle))) {
        return false;
    }
    static SharedMemory memory{};
    shmemLoadRemote(&memory, handle, shared_memory_size, Perm_Rw);
    if (R_FAILED(shmemMap(&memory))) {
        return false;
    }
    g_shared = static_cast<std::uint8_t*>(shmemGetAddr(&memory));
    return true;
}

bool attach() noexcept {
    if (g_block != nullptr) {
        return true;
    }
    if (g_shared == nullptr) {
        return false;
    }
    // NX-FPS writes its magic once it runs; until then a scan now and then.
    if ((g_scans++ % 60U) != 0U) {
        return false;
    }
    auto* const base = g_shared;
    for (std::size_t offset = 0; offset + nxfps_size <= shared_memory_size; offset += 4) {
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

void engage(std::uint32_t output_fps, const bool docked, const bool display_sync) noexcept {
    static_cast<void>(attach());
    // The console's own screen runs at 60: nothing above it in handheld.
    if (!docked) {
        output_fps = std::min<std::uint32_t>(output_fps, 60U);
    }
    const auto fps = static_cast<std::uint8_t>(output_fps > 255 ? 255 : output_fps);
    if (!g_engaged) {
        if (g_block != nullptr) {
            g_saved_locked = read(offset_fps_locked);
            g_saved_locked_docked = read(offset_fps_locked_docked);
        }
        g_engaged = true;
        g_engaged_docked = docked;
    }
    // Only the lock of the mode the console is in: the docked lock written in
    // handheld (or the other way) carried 120 to the console's own screen.
    if (g_block != nullptr) {
        write(docked ? offset_fps_locked_docked : offset_fps_locked, fps);
    }
    // The display's refresh is never set from here: over 60 Hz only through
    // FPSLocker's overclock wizard (each refresh confirmed within 10 s).
    static_cast<void>(display_sync);
}

void release(const bool docked) noexcept {
    if (!g_engaged) {
        return;
    }
    if (g_block != nullptr) {
        write(offset_fps_locked, g_saved_locked);
        write(offset_fps_locked_docked, g_saved_locked_docked);
    }
    static_cast<void>(docked);
    g_set_refresh = false;
    g_engaged = false;
}

bool engaged() noexcept {
    return g_engaged;
}

std::uint32_t current_refresh() noexcept {
    static_cast<void>(attach());
    return g_block != nullptr ? read(offset_current_refresh) : 0U;
}

std::uint32_t fps_lock(const bool docked) noexcept {
    static_cast<void>(attach());
    return g_block != nullptr ? read(docked ? offset_fps_locked_docked : offset_fps_locked) : 0U;
}

void report_presented(const std::uint32_t fps_millis) noexcept {
    static_cast<void>(attach());
    if (g_block == nullptr) {
        return;
    }
    const std::uint32_t fps = (fps_millis + 500U) / 1000U;
    write(offset_fps, static_cast<std::uint8_t>(fps > 254U ? 254U : fps));
    const float average = static_cast<float>(fps_millis) / 1000.0F;
    std::uint8_t bytes[sizeof(float)];
    std::memcpy(bytes, &average, sizeof(float));
    for (std::size_t i = 0; i < sizeof(float); ++i) {
        write(offset_fps_avg + i, bytes[i]);
    }
    write(offset_plugin_active, 1);
}

void mark_active() noexcept {
    if (g_block != nullptr) {
        write(offset_plugin_active, 1);
    }
}

std::uint32_t presented_fps() noexcept {
    static_cast<void>(attach());
    return g_block != nullptr ? read(offset_fps) : 0U;
}

} // namespace lsfg::plugin::limiter
