// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>

namespace lsfg::plugin::game_heap {

// Resolves the game's malloc family. False leaves the plugin on its 4 KiB
// arena, which is enough to stay out of the way and too little to generate.
[[nodiscard]] bool resolve() noexcept;

// The game's aligned_alloc ends the game instead of failing (Pokemon Sword's):
// the pool is then only what donate() gives, the profile's reserve_mb.
[[nodiscard]] bool only_set_aside() noexcept;

// The pool from now on: only once the game's own heap is up.
void enable() noexcept;

[[nodiscard]] bool ready() noexcept;

// Grows the pool to at least bytes free, from the game's memory. Only an SDK
// thread can grow it (the game's present thread, ahead of a build).
[[nodiscard]] bool reserve(std::size_t bytes) noexcept;
// The same for what the plugin can do without (the bridge's second slot):
// block of it in one piece once `reused`, a pointer the pool gave, is freed,
// and only from a game that keeps spare_margin of its own besides, more than
// a build leaves it. Nothing is taken when it cannot be had.
[[nodiscard]] bool reserve_spare(std::size_t bytes, std::size_t block, void* reused) noexcept;
// What the pool holds of the game's memory.
[[nodiscard]] std::size_t pool_bytes() noexcept;
[[nodiscard]] std::size_t free_bytes() noexcept;

// Memory the plugin set aside itself (the profile's reserve_mb), into the
// pool as one chunk: for a game whose allocator has nothing to spare, it is
// all the plugin has, on any thread. set_aside: the profile's reserve_mb is in
// it, not only what the shader caches left of theirs.
void donate(void* memory, std::size_t size, bool set_aside) noexcept;

} // namespace lsfg::plugin::game_heap
