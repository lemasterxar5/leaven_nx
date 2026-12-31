// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>

// Memory for the plugin out of the game's own heap as the game sets it up
// (nn::os::SetMemoryHeapSize and AllocateMemoryBlock), for a game that maps
// none while it runs. Breath of the Wild asks for a heap of a fixed size and
// ends when it does not get it: what is set aside before its start, past the
// 14 MiB it leaves unmapped, ends it.
//
// Here it always gets the heap it asks for, made larger by what it leaves.
// The plugin holds a block of that heap while the game takes its own, and
// lets go of it each time the game asks for one: the game is served first,
// as without the plugin, and the plugin gets what is left, if any.
namespace lsfg::plugin::startup_heap {

// From main: whether the game calls them itself.
[[nodiscard]] bool possible() noexcept;

// From main, before the game runs: up to want bytes. False when the game
// does not call the SDK's functions itself.
[[nodiscard]] bool arm(std::size_t want) noexcept;

// The block held, the caller's from now on (once: nothing is given back to
// the game after). Only once the game has its heaps, on an SDK thread.
[[nodiscard]] void* take(std::size_t& size) noexcept;

} // namespace lsfg::plugin::startup_heap
