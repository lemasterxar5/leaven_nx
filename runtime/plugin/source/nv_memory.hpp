// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The runtime's deko3d device works on the game's nvdrv session: its address
// space, its GPU channel and the channel's graphics context take memory of
// that session, which the game sizes for itself when it calls
// nv::InitializeGraphics(memory, size). A game that leaves nothing over
// (Sparking Zero) has its video decoder fail to open (NvMMLiteOpenBlock reads
// a null pointer) once generation runs. The profile's nv_memory_mb sets
// memory aside before the game starts; the call is given it instead of the
// game's own, when it is larger.

#include <cstddef>

namespace lsfg::plugin::nv_memory {

// In main: the region (page aligned) set aside for it.
void set_region(void* region, std::size_t size) noexcept;

// At the deferred install (nninitStartup at the latest, before nnMain where
// games initialise graphics), not in main: resolving the symbol before rtld
// has relocated the game aborts rtld. False when the game does not import
// nv::InitializeGraphics. Always armed: the hook also tells nv_session which
// nvdrv session is the graphics one.
bool arm() noexcept;

} // namespace lsfg::plugin::nv_memory
