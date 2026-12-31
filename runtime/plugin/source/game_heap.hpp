// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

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

// The overlay's memory bar (memory_mb): from now on the pool never grows past
// most bytes, and the game is left bar_margin of its own heap instead of
// game_margin, as the player chose how much to take. 0: no bar, as without
// one. What the pool holds already stays until trim().
void set_limit(std::size_t most) noexcept;
[[nodiscard]] std::size_t limit() noexcept;
// Free bytes of the pool the bar lets be used: all of them without one.
[[nodiscard]] std::size_t usable_bytes() noexcept;
// Why the pool last could not grow (protocol::MemoryRefusal).
[[nodiscard]] std::uint32_t refused() noexcept;

// Room in the pool for all of these at the same time, each in one piece, the
// game asked for what lacks: in one chunk if it has it, else in several.
// False when they do not fit. Only an SDK thread can grow the pool; without
// grow, it is only looked at.
inline constexpr std::size_t max_pieces = 24;
[[nodiscard]] bool prepare(std::span<const std::size_t> pieces, bool grow = true) noexcept;
// The chunks of the game's allocator with nothing of the plugin's in them, back
// to the game. On an SDK thread only.
void trim() noexcept;

// Memory the plugin set aside itself (the profile's reserve_mb), into the
// pool as one chunk: for a game whose allocator has nothing to spare, it is
// all the plugin has, on any thread. set_aside: the profile's reserve_mb is in
// it, not only what the shader caches left of theirs.
void donate(void* memory, std::size_t size, bool set_aside) noexcept;

// The profile's ask_game, from main and before donate(): with memory set
// aside, an allocator of the game's own is asked for what it lacks all the
// same, unless it was seen to end the game.
void ask_game() noexcept;
[[nodiscard]] bool asks_game() noexcept;

// The profile's reserve_when = running, from main: nothing is set aside
// before the game starts, and the pool grows, by most bytes at the most,
// with pages mapped once the game runs. They come out of what its process
// has left to map, which a game that declares system resource maps itself as
// it plays (nn::os's virtual address memory): Tears of the Kingdom gives its
// heap all but 1080 MiB as it starts, and ended there with 22 MB set aside.
// In a game that maps none while it runs, a block of its heap instead, as it
// sets that up (startup_heap.hpp). False when neither can be: nothing is
// taken then. After ask_game().
[[nodiscard]] bool map_while_running(std::size_t most) noexcept;
// That block into the pool: as the game makes its window, when it has its own
// heaps already.
void take_startup_block() noexcept;
// Whether pages can be mapped then: the game's SDK has such regions, and the
// game declares system resource. From main, whatever the profile says.
[[nodiscard]] bool can_map_while_running() noexcept;
// The memory comes out of the game's heap as it sets it up.
[[nodiscard]] bool takes_startup_block() noexcept;
[[nodiscard]] bool maps_while_running() noexcept;

struct Mapped {
    std::size_t bytes{};      // mapped for the pool
    std::uint32_t refused{};  // why the last piece was not (protocol::MappedRefusal, or an nn::Result)
    std::size_t left{};       // what the game's process has left to map
};
[[nodiscard]] Mapped mapped() noexcept;

} // namespace lsfg::plugin::game_heap
