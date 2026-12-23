// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// FPSLocker's limiter (NX-FPS, in SaltyNX's core) and the display's refresh.
//
// NX-FPS hooks nvnBootstrapLoader when SaltyNX starts, before any plugin, so
// the plugin's NVN hooks sit in front of NX-FPS's: every frame the runtime
// presents, generated or real, passes through NX-FPS's limiter. Generating at
// base B with multiplier M therefore locks NX-FPS at B x M: it paces the
// presents to the output rate, and the game, which presents once per M,
// runs at B. Display Sync then moves the refresh to B x M; without Display
// Sync the runtime sets it itself through SaltyNX's own service.

#include <cstdint>

namespace lsfg::plugin::limiter {

// Maps SaltyNX's shared memory. Only while the plugin's main runs, when
// SaltyNX's core still holds its session.
[[nodiscard]] bool map() noexcept;
// Finds NX-FPS's block in it. NX-FPS starts after the plugins, so this is
// tried again (every 60th call) until it is there; the calls below do it.
[[nodiscard]] bool attach() noexcept;
[[nodiscard]] bool attached() noexcept;

// The display's refresh through SaltyNX (FPSLocker's
// SaltySD_SetDisplayRefreshRate, service command 11).
[[nodiscard]] bool set_refresh(std::uint32_t hz) noexcept;
[[nodiscard]] bool get_refresh(std::uint32_t& hz) noexcept;

// Locks presents at output_fps and moves the refresh to it. The first call
// remembers what was there before.
void engage(std::uint32_t output_fps, bool docked, bool display_sync) noexcept;
// Puts back the lock and the refresh engage() found (exit, HOME, generation off).
void release(bool docked) noexcept;
[[nodiscard]] bool engaged() noexcept;

// The refresh SaltyNX last set (0 without NX-FPS).
[[nodiscard]] std::uint32_t current_refresh() noexcept;
// FPSLocker's lock for the console's mode as the user set it, read only
// (0: none, or no NX-FPS).
[[nodiscard]] std::uint32_t fps_lock(bool docked) noexcept;
// The real frames per second, into NX-FPS's block (FPS, FPSavg, pluginActive)
// while NX-FPS cannot count it.
void report_presented(std::uint32_t fps_millis) noexcept;
// Only the mark that says frames are being counted (pluginActive).
void mark_active() noexcept;

// NX-FPS's own count of the frames reaching the display.
[[nodiscard]] std::uint32_t presented_fps() noexcept;

} // namespace lsfg::plugin::limiter
