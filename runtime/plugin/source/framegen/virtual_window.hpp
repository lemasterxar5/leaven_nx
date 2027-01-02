// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A window with more textures than the game gave it. Each frame presented
// needs a window texture of its own besides the one the game holds and the
// one on screen, so a game with a double-buffered window (Paper Mario's) can
// show nothing generated. Then the window is built from textures of the
// runtime's, laid out as the game's, and the game's own textures become
// plain render targets: its acquire gets the index of one of them, its
// present is turned into a copy to the window texture NVN handed out and a
// present of that. The game never sees an index of its own window.
//
// The memory is the game's heap's, at window creation only, and only for a
// title whose profile enables generation (presentation.window_textures).

#include "../nvn_api.hpp"
#include "nvn_bridge.hpp"

#include <lsfg/instrument/presentation.hpp>

#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen::virtual_window {

inline constexpr std::uint32_t max_textures = 7;
// Batman's window has three textures: with a limit of two the extension
// was refused every time and the window kept three.
inline constexpr std::uint32_t max_game_textures = 3;
// What x2 needs: the one on screen, the real one held, the one the game draws
// into next and one generated.
inline constexpr std::uint32_t min_textures = 4;
// A window shared with the game's own textures (window_textures = shared):
// the game draws every frame into its first one, which leaves the window,
// and the others stay in it with as many of the runtime's as make three.
// Three are enough for x2 when nobody holds one of them as a pair is
// presented (acquiring with one held waited forever), and nobody does: the
// game's is not the window's any more, and it gets it back once the pair is
// out. One texture more than the game's in all (Splatoon 2: 8.5 MiB at
// 1080p), where a window of the runtime's own takes four or five.
inline constexpr std::uint32_t shared_textures = 3;
// What the antialiasing needs without generation, one present a frame: the
// one on screen and the one the next frame goes into. The frame between them
// waits in the bridge's capture.
inline constexpr std::uint32_t pair_textures = 2;

// Which textures the game draws into, and which the window shows.
enum class Kind : std::uint8_t {
    own,     // the game's all drawn into, the window's all the runtime's
    shared,  // the game's first drawn into, its others in the window (shared_textures)
    // The game's first two drawn into, a third one in the window
    // (pair_textures): it draws its next frame while the last one is still on
    // the GPU, as with a window of its own, for one texture more than the
    // game's three.
    pair,
    // The game's first drawn into, its others in the window (pair_textures):
    // none more than its three, one more than its two. A game that waits on
    // the CPU for its texture waits for its last frame's drawing.
    single,
};

// Why the last extend() gave none, for the overlay's dump.
enum class Failure : std::uint8_t {
    none = 0,
    procs = 1,          // NVN functions missing
    game_textures = 2,  // none, too many, or already enough
    layout = 3,         // the window texture is not a plain 2D one
    memory = 4,         // the game's allocator had not enough to spare
    pool = 5,           // nvnMemoryPoolInitialize failed
    texture = 6,        // nvnTextureInitialize failed
    commands = 7,       // nvnCommandBufferInitialize failed
};
[[nodiscard]] Failure last_failure() noexcept;

// From nvnWindowBuilderSetTextures. When the game gave fewer textures than
// wanted, textures and count are set to the window's own, laid out as
// layout, and true is returned; the builder then gets those. leave: what
// the plugin's pool must keep free after them (the build that follows):
// the most textures that leave it, else the most that could be made.
// kind: in a shared or a pair one the window has as many as those say
// (wanted is not used).
[[nodiscard]] bool extend(const NvnProcs& procs, const nvn::WindowBuilder* builder, nvn::Texture* const* game,
    std::uint32_t game_count, std::uint32_t wanted, const instrument::TextureRecord& layout,
    nvn::Texture* const*& textures, std::uint32_t& count, std::size_t leave = 0, Kind kind = Kind::own) noexcept;

// The memory extend() takes from the plugin's pool for count textures of its
// own of layout (the overlay's suggested reserve counts it).
[[nodiscard]] std::size_t bytes_for(const instrument::TextureRecord& layout, std::uint32_t count) noexcept;

// Whether extend() would keep the textures made for the window before, laid
// out as this one, and in which kind of window (the memory bar's choice stays
// then).
[[nodiscard]] bool keeps(const instrument::TextureRecord& layout, bool& shared) noexcept;
// Those textures back to the pool, once their window is gone.
void release() noexcept;
// What the window's own textures hold of the pool, and what they would in a
// window shared with the game's.
[[nodiscard]] std::size_t bytes_now() noexcept;
[[nodiscard]] std::size_t bytes_if_shared() noexcept;

// The window is made from a copy of the builder that was given its textures.
void on_builder_copied(const nvn::WindowBuilder* from, const nvn::WindowBuilder* to) noexcept;

// From nvnWindowInitialize, once it returned.
void on_window(const nvn::WindowBuilder* builder, const nvn::Window* window, bool initialized) noexcept;

[[nodiscard]] bool owns(const nvn::Window* window) noexcept;
// The window bound shares the game's textures.
[[nodiscard]] bool shared() noexcept;
// Or a single one: the game draws every frame into the same texture.
[[nodiscard]] bool reused() noexcept;
[[nodiscard]] std::uint32_t window_texture_count() noexcept;
[[nodiscard]] std::uint32_t game_texture_count() noexcept;
[[nodiscard]] const nvn::Texture* game_texture(std::uint32_t index) noexcept;

// The window gave the game's acquire window texture real: the index of the
// game's texture it draws in instead.
[[nodiscard]] int on_acquire(int real) noexcept;
// The window texture behind the game's index, or -1.
// While the runtime presents: the game's next texture without touching the
// window (its real texture is the runtime's to acquire). real_of gives -1,
// or real, a window texture the runtime acquired for its present already.
[[nodiscard]] int acquire_virtual(int real = -1) noexcept;
// The one the game gets next, or -1.
[[nodiscard]] int next_game() noexcept;
[[nodiscard]] int real_of(int game) noexcept;
// NVN commands: the game's texture into the window texture, whole.
[[nodiscard]] std::uint64_t copy(int game, int real) noexcept;

} // namespace lsfg::plugin::framegen::virtual_window
