// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <switch.h>

#include <cstdint>

namespace lsfg::plugin::nv_session {

struct ArmResult {
    ::Result value{};
    bool armed{};
};

[[nodiscard]] ArmResult arm() noexcept;

[[nodiscard]] bool captured() noexcept;

[[nodiscard]] ::Result capture_result() noexcept;

// Around the game's nv::InitializeGraphics: the nvdrv session its thread
// connects meanwhile is the graphics one, NVN's, which the runtime borrows.
// A game process has more than one: the multimedia module's (the video
// decoder's) may come first, and a GPU channel on it left the decoder
// unable to open its own (NvMMLiteOpenBlock read a null pointer).
void begin_graphics_init() noexcept;
void end_graphics_init() noexcept;

} // namespace lsfg::plugin::nv_session

extern "C" Result lsfg_plugin_borrow_nvdrv_session(Handle *out);
