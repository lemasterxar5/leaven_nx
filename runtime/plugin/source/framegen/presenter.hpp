// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The present path, renut's PresentWorker on NVN. The game's present of a real
// frame hands it to the runtime's own thread (submit_frame) instead of reaching
// the display. That thread copies the frame out of the window texture, runs
// the chain, presents the generated frames into window textures it acquires,
// then presents the real one. The game's next acquire waits for it
// (before_draw), so the window and its textures only ever have one user.
// Every queue call, the game's and the runtime's, goes through one lock.

#include "../nvn_api.hpp"
#include "nvn_bridge.hpp"

#include <lsfg/common/protocol.hpp>
#include <lsfg/instrument/presentation.hpp>

#include <cstdint>

namespace lsfg::plugin::framegen {

// The game's NVN functions behind the hooks.
struct NvnChain {
    nvn::WindowAcquireTexture acquire{};
    nvn::QueuePresentTexture present{};
    nvn::QueueSubmitCommands submit{};
    nvn::QueueFenceSync fence_sync{};
    nvn::SyncWait sync_wait{};
    nvn::WindowSetPresentInterval set_interval{};
    nvn::WindowGetPresentInterval get_interval{};
    void* queue_flush{};
    void* queue_wait_sync{};  // nvnQueueWaitSync: the GPU waits, not the game's thread
    void* window_set_crop{};
};

// The settings the runtime starts from, for when the overlay's block is missing.
void seed(const protocol::ControlBlock& control) noexcept;

// The profile's presentation.window_textures (lsfg::profile::Presentation).
void seed_window_textures(std::uint8_t setting) noexcept;

// The game started with generation off (no profile, or one that does not
// enable it): none of its memory was set aside, so turning generation on
// from the overlay builds nothing until the profile is saved and the game
// restarted.
// by_itself: the antialiasing or the upscaler is on, which run without it.
void seed_start(bool generating, bool by_itself) noexcept;

// From nvnWindowBuilderSetTextures: when generation needs more textures than
// the game gave, the window's own (virtual_window.hpp).
// records: what is known of each texture of the game's.
[[nodiscard]] bool extend_window(const nvn::WindowBuilder* builder, nvn::Texture* const* game, std::uint32_t game_count,
    const instrument::TextureRecord* records, nvn::Texture* const*& textures, std::uint32_t& count) noexcept;
// Whether the game's textures for its window are to be made without
// compression: the antialiasing is on, or the upscaler without generation, and
// works in them (WindowImages).
[[nodiscard]] bool plain_textures() noexcept;

// Called once the game's device and functions are known.
void configure(const NvnProcs& procs, const NvnChain& chain) noexcept;

// The game's swapchain changed: generation stops until it is mapped again.
void on_swapchain(const instrument::SwapchainMap& map) noexcept;
void on_crop(const nvn::Window* window, CropRect crop) noexcept;
// True when the call is the runtime's to make (crop stays full while Mako
// upscales).
[[nodiscard]] bool owns_crop(const nvn::Window* window) noexcept;
// The game's interval, applied whenever the runtime is not presenting.
[[nodiscard]] bool on_interval(const nvn::Window* window, int interval) noexcept;

// Whether generation was off when the game started: nothing is built for the
// rest of the run, and the game is only watched.
[[nodiscard]] bool started_off() noexcept;

// Whether the next present of this window goes to the runtime.
[[nodiscard]] bool planned(const nvn::Window* window) noexcept;
[[nodiscard]] bool active() noexcept;

// Hands a real frame to the present thread. texture is the index the game
// presents: with a virtual window, one of its own textures.
void submit_frame(nvn::Queue* queue, nvn::Window* window, int texture) noexcept;

// From the game's NVN calls on its present thread: moves a pending frame on
// (generation, then presents) without waiting.
void poll() noexcept;
// Before the game's next commands, fence, finish or present, from any of its
// threads, and before its window changes or goes: the pair still to go out
// when a shared window's game got its texture back early (opt_early_start),
// waited for and presented. With commands, the queue they go to: another than
// the game presents on has the pair's copies over first. Nothing at any other
// time.
void settle(const nvn::Queue* queue = nullptr) noexcept;
// Before the game's next commands go to a queue: a shared window's game that
// sends its frame ahead of its acquire (policy::SendsFirst) has the last
// pair out first, waited for, or its copies would queue behind that frame.
void before_commands(const nvn::Queue* queue) noexcept;
// Right behind the game's commands, with its queue locked: with
// opt_start_at_once and a window of the plugin's own, the fence the game's next
// wait for its last frame is on (acquire_wait), ahead of the plugin's copies.
void note_commands(nvn::Queue* queue) noexcept;
// Once a wait of the game's own is over: such a game sends nothing until its
// next frame is ready, and the generation starts here, not then.
void after_wait(std::uint64_t waited_ns) noexcept;

// The game's time in its own NVN calls, for the overlay's timing
// (diag_t_*), from any thread: an nvnSyncWait acquire_wait did not answer,
// an nvnQueueFinish, a submit hook on the present thread (polls included)
// and an acquire hook. ns each.
void note_game_wait(std::uint64_t ns) noexcept;
void note_queue_finish(std::uint64_t ns) noexcept;
void note_submit_hook(std::uint64_t ns) noexcept;
void note_acquire_hook(std::uint64_t ns) noexcept;

// With a virtual window while frames run, the game's acquire is answered
// here (acquire_for_game, its own texture, its sync signalled) and the
// window's textures are the runtime's.
// Or the antialiasing by itself still has the last frame, in the game's own
// window: the game gets the index of its next texture ahead of the window,
// or -1 from acquire_for_game, and the window answers.
[[nodiscard]] bool owns_acquire(const nvn::Window* window) noexcept;
// The texture the window gave for the one the game presents: another only if
// it did not give them in turn. -1: none.
[[nodiscard]] int held_instead(const nvn::Window* window, int texture) noexcept;
[[nodiscard]] int acquire_for_game(nvn::Sync* sync) noexcept;
// From nvnSyncWait: a wait on the sync acquire_for_game gave the game, from
// then to its present, waits for its texture's last copy instead and gives
// that result (true); any other sync is the game's (false).
// In a shared window also from its present on: signalled, as the display's
// would be by then, until take_back.
[[nodiscard]] bool acquire_wait(nvn::Sync* sync, std::uint64_t timeout_ns, int& result) noexcept;
// The game acquires with this sync or fences it: it says something else now.
void take_back(const nvn::Sync* sync) noexcept;
// A game texture with no window texture yet (the runtime owned the window
// at its acquire), presented as it is.
void present_virtual(nvn::Queue* queue, nvn::Window* window, int game) noexcept;
// Waits until the present thread has finished with the window.
void before_draw() noexcept;
// Waits for everything in flight, then puts the interval, crop, limiter and
// refresh back (swapchain rebuild, HOME, dock change, exit).
void drain() noexcept;
// A window goes, or is about to be made again (null: whichever there is): the
// plugin keeps nothing of its textures' memory (WindowImages). What was in
// flight for it is not shown.
void let_go_of_window(const nvn::Window* window) noexcept;

// Whether the console is docked now.
[[nodiscard]] bool docked() noexcept;

// The queue lock every queue call takes; none in a game that started with
// generation off, where the runtime never uses the queue.
void lock_queue() noexcept;

// The runtime's GPU channel for the game's video decoder: from the
// decoder's thread, asks the present thread to give it back and waits
// (bounded) until it has; true when it is given back. reclaim_channel lets
// the present thread take it again.
[[nodiscard]] bool yield_channel(std::uint64_t timeout_ns) noexcept;
void reclaim_channel() noexcept;
void unlock_queue() noexcept;

} // namespace lsfg::plugin::framegen
