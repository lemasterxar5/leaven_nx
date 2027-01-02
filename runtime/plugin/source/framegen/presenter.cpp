// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lemasterxar5 (blacklight_reswitch)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "presenter.hpp"

#include "../limiter.hpp"
#include "../game_heap.hpp"
#include "../link.hpp"
#include "../symbols.hpp"
#include "../sync.hpp"
#include "../nv_session.hpp"
#include "../runtime_log.hpp"
#include "frame_gen.hpp"
#include "gpu.hpp"
#include "virtual_window.hpp"
#include "window_images.hpp"
#include "within.hpp"

#include <lsfg/common/image_graph.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/common/profile.hpp>
#include <lsfg/common/version.hpp>

#include <saltysd_dynamic.h>

#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include <sys/reent.h>

namespace lsfg::plugin::framegen {
namespace {

using protocol::GenerationMode;
using protocol::Optimization;

constexpr std::size_t worker_stack_size = 96U * 1024U;
constexpr std::size_t newlib_reent_tls_offset = 0x1f0;
constexpr std::uint32_t real_output = NvnBridge::max_outputs - 1U;
// Left free in the pool after a build, for each frame's command chunks.
constexpr std::size_t frame_margin = 1U << 20U;
// Below this a frame is not generated (deko3d would abort on a chunk).
constexpr std::size_t low_pool_bytes = 512U << 10U;
// What the last build left free, for the overlay's dump.
std::size_t g_free_after_build{};
constexpr std::uint32_t status_period = 15;  // real frames between status writes
constexpr int focus_in_focus = 1;
constexpr int operation_mode_console = 1;

using QueueFlush = void (*)(nvn::Queue*);
using WindowSetCrop = void (*)(nvn::Window*, int, int, int, int);
using SyncInitialize = int (*)(void*, nvn::Device*);
using OeQuery = int (*)();

// What the chain is built for. Anything else the frame decides by itself.
struct Build {
    std::uint32_t width{};   // generator
    std::uint32_t height{};
    std::uint32_t generated{};
    std::uint32_t flow{4};
    bool performance{true};
    bool base_level{};
    bool generate{};
    bool upscale{};  // Mako's image is made only when Mako runs
    // How far the bridge's copies reach (copy_extent): never less within a
    // window, so a crop that grows is copied whole again (tester's report:
    // copies recorded for the handheld crop left a docked one's far edges
    // as they were when the textures stay the same).
    std::uint32_t copy_width{};
    std::uint32_t copy_height{};
    // Mako alone with opt_mako_direct: its image may go (mako_alone_direct).
    bool mako_direct{};
    // One slot in the bridge, whatever the pool has (opt_one_frame).
    bool one_frame{};
    // Two, asked of the game when the pool has no room (opt_two_frames).
    bool two_frames{};
    // The bridge has an image NVN scales to the window (opt_scale_once).
    bool scale_once{};
    // LSFG's light form (opt_light), and what it does about ghosting
    // (opt_agree).
    bool light{};
    bool agree{};
    // Waits between waves from the compute engine (opt_compute_wait).
    bool compute_wait{};
    // FXAA or SMAA of the real frame before anything else (Antialias).
    protocol::Antialiasing antialiasing{protocol::Antialiasing::off};
    // The upscaler by itself, nothing generated: over the game's picture, in
    // the texture it is in (Gpu::upscale_within).
    bool scale{};
    // For these two, the textures the game draws into can be worked on where
    // they are (WindowImages): no capture is made when that is all it was for
    // (in_place).
    bool mapped{};
    // A window of the runtime's own may go without images of its size
    // (opt_few_copies, straight_from_drawn).
    bool few_copies{};
    friend bool operator==(const Build&, const Build&) = default;
};

// The antialiasing or the upscaler by themselves: nothing generated.
[[nodiscard]] bool works_alone(const Build& wanted) noexcept {
    return !wanted.generate && !wanted.upscale
        && (wanted.antialiasing != protocol::Antialiasing::off || wanted.scale);
}

// Mako's output straight into the generator's input when they are the same
// size: the draw between them was a copy (same texels, as the check showed
// for the draw and the blit), so a full-window image and a draw go.
[[nodiscard]] bool mako_into_input(const Build& wanted, const std::uint32_t width, const std::uint32_t height) noexcept {
    return wanted.upscale && wanted.generate && wanted.width == width && wanted.height == height;
}

// Mako stores the real frame's output itself (the copy of its image into
// the output was the same store again): an RGBA8 window's output straight
// (opt_mako_direct), a BGRX8 or BGRA8 one's through an RGBA8 view of its
// bytes, the channels in B, G, R order (opt_mako_direct_bgr). Each way once
// one frame showed the two the same bytes on the console (generate_frame's
// check); before that, and if they ever differ, the copy stays.
enum class MakoStore : std::uint8_t { copy, rgba, bgr };
// How a store's check against the copy or draw it replaces went: not run
// yet, the same bytes (used since), or not (never used).
enum class DirectCheck : std::uint8_t { unknown, same, differs };
std::atomic<DirectCheck> g_mako_direct[2]{};  // by way: rgba, bgr
// renut_lsfg_direct_out under the bridge (opt_direct_out): LSFG's generate
// pass stores the generated frame into its output itself when the draw
// after the chain is a copy: an RGBA8 window (the pass packs R, G, B, A in
// that order; a BGRX8 or BGRA8 output reads them in another), the generator
// at the window's size and the frame showing all of it. The draw read and
// wrote every texel at the same place (7 MB a generated frame at 720p).
// Once one frame showed the two the same bytes on the console
// (generate_frame's check); before that, and if they ever differ, the draw
// stays.
std::atomic<DirectCheck> g_lsfg_direct{};
[[nodiscard]] std::atomic<DirectCheck>& mako_direct(const MakoStore store) noexcept {
    return g_mako_direct[store == MakoStore::bgr ? 1 : 0];
}
// GPU timestamps: 1 Mako's end and the chain's start, 3 the chain's end,
// 4 and 5 around the whole list, 6 the antialiasing's end. The list's start
// is also that of its first work: the antialiasing, Mako or the chain,
// whichever comes first (work_start). Nothing is recorded between one's end
// and the next one's start (0 and 2 were the same moment written once more).
constexpr std::uint32_t timestamp_mako_end = 1;
constexpr std::uint32_t timestamp_chain_end = 3;
constexpr std::uint32_t timestamp_list_start = 4;
constexpr std::uint32_t timestamp_list_end = 5;
constexpr std::uint32_t timestamp_aa_end = 6;

// One row in eight of the check's frame, every byte of it (the pool is CPU
// uncached: 2 MB read at 1080p, where the whole frame was 16 MB on the
// game's thread), once.
constexpr std::uint32_t mako_check_row_step = 8;

// Alone, with no generator to feed, Mako then needs no image of its own on
// an RGBA8 window: the full-window image goes as well (a BGRX8 or BGRA8
// window's output takes the store in another order than the image's).
[[nodiscard]] bool mako_alone_direct(const Build& wanted, const std::uint32_t format) noexcept {
    return wanted.upscale && !wanted.generate && wanted.mako_direct && NvnBridge::rgba8_format(format)
        && mako_direct(MakoStore::rgba).load(std::memory_order_relaxed) == DirectCheck::same;
}

// The generator's part of a build: Mako's image changes nothing in it.
// What one real frame does.
struct Frame {
    nvn::Queue* queue{};
    nvn::Window* window{};
    int texture{-1};      // the window texture presented as the real frame
    int game{-1};         // with a virtual window, the game's texture it holds
    std::uint32_t source{};  // the bridge's index of the texture the real frame is in
    std::uint64_t submitted_ns{};
    std::uint64_t start_ns{};  // a shared window: when the game got its texture for it, 0 none
    bool generate{};
    bool upscale{};
    bool show_generated{true};
    std::uint32_t optimizations{};
    protocol::UpscaleFilter filter{protocol::UpscaleFilter::mako};
    bool fp16{};
    bool edges{};
    float sharpness{};
    float flat{};
    std::uint32_t max_generation_us{};
    bool check{};  // renut_lsfg_check on this frame
    bool generated_only{};  // DebugView::generated_only: the real frame's slot shows the generated one
    bool antialias{};       // the build has the antialiasing: over the capture, once (generate_frame)
    bool in_place{};        // or over the texture the game drew it in
    // The build has the upscaler by itself and this crop is to be larger: to
    // the texture's first shown_width columns and shown_height rows.
    bool scale{};
    std::uint32_t shown_width{};
    std::uint32_t shown_height{};
    // Not known yet how that texture is laid out: a strip of it, read both
    // ways, will say (WindowImages::note), and this frame goes as it is.
    bool strip{};
    std::uint32_t strip_x{};
    std::uint32_t strip_y{};
    CropRect crop{};  // the game's crop at this present: the part of the texture shown
};

NvnProcs g_procs{};
std::uint8_t g_window_textures{profile::Presentation::window_textures_auto};
// The game's window was made sharing its textures (virtual_window's shared).
bool g_shared_window{};
// The window got no textures for want of memory.
bool g_window_short{};
// A higher bar gives it to them: it was in the way, or the game's memory is
// mapped while it runs, as much as the bar says.
bool g_window_over_bar{};
NvnChain g_chain{};
bool g_configured{};
// Generation, the antialiasing and the upscaler were off when the game started: nothing is
// built, whatever the overlay asks (seed_start).
bool g_started_off{};
// Generation was: no shader caches were read for it nor its window made, so
// only the antialiasing and the upscaler run, by themselves.
bool g_started_ungenerated{};
// The antialiasing that game's build has: the last one asked for (to_carry).
protocol::Antialiasing g_carried{protocol::Antialiasing::off};
OeQuery g_operation_mode{};
OeQuery g_focus_state{};

// The last frame's capture was smoothed ("Antialiasing"), or upscaled without
// generation; a build could not have either (the worker's word to the present
// thread); and why it is left out though asked for, as the status says it.
std::atomic<bool> g_smoothed{false};
std::atomic<bool> g_enlarged{false};
std::atomic<bool> g_alone_short{false};
std::uint32_t g_left_out{};
// What is known of the textures the game gave its window, above all where
// their memory is. WindowImages takes those the game draws into, as far as
// that says; or the GPU said otherwise (a build, or a frame's strip).
std::array<instrument::TextureRecord, virtual_window::max_game_textures> g_game_records{};
bool g_drawn_maps{};
std::atomic<bool> g_drawn_unmapped{false};
std::uint32_t g_extend_word{};  // diag_window_extend
std::uint32_t g_strips{};       // frames with a strip, for the place of the next

Mutex g_queue_lock{};
Mutex g_state_lock{};
CondVar g_wake{};
CondVar g_idle{};

// opt_start_at_once: who has the frame in flight whose capture is on the
// GPU. waiting: the worker waits for that capture and nothing else is its
// own; starting: the worker records and submits the generation, and the
// frame, the generator and the plugin's queue are the worker's until it is
// none again; taken: the present thread took the frame back first, and the
// worker still has to come out of its wait on the slot's sync.
enum class Starter : std::uint32_t { none, waiting, starting, taken };
std::atomic<Starter> g_starter{Starter::none};
bool g_start_pending{};  // guarded by g_state_lock
std::uint32_t g_start_slot{};
// The worker one step over the thread the game presents on: at the same
// priority on the same core it would not run until that one stops.
std::atomic<int> g_start_priority{-1};
// Whether the last generation was started by the worker.
std::atomic<bool> g_started_apart{false};

Thread g_thread{};
alignas(0x1000) std::array<std::byte, worker_stack_size> g_stack{};
bool g_thread_started{};

// Guarded by g_state_lock.
bool g_frame_pending{};
bool g_busy{};
// A frame handed to the worker and not yet done (builds are not waited for
// by the game's threads).
bool g_frame_busy{};
NvnObject g_acquire_sync{};
bool g_acquire_ready{};
// The game's own textures free again (acquire_wait): a fence on its queue
// right after the capture that read each one last. fenced: there is one.
std::array<NvnObject, virtual_window::max_game_textures> g_texture_free{};
std::array<std::atomic<bool>, virtual_window::max_game_textures> g_texture_fenced{};
bool g_texture_free_ready{};
// The game sends commands to a queue other than the one it presents on.
std::atomic<bool> g_queue_apart{};
// The sync the game's acquire got while the runtime presents and the game
// texture it was for, from that acquire to the game's present.
std::atomic<nvn::Sync*> g_game_sync{nullptr};
std::atomic<int> g_game_sync_texture{-1};
std::atomic<std::uint32_t> g_game_sync_waits{0};
std::atomic<std::uint32_t> g_game_sync_sooner{0};
std::atomic<std::uint32_t> g_game_sync_max_us{0};
// The game's last frame drawn (opt_start_at_once): a fence on its queue right
// behind the last commands it sent for it, ahead of the plugin's copies. One
// a frame, in turns: the frame being sent fences g_drawn_now, its present
// makes it g_drawn_last, the next acquire takes it from there (-1: none).
std::array<NvnObject, 4> g_drawn{};
bool g_drawn_ready{};
std::atomic<bool> g_drawn_wanted{false};
std::array<std::atomic<bool>, 4> g_drawn_fenced{};
std::atomic<std::uint32_t> g_drawn_now{0};
std::atomic<int> g_drawn_last{-1};
std::atomic<int> g_game_sync_drawn{-1};  // for the wait on g_game_sync
// Frames the present thread stopped there a millisecond or more, up to
// drawn_holds_known: then the game is one that does (one_frame_wanted), for
// the rest of the run.
std::atomic<std::uint32_t> g_drawn_holds{0};
constexpr std::uint32_t drawn_holds_known = 60;
// How much later than its texture is free the game goes on, at the most, with
// LSFG's light form (acquire_wait): what that form saves. 0: the whole chain.
std::atomic<std::uint32_t> g_light_hold_ns{0};
// The syncs of a shared window's frames the game has presented since, each
// until the game acquires with it or fences it again (acquire_wait).
std::array<std::atomic<nvn::Sync*>, 4> g_presented_syncs{};
std::uint32_t g_presented_next{};
// Set when the GPU or the worker took too long: generation is given up for
// the rest of the run, so nothing can hold the game.
std::atomic<bool> g_abandoned{false};
constexpr std::uint64_t gpu_timeout_ns = 250'000'000ULL;
constexpr std::uint64_t frame_timeout_ns = 400'000'000ULL;

// Frames of the game since the runtime last put a texture on screen: a
// count, not a time, so a pause (HOME, a loading stall) is not taken for it.
std::uint32_t g_frames_unshown{};
constexpr std::uint32_t black_frames = 20;

// The window's present interval. With its lock on, NX-FPS's hook ignores a
// positive interval (the game's) and takes a negative one (its own): a
// positive one that did not take is sent again negative.
void set_pace(nvn::Window* const window, const int interval) noexcept {
    if (g_chain.set_interval == nullptr || window == nullptr) {
        return;
    }
    g_chain.set_interval(window, interval);
    if (g_chain.get_interval != nullptr && g_chain.get_interval(window) != interval) {
        g_chain.set_interval(window, -interval);
    }
}

void stage(const std::uint32_t step) noexcept {
    link::set(protocol::diag_worker_stage, step);
}

const char* g_failure{"waiting for the game's swapchain"};

// The profile's reserve_mb that would have covered what the plugin lacked
// this run (StatusBlock::reserve_needed_mb): what it uses and what it asked
// for, a margin, in steps of 4 MB. Kept at its highest: docked play needs
// more than handheld, and the overlay offers the most.
std::atomic<std::uint32_t> g_reserve_needed_mb{0};

void note_short(const std::size_t more) noexcept {
    if (!game_heap::ready()) {
        return;
    }
    const std::size_t pool = game_heap::pool_bytes();
    const std::size_t free = game_heap::free_bytes();
    const std::size_t total = (pool > free ? pool - free : 0U) + more + (2U << 20U);
    std::uint32_t mb = static_cast<std::uint32_t>((total + (1U << 20U) - 1U) >> 20U);
    mb = std::min((mb + 3U) & ~3U, profile::Presentation::max_reserve_mb);
    std::uint32_t seen = g_reserve_needed_mb.load(std::memory_order_relaxed);
    while (mb > seen && !g_reserve_needed_mb.compare_exchange_weak(seen, mb, std::memory_order_relaxed)) {
    }
}

// The window got no textures because the game has no memory to give (Breath of
// the Wild): a higher bar brings none, only what is set aside before it starts.
[[nodiscard]] const char* window_needs_aside() noexcept {
    static std::array<char, protocol::message_capacity> message{};
    // Set aside before its start, it could end there: it gave what it had.
    std::snprintf(message.data(), message.size(),
        game_heap::takes_startup_block()
            ? "the game cannot spare the %u MB the generator needs"
            : "this game gives no memory once it runs: set %u MB aside for its next start",
        static_cast<unsigned>(g_reserve_needed_mb.load(std::memory_order_relaxed)));
    return message.data();
}

// What a wait that ran out of time was for. A black screen is not taken
// back: the window stays the game's until restart.
enum class Stall : std::uint32_t { gpu = 1, sync = 2, frame = 3, black = 4 };

// diag_timeouts: bits 0-7 waits given up, 8-15 times generation came back,
// 16-19 the last one's Stall, bit 20 docked then.
std::uint32_t g_timeouts{};
std::uint32_t g_recoveries{};
std::uint32_t g_stall_word{};
Stall g_stall{};
std::uint64_t g_abandoned_at{};
std::uint64_t g_recovered_at{};
// Up to the GPU catching up, then this long without generation: 2 s, twice
// as long for each stall within a minute of the last return, up to 32 s.
std::uint64_t g_recover_after_ns{};
constexpr std::uint64_t first_recover_ns = 2'000'000'000ULL;
constexpr std::uint64_t last_recover_ns = 32'000'000'000ULL;

[[nodiscard]] std::uint64_t now_ns() noexcept;
[[nodiscard]] bool docked_now() noexcept;

void publish_timeouts() noexcept {
    link::set(protocol::diag_timeouts, std::min(g_timeouts, 255U) | (std::min(g_recoveries, 255U) << 8U)
            | g_stall_word);
}

void abandon(const Stall stall = Stall::gpu) noexcept {
    if (!g_abandoned.exchange(true)) {
        const std::uint64_t now = now_ns();
        g_stall = stall;
        g_abandoned_at = now;
        g_recover_after_ns = g_recovered_at != 0 && now - g_recovered_at < 60'000'000'000ULL
            ? std::min(std::max(g_recover_after_ns, first_recover_ns) * 2U, last_recover_ns)
            : first_recover_ns;
        ++g_timeouts;
        g_stall_word = (static_cast<std::uint32_t>(stall) << 16U) | (docked_now() ? 1U << 20U : 0U);
        publish_timeouts();
        if (stall != Stall::black) {
            g_failure = "the GPU fell behind: generation paused until it caught up";
        }
    }
}

// NVN's sync waits with a bound: a wait that does not end is given up.
[[nodiscard]] bool gpu_wait(nvn::Sync* const sync) noexcept;
bool g_build_pending{};
Frame g_frame{};
Build g_wanted_build{};

// The worker's, and the game thread's while the worker is idle.
Gpu g_gpu;
NvnBridge g_bridge;
std::unique_ptr<FrameGen> g_gen;
std::unique_ptr<OwnImage> g_upscaled;
// Only with "Antialiasing" on, and null then too when it could not be made.
std::unique_ptr<Antialias> g_antialias;
// Only with the upscaler on and nothing generated.
std::unique_ptr<Within> g_within;
// Only while either works in the game's textures, and gone before
// the game has their memory back (let_go_of_window).
std::unique_ptr<WindowImages> g_window_images;
std::uint64_t g_window_images_generation{};
Build g_built{};
bool g_build_ok{};
std::atomic<bool> g_build_failed_once{false};
bool g_gpu_failed{};
std::uint32_t g_draw_into_history{};  // 1 when the bridge's inputs are the history (NvnBridge::from_drawn)
// The bridge slot the next frame is captured into (run_frame), and the
// slots whose sync was fenced since the bridge was made (one never fenced
// is never waited on).
std::uint32_t g_next_slot{};
std::array<bool, NvnBridge::max_slots> g_slot_fenced{};

// The game thread's.
instrument::SwapchainMap g_map{};
bool g_map_valid{};
std::uint64_t g_map_generation{};
std::uint64_t g_bridge_generation{};
CropRect g_game_crop{};
bool g_crop_seen{};
int g_game_interval{1};
int g_applied_interval{0};    // the present interval the runtime set last, 0 none
// Refreshes each present stays on screen at least: a generated frame, the
// real frame after it, and a real frame shown alone (the pair's time).
int g_pace_generated{1};
int g_pace_real{1};
int g_pace_alone{1};
// x2's steady pace (policy::SteadyPace, ControlBlock::pace_as_ready): the
// model of the window, its refresh, and the pair being presented: when its
// real frame gives way to the next pair (0: the pace's own interval), what
// the present being made shows, and the last real frame's content.
policy::SteadyPace g_steady;
std::uint64_t g_refresh_ns{16'666'667ULL};
std::uint64_t g_pair_due_ns{};
std::uint64_t g_present_content_ns{};
std::uint64_t g_last_real_ns{};
bool g_steady_holding{};
// The game under 30 real (x2 under 60), what the steady pace is for: from
// 29 down, back off from 30.5 up, so a game at 30 does not flap.
bool g_steady_low{};
constexpr std::uint64_t steady_low_enter_ns = 34'500'000ULL;
constexpr std::uint64_t steady_low_leave_ns = 32'800'000ULL;
// Low latency (ControlBlock::low_latency): under 30 real with the window's
// queue holding the pairs, the game's present comes back when the pair it
// presented goes on screen (policy::SteadyRelease). The kind of the last
// present the model followed (a pair starts with a generated frame after a
// real one, or with a real frame alone); whether a pair was presented since
// the last capture, and before this present's; the slot this present
// captured into; when the game's present came back last; the hold, for
// the status.
policy::SteadyRelease g_release;
policy::SteadyPace::Kind g_last_kind{policy::SteadyPace::Kind::alone};
bool g_pair_since_capture{};
bool g_pair_before_capture{};
bool g_captured_now{};
std::uint32_t g_capture_slot{};
std::uint64_t g_last_back_ns{};
std::atomic<bool> g_release_holding{};
// From a generation's submit to its pair's presents (an average): where the
// generated frame's timestamp expects them.
std::uint64_t g_present_lead_ns{4'000'000ULL};
// A shared window (virtual_window::shared): when the game got its texture
// for the frame it is on, and whether it gets the next one a refresh later
// (policy::StartHold); whether the runtime's last window texture still has
// its display's sync to wait for.
policy::StartHold g_start_hold;
std::uint64_t g_frame_start_ns{};
bool g_release_unseen{};
// opt_early_start: the last frame of a shared window's game started with the
// pair before it still being generated, and that pair is still to go out. Its
// real frame is read out of the texture the game has back, so it goes out
// before anything more of the game's does (settle), on whichever of the
// game's threads sends that, one at a time. Out, its copies are on the queue
// the game presents on until that frame is drawn.
enum class Pair : std::uint8_t { none, owed, queued };
bool g_started_early{};
std::atomic<Pair> g_pair{};
Mutex g_pair_lock{};
bool g_settling{};
// A shared window's game that sends its frame before it asks for the texture
// (policy::SendsFirst): whether it asked for one since its last present.
policy::SendsFirst g_sends_first;
std::atomic<bool> g_asked{};
// diag_t_layout as the last build left it.
std::uint32_t g_layout_word{};
// The thread the game presents on: the frames run there.
const void* g_present_thread{};
std::uint32_t g_real_milli{}; // the game's real frames per second, x1000
bool g_active{};
// The window's crop is the runtime's: the whole window with the upscaler and
// generation; with the upscaler by itself, each present's own (show_part).
bool g_crop_owned{};
CropRect g_shown_part{};
nvn::Window* g_active_window{};
protocol::ControlBlock g_control{};
policy::AutoController g_auto;
policy::Pacing g_pacing;
// The same without the waits for a window texture, which the pace itself
// makes: x2_pace taken from the whole period kept a game at the rate a slow
// moment had left it. Pokemon Sword docked, back from a loading screen: 2 + 1
// held each pair 50 ms, so 50 ms were measured, and one late frame a second
// was enough to never go back to 1 + 1: 20 real fps, and a game whose speed
// is its frame rate in slow motion. Waits on the GPU stay in it.
policy::Pacing g_own_pacing;
std::uint64_t g_display_held_ns{};
GenerationMode g_mode{GenerationMode::off};
bool g_docked{};
std::uint64_t g_last_submit_ns{};
std::uint64_t g_last_idle_ns{};
std::uint32_t g_frames{};

// Statistics the worker writes and the game thread publishes.
std::atomic<std::uint32_t> g_gen_time_us{};
std::atomic<std::uint32_t> g_gen_time_max_us{};
std::atomic<std::uint32_t> g_upscale_time_us{};
// Whether the last frame's Mako stored the real frame's output itself.
std::atomic<bool> g_mako_output{};
// Whether LSFG stored the last generated frame shown itself (no draw).
std::atomic<bool> g_lsfg_output{};
// Whether NVN scaled the last generated frame shown (opt_scale_once).
std::atomic<bool> g_scaled_output{};
std::atomic<std::uint64_t> g_missed{};
// Generated frames presented, and the game thread's last look at the count.
std::atomic<std::uint64_t> g_generated_presents{};
std::uint64_t g_generated_seen{};
std::uint64_t g_generated_seen_ns{};
std::uint32_t g_generated_milli{};
// renut_lsfg_check: read-backs and their counts.
std::unique_ptr<Block> g_check_block;
std::uint32_t g_check_bytes{};
std::unique_ptr<OwnImage> g_check_input;
// LSFG's check (g_lsfg_direct): the draw its store replaces goes into an
// image laid out as the generated frame's output (init_like_output), in
// memory of its own, CPU uncached as the pool is (3.5 MiB at 720p): made
// for the check, dropped once it ran.
struct LsfgTwin {
    Block memory;
    DkImageLayout layout{};
    DkImage image{};
};
std::unique_ptr<LsfgTwin> g_lsfg_twin;
std::atomic<std::uint32_t> g_checks{};
std::atomic<std::uint32_t> g_check_failures{};
std::uint64_t g_next_check_ns{};
std::atomic<bool> g_history_valid{};

// Where a real frame's time goes (diag_t_*): sums over two seconds of
// generation, published at their end by the present thread. Relaxed
// atomics: the waits run on whichever thread shows the frames, the game's
// own waits on any of its threads.
struct Timing {
    std::atomic<std::uint64_t> period{};
    std::atomic<std::uint64_t> period_max{};
    std::atomic<std::uint64_t> held{};
    std::atomic<std::uint64_t> held_max{};
    std::atomic<std::uint64_t> capture_wait{};
    std::atomic<std::uint64_t> gen_wait{};
    std::atomic<std::uint64_t> presents{};
    std::atomic<std::uint64_t> acquires{};
    std::atomic<std::uint64_t> game_wait_present{};
    std::atomic<std::uint64_t> game_wait_other{};
    std::atomic<std::uint32_t> game_calls_present{};
    std::atomic<std::uint32_t> game_calls_other{};
    std::atomic<std::uint64_t> finish{};
    std::atomic<std::uint64_t> lock{};
    std::atomic<std::uint64_t> submit_hooks{};
    std::atomic<std::uint64_t> acquire_hooks{};
    std::atomic<std::uint64_t> capture_latency{};
    std::atomic<std::uint32_t> capture_seen{};
    std::atomic<std::uint64_t> gen_latency{};
    std::atomic<std::uint32_t> gen_seen{};
    std::array<std::atomic<std::uint32_t>, 3> heads{};
    std::array<std::atomic<std::uint32_t>, 3> captures{};
    std::atomic<std::uint32_t> polls{};
    std::atomic<std::uint32_t> moved{};
    // Low latency (diag_t_release, t_intervals, t_screen, t_finishing).
    std::atomic<std::uint64_t> release_held{};
    std::atomic<std::uint32_t> release_frames{};
    std::atomic<std::uint64_t> release_lead{};
    std::atomic<std::uint32_t> release_pairs{};
    std::array<std::atomic<std::uint32_t>, 4> intervals{};
    std::atomic<std::uint64_t> screen{};
    std::atomic<std::uint64_t> screen_max{};
    std::atomic<std::uint32_t> screens{};
    std::atomic<std::uint64_t> to_done{};
    std::atomic<std::uint32_t> to_done_seen{};
};
Timing g_timing;
std::uint64_t g_timing_start{};
std::uint32_t g_timing_frames{};
constexpr std::uint64_t timing_window_ns = 2'000'000'000ULL;

void add(std::atomic<std::uint64_t>& sum, const std::uint64_t value) noexcept {
    sum.fetch_add(value, std::memory_order_relaxed);
}
void bump(std::atomic<std::uint32_t>& count) noexcept {
    count.fetch_add(1, std::memory_order_relaxed);
}
void keep_max(std::atomic<std::uint64_t>& most, const std::uint64_t value) noexcept {
    std::uint64_t seen = most.load(std::memory_order_relaxed);
    while (value > seen && !most.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {
    }
}

[[nodiscard]] std::uint64_t now_ns() noexcept {
    return armTicksToNs(armGetSystemTick());
}

[[nodiscard]] float milli(const std::uint16_t value) noexcept {
    return static_cast<float>(value) / 1000.0F;
}

void flush(nvn::Queue* const queue) noexcept {
    reinterpret_cast<QueueFlush>(g_chain.queue_flush)(queue);
}

void set_crop(nvn::Window* const window, const CropRect crop) noexcept {
    reinterpret_cast<WindowSetCrop>(g_chain.window_set_crop)(window, crop.x, crop.y, crop.width, crop.height);
}

[[nodiscard]] bool docked_now() noexcept {
    return g_operation_mode != nullptr && g_operation_mode() == operation_mode_console;
}

[[nodiscard]] bool in_focus() noexcept {
    return g_focus_state == nullptr || g_focus_state() == focus_in_focus;
}

[[nodiscard]] bool has(const std::uint32_t optimizations, const Optimization bit) noexcept {
    return (optimizations & static_cast<std::uint32_t>(bit)) != 0;
}

// ---- the worker ---------------------------------------------------------

// Whether the generator made serves this build: its size and settings, not
// the last build's (a new window resets that, and a generator of the same
// size was made again while the old one still held its 14 MB). outside: its
// history is the bridge's (from_drawn).
[[nodiscard]] bool generator_serves(const Build& wanted, const bool outside) noexcept {
    if (!g_gen) {
        return false;
    }
    const GenConfig& config = g_gen->config();
    return config.width == wanted.width && config.height == wanted.height
        && config.generated_frames == wanted.generated && config.flow_denominator == wanted.flow
        && config.performance == wanted.performance && config.sampler_base_level == wanted.base_level
        && config.light == wanted.light && config.agree == wanted.agree && config.compute_wait == wanted.compute_wait
        && config.outside_history == outside;
}

// Whether the generator runs LSFG's light form: with the option on, but for
// the A/B check, which compares the whole chain's own image.
[[nodiscard]] bool light_wanted() noexcept {
    return has(g_control.optimizations, protocol::opt_light) && g_control.check_period_s == 0;
}

// NVN laid the scaled image out in another way: not asked for again.
bool g_scaled_refused{};

// The size of the bridge's image that NVN scales to the window, 0 by 0 for
// none: a generator smaller than an RGBA8 window (56 is its sRGB).
[[nodiscard]] policy::Extent scaled_extent(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    constexpr std::uint32_t rgba8_srgb = 56;
    if (g_scaled_refused || !wanted.generate || !wanted.scale_once || wanted.width >= window_width || wanted.height >= window_height
        || (!NvnBridge::rgba8_format(window_format) && window_format != rgba8_srgb)) {
        return policy::Extent{0, 0};
    }
    return policy::Extent{wanted.width, wanted.height};
}

// opt_few_copies: whether a window of the runtime's own, with so many
// textures for the game to draw into in turn, may go without images of its
// size. A frame's texture stays as the game left it until its pair is out
// only when there are more of them than the bridge has slots. renut_lsfg_check
// wants the output the whole chain's frame is drawn into. With Mako chosen it
// is never so: it comes and goes as the game draws less than its window or
// not, and the generator would be made again each time.
[[nodiscard]] bool few_copies_for(const bool one_frame, const std::uint32_t game_textures,
    const protocol::UpscaleSettings& upscaler) noexcept {
    return has(g_control.optimizations, protocol::opt_few_copies) && g_control.check_period_s == 0
        && upscaler.mode == protocol::UpscaleMode::off && game_textures > (one_frame ? 1U : NvnBridge::max_slots);
}

// Whether a build takes each frame from the texture the game drew it in, in a
// window of the runtime's own: NvnBridge::several. Mako wants the real frame
// at the window's size, and the antialiasing a picture to work on.
[[nodiscard]] bool straight_from_drawn(const Build& wanted) noexcept {
    return wanted.few_copies && !g_shared_window && wanted.generate && !wanted.upscale
        && wanted.antialiasing == protocol::Antialiasing::off;
}

// Whether the bridge does without images of the window's size: in a shared
// window the real frame is copied there from the texture the game drew it
// in, still whole, as the game gets it back only once the pair is out; and
// that texture, scaled by NVN into the image of opt_scale_once, is the
// generator's input before the generated frame takes the image. What they
// took pays for the texture the shared window adds (Splatoon 2 docked, 22 MB
// set aside in all: neither fitted with the other). In a window of its own too
// (straight_from_drawn): two copies of the window's size and its image fewer.
[[nodiscard]] bool from_drawn(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    // The antialiasing works in that texture too, if the GPU can; else on the
    // capture, as it does with an upscaler or a window of the runtime's own.
    // So does the upscaler by itself.
    if (works_alone(wanted)) {
        return wanted.mapped;
    }
    const bool smooths = wanted.antialiasing != protocol::Antialiasing::off;
    return (straight_from_drawn(wanted) || (g_shared_window && !wanted.upscale && (!smooths || wanted.mapped)))
        && scaled_extent(wanted, window_width, window_height, window_format).width != 0;
}

// Whether the real frame is smoothed, or upscaled, in the texture the game
// drew it in (NvnBridge::in_place).
[[nodiscard]] bool in_place(const Build& wanted, const std::uint32_t window_width, const std::uint32_t window_height,
    const std::uint32_t window_format) noexcept {
    return (wanted.antialiasing != protocol::Antialiasing::off || wanted.scale)
        && from_drawn(wanted, window_width, window_height, window_format);
}

// The bridge's outputs: the generated frame's, and the real one's with Mako.
// The antialiasing or the upscaler by themselves have none: the real frame
// goes back from the capture they worked on.
[[nodiscard]] constexpr std::uint32_t outputs_for(const Build& wanted) noexcept {
    return wanted.upscale ? 2U : wanted.generate ? 1U : 0U;
}

// One of a bridge's slots in a build, when it has that many.
[[nodiscard]] std::size_t bridge_slot_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format, const std::uint32_t slots) noexcept {
    const policy::Extent scaled = scaled_extent(wanted, window_width, window_height, window_format);
    const bool drawn = from_drawn(wanted, window_width, window_height, window_format);
    return NvnBridge::slot_bytes(window_width, window_height, outputs_for(wanted), scaled.width, scaled.height, drawn,
        in_place(wanted, window_width, window_height, window_format), drawn && straight_from_drawn(wanted) ? slots : 0U);
}

// Whether the generator's history is the bridge's (NvnBridge::has_inputs): with
// two slots it is not. Those a bridge there is has are those it will have.
[[nodiscard]] bool history_outside(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format, const bool two_slots = false) noexcept {
    return from_drawn(wanted, window_width, window_height, window_format)
        && !(straight_from_drawn(wanted) && (two_slots || (g_bridge.valid() && g_bridge.slots() > 1U)));
}

// What the bridge takes of the pool in a build: one slot when it is made for
// the first time (the second only from what is left), the difference when it
// is made again for the image scaled once, nothing when it is kept.
[[nodiscard]] std::size_t bridge_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    const std::uint32_t outputs = outputs_for(wanted);
    const policy::Extent scaled = scaled_extent(wanted, window_width, window_height, window_format);
    const bool drawn = from_drawn(wanted, window_width, window_height, window_format);
    const bool inside = in_place(wanted, window_width, window_height, window_format);
    const std::size_t slot = bridge_slot_bytes(
        wanted, window_width, window_height, window_format, g_bridge.valid() ? g_bridge.slots() : 1U);
    if (!g_bridge.valid() || g_bridge.output_count() != outputs) {
        // Pitch-linear, no row lost; 64 KiB to align the block.
        return slot + (64U << 10U);
    }
    if (g_bridge.scaled_width() != scaled.width || g_bridge.scaled_height() != scaled.height
        || g_bridge.from_drawn() != drawn || g_bridge.in_place() != inside) {
        const std::size_t whole = g_bridge.slots() * slot;
        return whole - std::min(whole, g_bridge.storage_bytes());
    }
    return 0;
}

// The generator's images, a piece at a time in the order it makes them.
// outside: the bridge has its history (from_drawn).
template <typename Piece>
void generator_pieces(const Build& wanted, const bool outside, Piece&& piece) noexcept {
    const std::size_t pixels = std::size_t{wanted.width} * wanted.height;
    const policy::FlowFraction flow = policy::flow_fraction({wanted.width, wanted.height}, wanted.flow);
    graph::Config config;
    config.performance = wanted.performance;
    config.generated_frames = std::max(wanted.generated, 1U);
    config.flow_numerator = flow.numerator;
    config.flow_denominator = flow.denominator;
    const graph::Extent output{wanted.width, wanted.height};
    graph::Graph chain;
    const bool known = succeeded(graph::build(config, chain));
    // The light form has no generated image, nor those of the passes it
    // leaves out.
    backend::light::Plan plan;
    const bool light = wanted.light && known && backend::light::plan(chain, plan);
    for (std::uint32_t index = 0;
         index < (outside ? 0U : graph::history_image_count) + (light ? 0U : wanted.generated); ++index) {
        piece(OwnImage::bytes(wanted.width, wanted.height));
    }
    piece((known ? backend::light::laid_out_bytes(chain, light ? &plan : nullptr, output, wanted.agree)
                 : pixels * 4U * 4U)
        + (16U << 10U));
}

// The memory of its own the antialiasing needs in a build: none when what it
// writes down fits where the frame has nothing yet, the slot's output or, when
// NVN scales the generated frame, that one's image and the generator's input
// (generate_frame gives it the same two).
[[nodiscard]] std::size_t antialias_own_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    const policy::Extent scaled = scaled_extent(wanted, window_width, window_height, window_format);
    const std::size_t slot = NvnBridge::free_bytes(
        window_width, window_height, outputs_for(wanted), scaled.width, scaled.height);
    const std::size_t input = !wanted.generate                         ? 0U
        : from_drawn(wanted, window_width, window_height, window_format) ? NvnBridge::scaled_bytes(scaled.width, scaled.height)
                                                                         : OwnImage::usable_bytes(wanted.width, wanted.height);
    return aa::place(wanted.antialiasing, window_width, window_height, aa::Scratch{0, slot}, aa::Scratch{0, input}).fits
        ? 0U
        : aa::own_bytes(wanted.antialiasing, window_width, window_height);
}

// Whether the upscaler's rows there are do for a window.
[[nodiscard]] bool within_serves(const std::uint32_t window_width) noexcept {
    return g_within && g_within->width() == window_width;
}

// Whether the antialiasing there is does for a build.
[[nodiscard]] bool antialias_serves(const Build& wanted, const std::size_t own) noexcept {
    return g_antialias && g_antialias->kind() == wanted.antialiasing && g_antialias->own() == own;
}

// What a build takes from the pool, a piece at a time in the order it makes
// them. What is made already and kept is not counted. two_slots: a bridge
// made anew with two.
template <typename Piece>
void each_piece(const Build& wanted, const std::uint32_t window_width, const std::uint32_t window_height,
    const std::uint32_t window_format, Piece&& piece, const bool two_slots = false) noexcept {
    const bool outside = history_outside(wanted, window_width, window_height, window_format, two_slots);
    if (!g_gpu.valid()) {
        for (const std::uint32_t part : Gpu::pieces) {
            piece(std::size_t{part});
        }
    }
    // One slot: the second is made only from what is left (build).
    if (two_slots) {
        piece(2U * bridge_slot_bytes(wanted, window_width, window_height, window_format, 2U));
    } else {
        piece(bridge_bytes(wanted, window_width, window_height, window_format));
    }
    if (wanted.upscale && !g_upscaled && !mako_into_input(wanted, window_width, window_height)
        && !mako_alone_direct(wanted, window_format)) {
        piece(OwnImage::bytes(window_width, window_height));
    }
    if (wanted.generate && !generator_serves(wanted, outside)) {
        // The shader cache read: its copies until loaded (150 KiB in 25
        // files), its code block, tables and descriptors.
        piece(std::size_t{6U << 16U});
        piece(std::size_t{4U << 16U});
        generator_pieces(wanted, outside, piece);
    }
    if (wanted.antialiasing != protocol::Antialiasing::off) {
        const std::size_t own = antialias_own_bytes(wanted, window_width, window_height, window_format);
        if (!antialias_serves(wanted, own)) {
            piece(Antialias::fixed_bytes);
            piece(own == 0 ? 0U : own + (8U << 10U));
        }
    }
    if (wanted.scale && !within_serves(window_width)) {
        piece(Within::bytes(window_width));
        // "Smooth edges" (Gpu::marks_fit).
        piece(mako::marks_bytes(window_width, window_height));
    }
    // Small blocks, wherever they fit.
    for (std::uint32_t part = 0; part < 4U; ++part) {
        piece(frame_margin / 4U);
    }
}

// All of it. Sparking Zero's build at 720p took 26.5 MiB; this asks 33.
[[nodiscard]] std::size_t build_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    std::size_t bytes = 0;
    each_piece(wanted, window_width, window_height, window_format, [&bytes](const std::size_t piece) noexcept {
        bytes += piece;
    });
    return bytes;
}

// ---- the memory bar (ControlBlock::memory_mb) ---------------------------

[[nodiscard]] std::size_t pool_used() noexcept {
    const std::size_t pool = game_heap::pool_bytes();
    const std::size_t free = game_heap::free_bytes();
    return pool > free ? pool - free : 0U;
}

// The build with a generator of these lines.
[[nodiscard]] Build at_height(Build wanted, const policy::Extent window, const std::uint32_t lines) noexcept {
    const policy::Extent extent = policy::generator_extent(window, lines);
    wanted.width = extent.width;
    wanted.height = extent.height;
    return wanted;
}

// Whether the pool can have this build's memory within the bar, after that
// of a window's textures (none of them when they are made already), and
// takes from the game what it lacks for it. why: what it was refused for.
// two_slots: with the bridge's second one, from what the pool has already.
[[nodiscard]] bool room_for(const Build& wanted, const policy::Extent window, const std::uint32_t format,
    const std::size_t texture, const std::uint32_t textures, std::uint32_t& why,
    const bool two_slots = false) noexcept {
    std::array<std::size_t, game_heap::max_pieces> pieces{};
    std::size_t count = 0;
    std::size_t bytes = 0;
    const auto add = [&](const std::size_t piece) noexcept {
        if (piece != 0 && count < pieces.size()) {
            pieces[count++] = piece;
            bytes += piece;
        }
    };
    for (std::uint32_t index = 0; index < textures; ++index) {
        add(texture);
    }
    each_piece(wanted, window.width, window.height, format, add, two_slots);
    if (pool_used() + bytes > game_heap::limit()) {
        why = protocol::memory_over_bar;
        return false;
    }
    if (game_heap::prepare(std::span<const std::size_t>{pieces.data(), count}, !two_slots)) {
        return true;
    }
    why = game_heap::refused();
    return false;
}

// The generator's size within the bar, chosen once for a window, settings and
// an amount: the tallest whose memory can be had, from the height asked for
// down (policy::lower_height).
struct Fit {
    bool valid{};
    std::uint64_t generation{};
    std::uint32_t memory_mb{};
    Build asked{};           // at the height asked for, the copies' reach aside
    bool antialiased{};      // with the antialiasing asked for: there was memory for it too
    std::uint32_t lines{};   // 0: none fits
    std::uint32_t why{};     // why not more of them (protocol::MemoryRefusal)
    std::size_t base{};      // the pool's in use without a build
    // What a build takes at each height, for the bar to move without a new
    // one when it changes nothing.
    static constexpr std::size_t most = 12;
    std::array<std::uint32_t, most> heights{};
    std::array<std::size_t, most> bytes{};
    std::size_t count{};

    [[nodiscard]] std::uint32_t best(const std::size_t limit) const noexcept {
        for (std::size_t index = 0; index < count; ++index) {
            if (base + bytes[index] <= limit) {
                return heights[index];
            }
        }
        return 0;
    }
};
Fit g_fit;
bool g_bar_shared{};  // the bar chose the window shared with the game's textures

// What the overlay shows beside the bar: the lines made and asked for, and
// what the fewest and those asked for take of the pool in all.
void note_sizes(const Build& asked, const policy::Extent window, const std::uint32_t format,
    const std::uint32_t lines, const std::uint32_t why) noexcept {
    const auto kib = [](const std::size_t bytes) noexcept { return static_cast<std::uint32_t>(bytes >> 10U); };
    std::uint32_t least = asked.height;
    for (std::uint32_t lower = least; lower != 0; lower = policy::lower_height(lower)) {
        least = lower;
    }
    const std::size_t used = pool_used();
    const auto total = [&](const std::uint32_t height) noexcept {
        return build_bytes(at_height(asked, window, height), window.width, window.height, format);
    };
    link::set(protocol::diag_memory_lines, (std::min(lines, 0xFFFFU) | (std::min(asked.height, 0xFFFFU) << 16U)));
    link::set(protocol::diag_memory_least_kib, kib(used + total(least)));
    link::set(protocol::diag_memory_full_kib, kib(used + total(asked.height)));
    // The same window made again at the next start, shared by the bar.
    std::size_t restart = 0;
    if (!g_shared_window && virtual_window::bytes_now() != 0
        && g_window_textures == profile::Presentation::window_textures_auto) {
        g_shared_window = true;
        const std::size_t own = virtual_window::bytes_now();
        restart = used - std::min(used, own) + virtual_window::bytes_if_shared() + total(least);
        g_shared_window = false;
    }
    link::set(protocol::diag_memory_restart_kib, kib(restart));
    link::set(protocol::diag_memory_state,
        (why & protocol::memory_refusal_mask) | (g_bar_shared ? protocol::memory_window_shared : 0U));
}

// What a build with two slots in the bridge needs free in the pool, the
// bridge's own memory included (made again, it frees that first): build_bytes
// without its one-slot bridge, then the two-slot bridge whole.
[[nodiscard]] std::size_t two_slot_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format, std::size_t* const bridge = nullptr) noexcept {
    const std::size_t rest = build_bytes(wanted, window_width, window_height, window_format);
    const std::size_t counted = bridge_bytes(wanted, window_width, window_height, window_format);
    const std::size_t two = 2U * bridge_slot_bytes(wanted, window_width, window_height, window_format, 2U);
    if (bridge != nullptr) {
        *bridge = two;
    }
    // Counted with one slot, the generator had its history there.
    const std::size_t history = wanted.generate && history_outside(wanted, window_width, window_height, window_format)
            && !history_outside(wanted, window_width, window_height, window_format, true)
        ? graph::history_image_count * OwnImage::bytes(wanted.width, wanted.height)
        : 0U;
    return rest - std::min(rest, counted) + two + history + (4U << 20U);
}

// What opt_scale_once, opt_few_copies, opt_light and the default height (720
// lines before it) spare of a build with two slots. It is not spent on the
// second one: with two frames in flight the game gets further ahead of its own
// drawing (Sonic Colors: its scenery in shards) and what it shows is a refresh
// or two older, which only opt_two_frames asks for.
[[nodiscard]] std::size_t spared_bytes(const Build& wanted, const std::uint32_t window_width,
    const std::uint32_t window_height, const std::uint32_t window_format) noexcept {
    const std::size_t slot = bridge_slot_bytes(wanted, window_width, window_height, window_format, 2U);
    const std::size_t whole_slot = NvnBridge::slot_bytes(window_width, window_height, outputs_for(wanted), 0, 0);
    const auto generator = [](const Build& build) noexcept {
        std::size_t bytes = 0;
        generator_pieces(build, false, [&bytes](const std::size_t piece) noexcept { bytes += piece; });
        return bytes;
    };
    Build whole = wanted;
    whole.light = false;
    if ((docked_now() ? g_control.height_docked : g_control.height_handheld) == 0) {
        const policy::Extent before
            = policy::generator_extent(policy::Extent{window_width, window_height}, g_control.max_height);
        whole.width = before.width;
        whole.height = before.height;
    }
    const std::size_t light = generator(wanted);
    return 2U * (whole_slot - std::min(whole_slot, slot)) + std::max(generator(whole), light) - light;
}

// opt_two_frames, ahead of a build: what the second slot lacks, from the
// game's memory when the game keeps plenty besides. Without it the build
// makes one slot, as it does with the option off.
void make_room_for_two(const Build& wanted, const std::uint32_t window_width, const std::uint32_t window_height,
    const std::uint32_t window_format) noexcept {
    // Nor in a shared window: its frames never overlap.
    if (!wanted.generate || !wanted.two_frames || g_shared_window) {
        return;
    }
    std::size_t bridge = 0;
    const std::size_t need = two_slot_bytes(wanted, window_width, window_height, window_format, &bridge);
    static_cast<void>(game_heap::reserve_spare(
        need - std::min(need, g_bridge.storage_bytes()), bridge + (128U << 10U), g_bridge.storage()));
}

// Whether the game draws into less than its window: Mako runs then only.
[[nodiscard]] bool game_cropped() noexcept {
    return g_game_crop.width > 0 && g_game_crop.height > 0
        && (static_cast<std::uint32_t>(g_game_crop.width) < g_map.textures[0].width
            || static_cast<std::uint32_t>(g_game_crop.height) < g_map.textures[0].height);
}

// opt_one_frame, or opt_start_at_once in a window of the plugin's own with a
// game whose present thread stops until its last frame is drawn
// (acquire_wait). A second slot never lets that one go on, and the worker
// starts the first frame in flight only: with two, each generation waited for
// the game's next commands and took turns with them, the GPU idle until then
// (Sonic Colors docked at 60 Hz, in the model: 25.5 real frames, 28.1 with one
// slot). A game that does not stop there keeps its two.
[[nodiscard]] bool one_frame_wanted(const bool own_window) noexcept {
    return has(g_control.optimizations, protocol::opt_one_frame)
        || (own_window && has(g_control.optimizations, protocol::opt_start_at_once)
            && g_drawn_holds.load(std::memory_order_relaxed) >= drawn_holds_known);
}

// Generation as the player has it, in a game that started with it.
[[nodiscard]] bool generation_on() noexcept {
    return !g_started_ungenerated && g_control.enabled != 0;
}

// The antialiasing for a build in a game that started without generation: the
// last one that was on. Its window has two textures (extend_to_smooth), and
// that is enough with the frame between them in the capture. Turned off, the
// frames go the same way, only not smoothed: copied straight into such a
// window, the game's GPU waited for the display every frame (60 fps to 47 in
// the simulator, and to 30).
[[nodiscard]] protocol::Antialiasing to_carry() noexcept {
    if (g_control.antialiasing != protocol::Antialiasing::off) {
        g_carried = g_control.antialiasing;
    }
    return g_carried;
}

[[nodiscard]] Build without_antialiasing(Build wanted) noexcept {
    wanted.antialiasing = protocol::Antialiasing::off;
    wanted.mapped = wanted.mapped && wanted.scale;
    return wanted;
}
[[nodiscard]] Build without_upscaler(Build wanted) noexcept {
    wanted.scale = false;
    wanted.mapped = wanted.mapped && wanted.antialiasing != protocol::Antialiasing::off;
    return wanted;
}

// What the upscaler by itself makes of a crop: as many of the window's
// columns and rows as the screen has, if the crop is not more already. Those
// of the crop when it is not one: nothing to do.
[[nodiscard]] policy::Extent enlarged(const CropRect crop, const bool docked) noexcept {
    const auto along = [](const std::int32_t from, const std::int32_t size, const std::uint32_t window,
                           const std::uint32_t screen) noexcept {
        const auto drawn = static_cast<std::uint32_t>(std::max(size, 0));
        const bool fits = from >= 0 && size > 0 && std::int64_t{from} + size <= std::int64_t{window};
        return fits ? std::max(drawn, std::min(window, screen)) : drawn;
    };
    return policy::Extent{along(crop.x, crop.width, g_map.textures[0].width, docked ? 1920U : 1280U),
        along(crop.y, crop.height, g_map.textures[0].height, docked ? 1080U : 720U)};
}
[[nodiscard]] bool enlarges(const CropRect crop, const bool docked) noexcept {
    const policy::Extent to = enlarged(crop, docked);
    return crop.width > 0 && crop.height > 0
        && (to.width > static_cast<std::uint32_t>(crop.width) || to.height > static_cast<std::uint32_t>(crop.height));
}

// The textures the game gave for its window.
[[nodiscard]] std::uint32_t given_textures() noexcept {
    return static_cast<std::uint32_t>(std::count_if(g_game_records.begin(), g_game_records.end(),
        [](const instrument::TextureRecord& record) { return record.width != 0; }));
}

// The build a window of this size will want, as plan() makes it, for the
// memory to leave it when the window's textures are made (the antialiasing
// aside, but by itself: no window is made another way for it). The new window's
// crop is not known yet: Mako is counted when the game drew into less than
// the window it replaces (Sparking Zero draws all of both).
[[nodiscard]] Build expected_build(const std::uint32_t width, const std::uint32_t height) noexcept {
    Build wanted;
    const bool docked = docked_now();
    const protocol::UpscaleSettings& upscale = docked ? g_control.upscale_docked : g_control.upscale_handheld;
    wanted.generate = generation_on();
    wanted.upscale = generation_on() && game_cropped() && upscale.mode != protocol::UpscaleMode::off;
    if (g_started_ungenerated) {
        wanted.antialiasing = to_carry();
        wanted.scale = upscale.mode != protocol::UpscaleMode::off;
    }
    wanted.mako_direct = wanted.upscale && !wanted.generate && has(g_control.optimizations, protocol::opt_mako_direct);
    if (wanted.generate) {
        const std::uint32_t max_height = policy::generator_max_height(
            docked, g_control.height_docked, g_control.height_handheld, g_control.max_height);
        const policy::Extent extent = policy::generator_extent(policy::Extent{width, height}, max_height);
        wanted.width = extent.width;
        wanted.height = extent.height;
        wanted.generated = 1;
        wanted.flow = g_control.flow_denominator;
        wanted.performance = g_control.preset == protocol::QualityPreset::performance;
        wanted.base_level = has(g_control.optimizations, protocol::opt_sampler_base_level);
        wanted.light = light_wanted();
        wanted.agree = wanted.light && has(g_control.optimizations, protocol::opt_agree);
        wanted.compute_wait = has(g_control.optimizations, protocol::opt_compute_wait);
        wanted.one_frame = one_frame_wanted(!g_shared_window);
        wanted.two_frames = !wanted.one_frame && has(g_control.optimizations, protocol::opt_two_frames);
        wanted.few_copies = !g_shared_window && g_control.antialiasing == protocol::Antialiasing::off
            && few_copies_for(wanted.one_frame, given_textures(), upscale);
        wanted.scale_once = has(g_control.optimizations, protocol::opt_scale_once)
            && (wanted.upscale || g_shared_window || straight_from_drawn(wanted) || !game_cropped());
    }
    return wanted;
}

[[nodiscard]] bool ensure_gpu() noexcept {
    if (g_gpu.valid()) {
        return true;
    }
    if (g_gpu_failed) {
        return false;
    }
    if (!nv_session::captured() || !succeeded(g_gpu.create())) {
        g_gpu_failed = true;
        g_failure = "deko3d could not start on the game's GPU session";
        return false;
    }
    return true;
}

void build(const Build& wanted, const std::uint64_t map_generation, const instrument::SwapchainMap& map,
    const CropRect crop) noexcept {
    g_build_ok = false;
    if (!ensure_gpu()) {
        return;
    }
    g_gpu.idle();
    // The copies reach as far as the crop has within this window.
    const CropRect reach = wanted.copy_width != 0 && wanted.copy_height != 0
        ? crop_covering(wanted.copy_width, wanted.copy_height)
        : crop;
    // The real frame's output only with Mako: without it the real frame goes
    // back from the capture (3.5 MiB at 720p).
    const std::uint32_t outputs = outputs_for(wanted);
    // A second slot from what the pool has spare, what the options spared
    // aside (spared_bytes): then the game's present does not wait for the
    // last frame's generation (frames in flight). More of the game's memory
    // for it only with opt_two_frames (make_room_for_two, before this build).
    // The bridge's own pool counts as spare, since a bridge made again frees
    // it first.
    const policy::Extent scaled
        = scaled_extent(wanted, map.textures[0].width, map.textures[0].height, map.textures[0].format);
    const bool inside = in_place(wanted, map.textures[0].width, map.textures[0].height, map.textures[0].format);
    const bool shown_apart = virtual_window::owns(reinterpret_cast<const nvn::Window*>(map.window));
    const bool drawn
        = from_drawn(wanted, map.textures[0].width, map.textures[0].height, map.textures[0].format)
        && (inside || shown_apart);
    // Before the bridge: without them it is made in another way.
    if (!inside) {
        g_window_images.reset();
    } else if (!g_window_images || g_window_images_generation != map_generation) {
        g_window_images.reset();
        auto images = std::make_unique<WindowImages>();
        const std::span<const instrument::TextureRecord> textures{
            shown_apart ? g_game_records.data() : map.textures.data(),
            shown_apart ? std::min<std::size_t>(virtual_window::game_texture_count(), g_game_records.size())
                        : map.texture_count};
        if (!images->create(g_gpu.device(), textures)) {
            g_drawn_unmapped.store(true, std::memory_order_release);
            g_failure = "the GPU does not take the window's textures";
            return;
        }
        g_window_images = std::move(images);
        g_window_images_generation = map_generation;
    }
    // A shared window's pair goes out before the game's next frame starts:
    // no frame is ever captured with another in flight.
    std::uint32_t slots = 1;
    if (wanted.generate && !wanted.one_frame && !g_shared_window && game_heap::ready()) {
        const std::uint32_t width = map.textures[0].width;
        const std::uint32_t height = map.textures[0].height;
        const std::size_t need = two_slot_bytes(wanted, width, height, map.textures[0].format)
            + (wanted.two_frames ? 0U : spared_bytes(wanted, width, height, map.textures[0].format));
        const std::size_t spare = game_heap::usable_bytes() + g_bridge.storage_bytes();
        slots = spare >= need ? 2U : 1U;
        if (game_heap::limit() != 0) {
            // With the memory bar the pool is as large as one slot needs, no
            // more: two only when the generator still fits beside them. A
            // bridge there is keeps those it has.
            std::uint32_t why = 0;
            slots = g_bridge.valid() ? g_bridge.slots()
                : slots == 2U && room_for(wanted, policy::Extent{width, height}, map.textures[0].format, 0, 0, why, true)
                ? 2U
                : 1U;
        }
    }
    if (map_generation != g_bridge_generation || !g_bridge.valid() || g_bridge.output_count() != outputs
        || g_bridge.slots() != slots || g_bridge.scaled_width() != scaled.width
        || g_bridge.scaled_height() != scaled.height || g_bridge.from_drawn() != drawn
        || g_bridge.in_place() != inside) {
        std::array<const nvn::Texture*, NvnBridge::max_window_textures> textures{};
        std::uint32_t count = 0;
        for (; count < map.texture_count && count < textures.size(); ++count) {
            textures[count] = reinterpret_cast<const nvn::Texture*>(map.handles[count]);
        }
        // A virtual window's real frames are in the game's textures, after these.
        if (virtual_window::owns(reinterpret_cast<const nvn::Window*>(map.window))) {
            for (std::uint32_t index = 0; index < virtual_window::game_texture_count() && count < textures.size();
                 ++index) {
                textures[count++] = virtual_window::game_texture(index);
            }
        }
        const char* why = nullptr;
        link::set(protocol::diag_window_format, map.textures[0].format);
        // Nothing is in flight during a build (planned() showed every frame
        // first, and drained the game's queue of the runtime's copies): the
        // slots start again from the first.
        g_next_slot = 0;
        g_slot_fenced.fill(false);
        // The game's textures come after the window's: the one it draws
        // every frame into is the first of them. Its copies take all of the
        // window until a frame says otherwise (submit_frame).
        const CropRect all{0, 0, static_cast<std::int32_t>(map.textures[0].width),
            static_cast<std::int32_t>(map.textures[0].height)};
        bool made = g_bridge.create(g_procs, g_gpu.device(), map.textures[0].width, map.textures[0].height,
            textures.data(), count, drawn ? all : reach, why, map.textures[0].format, outputs, slots, scaled.width,
            scaled.height, drawn ? map.texture_count : NvnBridge::no_texture, inside);
        // The pool's spare memory was not one block: one slot, as before.
        if (!made && slots > 1U && !g_bridge.scaled_refused()) {
            made = g_bridge.create(g_procs, g_gpu.device(), map.textures[0].width, map.textures[0].height,
                textures.data(), count, drawn ? all : reach, why, map.textures[0].format, outputs, 1U, scaled.width,
                scaled.height, drawn ? map.texture_count : NvnBridge::no_texture, inside);
        }
        // Its layout is not the one deko3d would write: the draw, as before.
        if (!made && g_bridge.scaled_refused()) {
            g_scaled_refused = true;
            made = g_bridge.create(g_procs, g_gpu.device(), map.textures[0].width, map.textures[0].height,
                textures.data(), count, reach, why, map.textures[0].format, outputs, 1U);
        }
        if (!made) {
            g_failure = why;
            return;
        }
        g_bridge_generation = map_generation;
        g_upscaled.reset();
    }
    g_layout_word = std::min(virtual_window::game_texture_count(), 255U)
        | (std::min(map.texture_count, 255U) << 8U) | (g_bridge.slots() << 16U)
        | (g_shared_window ? protocol::layout_shared : 0U)
        | (g_bridge.from_drawn() ? protocol::layout_from_drawn : 0U)
        | (g_bridge.in_place() ? protocol::layout_in_place : 0U);
    link::set(protocol::diag_t_layout, g_layout_word);
    // Upscaled in the capture, the real frame goes back whole.
    if (!g_bridge.from_drawn()
        && !g_bridge.set_crop(reach, wanted.scale ? g_bridge.width() : 0U, wanted.scale ? g_bridge.height() : 0U)) {
        g_failure = "the bridge's copies could not be recorded";
        return;
    }
    // The checks' images were the last checks': made again when one runs.
    g_check_block.reset();
    g_check_input.reset();
    g_check_bytes = 0;
    g_lsfg_twin.reset();
    if (wanted.generate && wanted.generated > 1U) {
        g_failure = "x2 only: more generated frames than the bridge has outputs";
        return;
    }
    // Mako's image only while Mako runs and writes somewhere else than the
    // generator's input or, alone, the real frame's output (3.5 MiB at 720p,
    // 8 MiB at 1080p, otherwise idle).
    if (!wanted.upscale || mako_into_input(wanted, g_bridge.width(), g_bridge.height())
        || mako_alone_direct(wanted, map.textures[0].format)) {
        g_upscaled.reset();
    } else if (!g_upscaled) {
        const std::size_t pixels = std::size_t{g_bridge.width()} * g_bridge.height();
        if (game_heap::ready() && game_heap::free_bytes() < pixels * 4U * 9U / 8U + (2U << 20U)) {
            note_short(pixels * 4U * 9U / 8U + (2U << 20U));
            g_failure = "not enough memory for Mako's image: raise reserve_mb in the profile";
            return;
        }
        g_upscaled = std::make_unique<OwnImage>();
        if (!g_upscaled->create(g_gpu.device(), g_bridge.width(), g_bridge.height())) {
            g_upscaled.reset();
            g_failure = "no memory for the upscaled image";
            return;
        }
    }
    // The bridge there is says it, not what was asked: its layout may have
    // been refused.
    if (wanted.generate && !generator_serves(wanted, g_bridge.has_inputs())) {
        g_gen.reset();
        auto gen = std::make_unique<FrameGen>();
        GenConfig config;
        config.width = wanted.width;
        config.height = wanted.height;
        config.flow_denominator = wanted.flow;
        config.performance = wanted.performance;
        config.generated_frames = wanted.generated;
        config.sampler_base_level = wanted.base_level;
        config.light = wanted.light;
        config.agree = wanted.agree;
        config.compute_wait = wanted.compute_wait;
        config.outside_history = g_bridge.has_inputs();
        if (!succeeded(gen->create(g_gpu.device(), config))) {
            static std::array<char, 96> message{};
            std::strncpy(message.data(), gen->failure().c_str(), message.size() - 1);
            g_failure = message.data();
            return;
        }
        g_gen = std::move(gen);
    }
    if (!wanted.generate) {
        g_gen.reset();
    }
    // From the drawn texture NVN's copy writes the generator's own history
    // (but with two slots: generate_frame copies it there):
    // the images of the bridge there is now, made again or not.
    g_draw_into_history = 0;
    if (g_gen && g_bridge.has_inputs()) {
        if (!g_gen->set_history(&g_bridge.input(0), &g_bridge.input(1))) {
            g_gen.reset();
            g_failure = "the generator does not take the bridge's images";
            return;
        }
        g_draw_into_history = 1;
    }
    // renut_lsfg_direct_out: where LSFG's generate pass may store, each
    // slot's generated-frame output (generate_frame decides each frame):
    // an RGBA8 window's at the generator's size only, and none otherwise, so
    // no descriptor of the chain points into a bridge made before this one.
    if (g_gen) {
        std::array<std::array<const DkImage*, 3>, FrameGen::slots> outputs{};
        if (g_bridge.outputs_rgba8() && g_gen->config().width == g_bridge.width()
            && g_gen->config().height == g_bridge.height()) {
            for (std::uint32_t slot = 0; slot < FrameGen::slots; ++slot) {
                // A one-slot bridge's for both: only slot 0 is used then.
                outputs[slot][0] = &g_bridge.output(std::min(slot, g_bridge.slots() - 1U), 0);
            }
        } else if (g_bridge.scaled_ready() && g_gen->config().width == g_bridge.scaled_width()
            && g_gen->config().height == g_bridge.scaled_height()) {
            // opt_scale_once: the pass stores into the image NVN scales.
            for (std::uint32_t slot = 0; slot < FrameGen::slots; ++slot) {
                outputs[slot][0] = &g_bridge.scaled(std::min(slot, g_bridge.slots() - 1U));
            }
        }
        static_cast<void>(g_gen->set_outputs(outputs));
    }
    // Last, so what it lacks is never taken from the generator: without it
    // the frames go on as with the option off.
    const std::size_t aa_own
        = antialias_own_bytes(wanted, map.textures[0].width, map.textures[0].height, map.textures[0].format);
    if (wanted.antialiasing == protocol::Antialiasing::off) {
        g_antialias.reset();
    } else if (!antialias_serves(wanted, aa_own)) {
        g_antialias.reset();
        auto made = std::make_unique<Antialias>();
        if (made->create(g_gpu.device(), wanted.antialiasing, aa_own)) {
            g_antialias = std::move(made);
        } else {
            g_alone_short.store(true, std::memory_order_release);
        }
    }
    if (!wanted.scale) {
        g_within.reset();
    } else if (!within_serves(map.textures[0].width)) {
        g_within.reset();
        auto made = std::make_unique<Within>();
        if (!made->create(g_gpu.device(), map.textures[0].width)) {
            g_failure = "no memory for the upscaler";
            return;
        }
        g_within = std::move(made);
    }
    g_built = wanted;
    // The sync for acquiring window textures, made here, on the worker, not
    // in a function-local static (the first frame stuck at its first use).
    if (!g_acquire_ready) {
        stage(4);
        g_acquire_ready = reinterpret_cast<SyncInitialize>(g_procs.sync_initialize)(
                              g_acquire_sync.bytes.data(), g_procs.device) != 0;
        stage(5);
    }
    if (!g_texture_free_ready) {
        bool made = true;
        for (NvnObject& sync : g_texture_free) {
            made = made
                && reinterpret_cast<SyncInitialize>(g_procs.sync_initialize)(sync.bytes.data(), g_procs.device) != 0;
        }
        g_texture_free_ready = made;
    }
    if (!g_drawn_ready) {
        bool made = true;
        for (NvnObject& sync : g_drawn) {
            made = made
                && reinterpret_cast<SyncInitialize>(g_procs.sync_initialize)(sync.bytes.data(), g_procs.device) != 0;
        }
        g_drawn_ready = made;
    }
    // deko3d aborts when an allocation fails, and each frame's commands may
    // need a little more (1 KiB control chunks, kept from frame to frame):
    // without a margin left, no generation.
    const std::size_t left = game_heap::free_bytes();
    g_free_after_build = left;
    if (game_heap::ready() && left < frame_margin) {
        note_short(frame_margin);
        g_gen.reset();
        g_failure = "not enough memory left after the build: raise reserve_mb in the profile";
        return;
    }
    g_build_ok = true;
    g_failure = "";
    link::count(protocol::diag_builds_ok);
}

// What a present shows, for its interval. A frame's presents go out back to
// back, so a generated frame stays on screen exactly its own interval and
// the real frame after it until the next generated one. alone: a real frame
// without its generated one (warming, late); game: the game's frame as it
// made it (a video, the pool short, the window given back).
enum class Shown : std::uint8_t { alone, generated, real_after, game };

// The window's interval, set before each present: NVN takes it at the
// present, and NX-FPS, behind these presents, puts its lock's interval back
// after each one (with a lock of 60 on 120 Hz the real frame went out with
// 2 after a generated one with 1: generated 8 ms, real 17 or more). Returns
// the interval the present goes out with, 0 when it is not the runtime's.
int pace_present(nvn::Window* const window, const Shown shown) noexcept {
    if (!g_active || window != g_active_window) {
        return 0;
    }
    int interval = g_pace_alone;
    switch (shown) {
    case Shown::generated:
        interval = g_pace_generated;
        break;
    case Shown::real_after:
        interval = g_pace_real;
        // The steady pace: until the next pair is due, from where the model
        // has this real frame start.
        if (g_pair_due_ns != 0) {
            interval = static_cast<int>(policy::SteadyPace::real_interval(g_steady.start(now_ns(), g_refresh_ns),
                g_pair_due_ns, g_refresh_ns, static_cast<std::uint32_t>(std::max(g_pace_real, 1))));
        }
        break;
    case Shown::game:
        // The game's own interval, as without the runtime (a 60 fps video
        // stays 60); under a lock NX-FPS keeps its own on the window.
        if (limiter::fps_lock(g_docked) != 0) {
            return 0;
        }
        interval = std::max(g_game_interval, 1);
        break;
    case Shown::alone:
        break;
    }
    if (g_chain.get_interval != nullptr && g_chain.get_interval(window) == interval) {
        return interval;
    }
    set_pace(window, interval);
    g_applied_interval = interval;
    return interval;
}

// This second's, for the overlay's dump (protocol::diag_history).
protocol::Second g_second{};
std::uint64_t g_second_start{};

void note_second(const std::uint64_t now, const std::uint64_t period) noexcept {
    if (g_second_start == 0) {
        g_second_start = now;
    }
    ++g_second.reals;
    g_second.longest_ms = std::max(g_second.longest_ms, static_cast<std::uint32_t>(period / 1'000'000U));
    if (now - g_second_start < 1'000'000'000ULL) {
        return;
    }
    static std::uint32_t written = 0;
    link::set(static_cast<protocol::DiagCounter>(protocol::diag_history + written % protocol::history_length),
        protocol::pack_second(g_second));
    link::set(protocol::diag_history_seconds, ++written);
    g_second = {};
    g_second_start = now;
}

// The steady pace's model follows every present the runtime makes on the
// game's present thread, or for it (settle); one with an interval not the
// runtime's (the game's own frames, a window not active) drops its grid.
void steady_presented(const std::uint64_t at, const int interval, const Shown shown) noexcept {
    if (armGetTls() != g_present_thread && !g_settling) {
        return;
    }
    using Kind = policy::SteadyPace::Kind;
    if (interval <= 0 || shown == Shown::game) {
        g_steady.lost();
        g_release.reset();
        g_last_kind = Kind::alone;
        return;
    }
    const Kind kind = shown == Shown::generated ? Kind::generated
        : shown == Shown::real_after          ? Kind::real_after
                                              : Kind::alone;
    if (kind != Kind::real_after && g_steady.anchored()
        && at + policy::SteadyPace::latch_ns > g_steady.boundary()) {
        ++g_second.late;
    }
    if (kind == Kind::generated) {
        ++g_second.generated;
    }
    const std::uint64_t begin
        = g_steady.presented(at, static_cast<std::uint32_t>(interval), g_refresh_ns, g_present_content_ns, kind);
    // Low latency follows each pair's first present; the real frame's start
    // gives how long after the game's present it is on screen.
    if (kind == Kind::alone || (kind == Kind::generated && g_last_kind != Kind::generated)) {
        g_release.presented(at, begin, g_refresh_ns);
        g_pair_since_capture = true;
        add(g_timing.release_lead, g_release.lead());
        bump(g_timing.release_pairs);
    }
    if (kind != Kind::generated) {
        g_last_real_ns = g_present_content_ns;
        if (g_present_content_ns != 0 && begin > g_present_content_ns) {
            add(g_timing.screen, begin - g_present_content_ns);
            keep_max(g_timing.screen_max, begin - g_present_content_ns);
            bump(g_timing.screens);
        }
    }
    g_last_kind = kind;
}

// copy (a recorded copy into the texture, or none) and the present in one
// flush of the queue: the queue runs its commands in order, so the present
// follows the copy as it did one flush later.
void present_after(nvn::Queue* const queue, nvn::Window* const window, const int texture,
    const std::uint64_t* const copy, const Shown shown = Shown::alone) noexcept {
    const int interval = pace_present(window, shown);
    lock_queue();
    if (copy != nullptr) {
        g_chain.submit(queue, 1, copy);
    }
    const std::uint64_t begin = now_ns();
    g_chain.present(queue, window, texture);
    flush(queue);
    const std::uint64_t end = now_ns();
    g_frames_unshown = 0;
    unlock_queue();
    steady_presented(begin, interval, shown);
    add(g_timing.presents, end - begin);
    static std::uint64_t window_start = 0;
    static std::uint32_t worst = 0;
    worst = std::max(worst, static_cast<std::uint32_t>((end - begin) / 1000U));
    if (end - window_start > 1'000'000'000ULL) {
        link::set(protocol::diag_present_call_max_us, worst);
        worst = 0;
        window_start = end;
    }
}

void present_texture(nvn::Queue* const queue, nvn::Window* const window, const int texture,
    const Shown shown = Shown::alone) noexcept {
    present_after(queue, window, texture, nullptr, shown);
}

void present_copy(nvn::Queue* const queue, nvn::Window* const window, const std::uint64_t copy,
    const int texture, const Shown shown = Shown::alone) noexcept {
    present_after(queue, window, texture, &copy, shown);
}

void submit_nvn(nvn::Queue* const queue, const std::span<const std::uint64_t> handles, nvn::Sync* const fence,
    nvn::Sync* const also = nullptr) noexcept {
    lock_queue();
    if (!handles.empty()) {
        g_chain.submit(queue, static_cast<int>(handles.size()), handles.data());
    }
    if (fence != nullptr) {
        g_chain.fence_sync(queue, fence, 0, 0);
    }
    if (also != nullptr) {
        g_chain.fence_sync(queue, also, 0, 0);
    }
    flush(queue);
    unlock_queue();
}

// A bridge that takes the frames from several textures (NvnBridge::several)
// reads a frame's once more after its capture, for the real frame. What the
// game draws there next is behind that copy on the same queue; from another
// queue it is not, and the game waits for this copy too then (acquire_wait).
void free_behind_copy(nvn::Queue* const queue, const int game) noexcept {
    if (!g_bridge.several() || !g_queue_apart.load(std::memory_order_relaxed) || !g_texture_free_ready || game < 0
        || static_cast<std::uint32_t>(game) >= g_texture_free.size()) {
        return;
    }
    submit_nvn(queue, {}, g_texture_free[static_cast<std::uint32_t>(game)].as<nvn::Sync>());
    g_texture_fenced[static_cast<std::uint32_t>(game)].store(true, std::memory_order_release);
}

// renut_lsfg_check: an image's texels into the check block.
void read_back(DkCmdBuf commands, const DkImage& image, const std::uint32_t width, const std::uint32_t height,
    const std::uint32_t offset) noexcept {
    DkImageView view;
    dkImageViewDefaults(&view, &image);
    const DkImageRect rect{0, 0, 0, width, height, 1};
    const DkCopyBuf destination{g_check_block->gpu() + offset, width * 4U, width * height * 4U};
    dkCmdBufCopyImageToBuffer(commands, &view, &rect, &destination, 0);
}

[[nodiscard]] bool prepare_check(const GenConfig& config) noexcept {
    // Generated as the options have it and as the graph's order gives it, then
    // the generator's input through the blit and through a draw.
    const std::uint32_t texels = config.width * config.height * 4U;
    const std::uint32_t bytes = 4U * texels;
    // deko3d aborts on a failed allocation: no check without the memory.
    if ((!g_check_block || !g_check_input) && game_heap::ready()
        && game_heap::free_bytes() < std::size_t{bytes} + texels * 2U + frame_margin) {
        return false;
    }
    if (!g_check_block || g_check_bytes != bytes) {
        g_check_block = std::make_unique<Block>();
        if (!g_check_block->create(g_gpu.device(), bytes, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached)) {
            g_check_block.reset();
            return false;
        }
        g_check_bytes = bytes;
    }
    if (!g_check_input || g_check_input->width() != config.width || g_check_input->height() != config.height) {
        g_check_input = std::make_unique<OwnImage>();
        if (!g_check_input->create(g_gpu.device(), config.width, config.height)) {
            g_check_input.reset();
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool prepare_lsfg_check() noexcept {
    if (g_lsfg_twin) {
        return true;
    }
    const std::uint32_t bytes = g_bridge.output_bytes();
    // deko3d aborts on a failed allocation: no check without the memory.
    if (bytes == 0 || (game_heap::ready() && game_heap::free_bytes() < std::size_t{bytes} + frame_margin)) {
        return false;
    }
    auto twin = std::make_unique<LsfgTwin>();
    if (!twin->memory.create(g_gpu.device(), bytes,
            DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
        || !g_bridge.init_like_output(twin->layout, twin->image, twin->memory.handle())) {
        return false;
    }
    g_lsfg_twin = std::move(twin);
    return true;
}

[[nodiscard]] bool same_bytes(const std::uint8_t* const a, const std::uint8_t* const b, const std::size_t size) noexcept {
    return std::memcmp(a, b, size) == 0;
}

bool gpu_wait(nvn::Sync* const sync) noexcept {
    // NVN_SYNC_WAIT_RESULT: 0 already signaled, 1 satisfied, 2 timeout, 3 failed.
    const int result = g_chain.sync_wait(sync, gpu_timeout_ns);
    if (result == 0 || result == 1) {
        return true;
    }
    abandon(Stall::sync);
    return false;
}

// A window texture of the runtime's own, ready for a copy: the queue waits
// for the display to let it go. -1 when none.
void max_per_second(protocol::DiagCounter counter, std::uint32_t& worst, std::uint64_t& start,
    std::uint32_t value) noexcept;

int acquire_target(nvn::Queue* const queue, nvn::Window* const window) noexcept {
    int target = -1;
    const std::uint64_t asked = now_ns();
    const bool got = g_acquire_ready && g_chain.acquire(window, g_acquire_sync.as<nvn::Sync>(), &target) == 0
        && target >= 0;
    {
        static std::uint32_t worst = 0;
        static std::uint64_t start = 0;
        const std::uint64_t waited = now_ns() - asked;
        add(g_timing.acquires, waited);
        g_display_held_ns += waited;
        max_per_second(protocol::diag_present_wait_max_us, worst, start, static_cast<std::uint32_t>(waited / 1000U));
    }
    if (!got) {
        return -1;
    }
    g_release_unseen = true;
    if (g_chain.queue_wait_sync != nullptr) {
        using QueueWaitSync = int (*)(nvn::Queue*, const nvn::Sync*);
        reinterpret_cast<QueueWaitSync>(g_chain.queue_wait_sync)(queue, g_acquire_sync.as<nvn::Sync>());
    } else if (!gpu_wait(g_acquire_sync.as<nvn::Sync>())) {
        return -1;
    }
    return target;
}

// With the upscaler by itself, what the window shows of the texture about to
// be presented: all it made of the crop, or the crop of a frame it left alone.
void show_part(const Frame& frame, const bool larger) noexcept {
    if (!g_crop_owned || !g_built.scale || frame.window != g_active_window) {
        return;
    }
    const CropRect part = larger ? CropRect{0, 0, static_cast<std::int32_t>(frame.shown_width),
                                       static_cast<std::int32_t>(frame.shown_height)}
                                 : frame.crop;
    if (part != g_shown_part) {
        set_crop(frame.window, part);
        g_shown_part = part;
    }
}

// The game's own picture, unchanged: with a virtual window, its texture
// copied into a window texture (the one its acquire got, or one acquired
// here when the runtime owns the window).
void present_game(const Frame& frame) noexcept {
    show_part(frame, false);
    // A copy out of the game's texture that its fence does not cover.
    if (frame.game >= 0 && static_cast<std::uint32_t>(frame.game) < g_texture_fenced.size()) {
        g_texture_fenced[static_cast<std::uint32_t>(frame.game)].store(false, std::memory_order_release);
    }
    int target = frame.texture;
    if (frame.game >= 0 && target < 0) {
        target = acquire_target(frame.queue, frame.window);
        if (target < 0) {
            return;
        }
    }
    if (frame.game >= 0) {
        present_copy(frame.queue, frame.window, virtual_window::copy(frame.game, target), target, Shown::game);
        return;
    }
    present_texture(frame.queue, frame.window, target, Shown::game);
}

// A real frame on its own, from its slot's capture rather than the game's
// texture, which the game may be drawing into again by now: the crop and
// its margin, as the real frame after the generated ones. Without a virtual
// window, the game's window texture as it is.
// With the antialiasing, or the upscaler by itself, from the capture then too:
// they worked there, unless it was in the game's. larger: upscaled.
void present_captured(const Frame& frame, const std::uint32_t slot, const Shown shown = Shown::alone,
    const bool larger = false) noexcept {
    g_present_content_ns = frame.submitted_ns;
    show_part(frame, larger);
    if (frame.game >= 0 || ((frame.antialias || frame.scale) && !g_bridge.from_drawn())) {
        const int target = frame.texture >= 0 ? frame.texture : acquire_target(frame.queue, frame.window);
        if (target < 0) {
            return;
        }
        present_copy(frame.queue, frame.window, g_bridge.restore_from(slot, static_cast<std::uint32_t>(target)), target,
            shown);
        free_behind_copy(frame.queue, frame.game);
        return;
    }
    present_texture(frame.queue, frame.window, frame.texture, shown);
}

// The frames in flight, oldest first: the head (captured, or its generation
// on the GPU) and, with two bridge slots, the next one captured behind it.
// Only the head moves on, and its presents go out before the next frame's
// generation is submitted: the window shows the frames in order, and each
// generation writes its own slot's outputs, so it never overwrites what the
// presents before it still read.
enum class Phase : std::uint8_t { captured, generating };
struct Pending {
    Phase phase{};
    Frame frame;
    bool shown{};
    bool checking{};
    bool checked_input{};
    std::uint32_t capture{};      // the bridge slot: its capture and outputs
    std::uint64_t captured_ns{};  // the capture's submit
    std::uint64_t generating_ns{};
    float timestamp{0.5F};        // the generated frame's (steady_timestamp)
    MakoStore mako_check{};       // Mako's own store against the copy (generate_frame), by way
    bool lsfg_check{};            // LSFG's own store against the draw (generate_frame)
    // The chain's last timestamp: its own, or the list's end when nothing
    // follows the chain (LSFG's own store, no draw, no copy of Mako's image).
    std::uint32_t chain_end{timestamp_chain_end};
    // Where the work after the antialiasing starts: its end, or the list's
    // start without it.
    std::uint32_t work_start{timestamp_list_start};
    bool larger{};  // upscaled by itself: the window shows what it was made
};
Pending g_pending{};
bool g_pending_valid{};
Pending g_queued{};
bool g_queued_valid{};
// Each time a frame in flight moves on (diag_t_polls).
std::uint32_t g_progress{};
// While frames run, the window's textures are the runtime's: the game's
// acquire gets one of its own (virtual) textures and never waits for the
// window or for the last frame's presents.
bool g_owns_window{};
nvn::Queue* g_game_queue{};

// The antialiasing or the upscaler by themselves, in the textures of the game's own window: its
// frame goes out behind its present, and its next acquire may come sooner.
// Presenting after that one broke the window's order (before_draw), and
// waiting for it left the GPU with nothing to do while the game prepares its
// next frame. So the game is told which texture comes next, the window gives
// them in turn, and has it really once the last frame is out: with its next
// commands at the latest (settle), none of which the GPU sees before.
struct Ahead {
    std::array<std::uint64_t, NvnBridge::max_window_textures> presented{};  // each one's last present, 0 none
    std::uint64_t presents{};
    bool off{};                  // the window gave another one, or the game is not of one thread
    int promised{-1};
    int asked{-1};  // what the game presents, when the window gave given instead
    int given{-1};
    nvn::Sync* sync{};  // what the game waits with for the one promised, until its present
    bool taken{};       // had from the window by now: with g_acquire_sync
    bool unseen{};      // the game's queue waits for the display to let go of it, no other does
};
Ahead g_ahead;
void keep_promise() noexcept;

[[nodiscard]] std::uint32_t in_flight() noexcept {
    return (g_pending_valid ? 1U : 0U) + (g_queued_valid ? 1U : 0U);
}

void let_go_of_syncs() noexcept;

// Where this frame's strip is taken from: another place each time, as one
// without detail says nothing. False in a picture too small for one.
[[nodiscard]] bool place_strip(Frame& frame) noexcept {
    const CropRect seen = g_bridge.shown_rect();
    constexpr std::uint32_t columns = 11;
    constexpr std::uint32_t rows = 5;
    const auto width = static_cast<std::uint32_t>(seen.width);
    const auto height = static_cast<std::uint32_t>(seen.height);
    if (width < 2U * NvnBridge::strip_width || height < NvnBridge::strip_height) {
        return false;
    }
    const std::uint32_t turn = g_strips++;
    // Not at the left edge, where two ways of laying it out may agree.
    frame.strip_x = static_cast<std::uint32_t>(seen.x) + NvnBridge::strip_width
        + (width - 2U * NvnBridge::strip_width) * (turn * 5U % columns) / (columns - 1U);
    frame.strip_y = static_cast<std::uint32_t>(seen.y)
        + (height - NvnBridge::strip_height) * (turn * 3U % rows) / (rows - 1U);
    return true;
}

// Its texture among WindowImages: the game's own, or the window's.
[[nodiscard]] std::uint32_t drawn_in(const Frame& frame) noexcept {
    return static_cast<std::uint32_t>(frame.game >= 0 ? frame.game : frame.texture);
}

// The capture goes into the slot make_room() left free.
void run_frame(Frame frame) noexcept {
    if (frame.in_place && (frame.antialias || frame.scale)
        && !(g_window_images && g_window_images->ready(drawn_in(frame)))) {
        frame.antialias = false;
        frame.scale = false;
        frame.strip = g_window_images && !g_window_images->refused() && !g_window_images->checked(drawn_in(frame))
            && place_strip(frame);
    }
    const std::uint32_t slots = std::max(g_bridge.slots(), 1U);
    const std::uint32_t slot = g_next_slot % slots;
    g_next_slot = (slot + 1U) % slots;
    if (g_start_slot == slot) {
        let_go_of_syncs();
    }
    stage(10);
    // The game's texture is free again once this copy is done: the game's
    // next acquire of it waits for that (acquire_wait), not for the whole
    // frame queued so far.
    const bool tracked = g_texture_free_ready && frame.game >= 0
        && static_cast<std::uint32_t>(frame.game) < g_texture_free.size();
    // From the drawn texture the copy goes into the generator's next input:
    // there is one frame in flight at most (a shared window), so the phase is
    // still that one when the chain runs. A frame captured and not generated
    // leaves it for the next.
    const std::uint32_t input = g_gen != nullptr ? g_gen->input_index() : 0U;
    // Smoothed where it is, nothing is copied before that: the generator has
    // it from there (generate_frame).
    std::array<std::uint64_t, 2> copies{};
    std::size_t count = 0;
    if (frame.strip) {
        copies[count] = g_bridge.strip_from(frame.source, frame.strip_x, frame.strip_y);
        count += copies[count] != 0 ? 1U : 0U;
    }
    if (!frame.in_place || (frame.generate && !frame.antialias)) {
        copies[count++] = g_bridge.capture_from(frame.source, slot, input);
    }
    submit_nvn(frame.queue, std::span<const std::uint64_t>{copies.data(), count}, g_bridge.sync(slot),
        tracked ? g_texture_free[static_cast<std::uint32_t>(frame.game)].as<nvn::Sync>() : nullptr);
    g_slot_fenced[slot] = true;
    g_capture_slot = slot;
    g_captured_now = true;
    g_pair_before_capture = g_pair_since_capture;
    g_pair_since_capture = false;
    if (tracked) {
        g_texture_fenced[static_cast<std::uint32_t>(frame.game)].store(true, std::memory_order_release);
    }
    stage(11);
    // Not waited for: the copy is queued behind the game's whole frame, and
    // waiting held the game's thread up to 30 ms (all of the real frames
    // over 40 ms). The generation goes to the GPU once the copy is done,
    // seen from the game's next NVN calls (poll) or at its next present.
    const Pending captured{Phase::captured, frame, false, false, false, slot, now_ns(), 0};
    if (!g_pending_valid && g_queued_valid) {
        g_pending = g_queued;
        g_queued_valid = false;
        g_pending_valid = true;
    }
    if (!g_pending_valid) {
        g_pending = captured;
        g_pending_valid = true;
    } else {
        g_queued = captured;
        g_queued_valid = true;
    }
}

// Whether a frame runs the steady pace: generated and shown, the game under
// 30 real, with the pace not set as ready.
[[nodiscard]] bool steady_pace(const Frame& frame) noexcept {
    return g_control.pace_as_ready == 0 && frame.generate && frame.show_generated && g_steady_low;
}

// The generated frame's timestamp under the steady pace: where its middle on
// screen falls between the real frames' middles, from the refreshes the
// model plans each to stay, its pair expected out g_present_lead_ns from
// now. The chain's own (0.5) with the pace as ready, without room to hold
// the real frame, without a grid yet, or after a real frame that stayed
// twice the period (a stall).
[[nodiscard]] float steady_timestamp(const Frame& frame, const FrameGen& gen) noexcept {
    const float own = gen.default_timestamp(0);
    if (!steady_pace(frame) || !g_steady.anchored() || frame.submitted_ns == 0) {
        return own;
    }
    const std::uint64_t refresh = g_refresh_ns;
    const auto period = static_cast<std::uint64_t>(g_own_pacing.average_ns());
    const auto generated = static_cast<std::uint32_t>(std::max(g_pace_generated, 1));
    const auto least = static_cast<std::uint32_t>(std::max(g_pace_real, 1));
    if (!policy::SteadyPace::has_room(period, generated, least, refresh)) {
        return own;
    }
    const std::uint64_t start = g_steady.start(now_ns() + g_present_lead_ns, refresh);
    const std::uint64_t real_start = g_steady.real_start();
    if (real_start == 0 || start <= real_start || start - real_start > 2U * period) {
        return own;
    }
    const std::uint64_t due
        = frame.submitted_ns + period + g_steady.delay_quantile() + policy::SteadyPace::latch_ns;
    const std::uint32_t real = policy::SteadyPace::real_interval(start + generated * refresh, due, refresh, least);
    return policy::SteadyPace::timestamp(start - real_start, generated, real, refresh);
}

// The way the real frame's output takes Mako's store with these
// optimisations and this window (copy: Mako's image copied into it).
[[nodiscard]] MakoStore mako_store(const std::uint32_t opts) noexcept {
    if (g_bridge.output_count() <= real_output) {
        return MakoStore::copy;
    }
    if (g_bridge.outputs_rgba8()) {
        return has(opts, protocol::opt_mako_direct) ? MakoStore::rgba : MakoStore::copy;
    }
    if (g_bridge.outputs_bgr()) {
        return has(opts, protocol::opt_mako_direct_bgr) ? MakoStore::bgr : MakoStore::copy;
    }
    return MakoStore::copy;
}

// False: nothing submitted, the frame is to be shown as the game made it. No
// NVN call in here: the worker may run it too (start_generation).
[[nodiscard]] bool generate_frame(
    const Frame& frame, const std::uint32_t capture, const std::uint64_t captured_ns) noexcept {
    const std::uint32_t opts = frame.optimizations;
    FrameGen* const gen = frame.generate ? g_gen.get() : nullptr;
    if (gen == nullptr && !frame.upscale && !frame.antialias && !frame.strip && !frame.scale) {
        // The antialiasing turned off in its own window (to_carry), or a
        // frame with nothing to make larger.
        g_smoothed.store(false, std::memory_order_relaxed);
        g_enlarged.store(false, std::memory_order_relaxed);
        return false;
    }
    const bool into_input = frame.upscale && gen != nullptr && g_draw_into_history == 0
        && gen->config().width == g_bridge.width() && gen->config().height == g_bridge.height();
    // The real frame's output stored by Mako itself (mako_store): the copy of
    // its image into it after the chain goes. Alone on an RGBA8 window it
    // stores only there (mako_alone_direct).
    const MakoStore store = frame.upscale ? mako_store(opts) : MakoStore::copy;
    // (The copy as if it differed: neither checked nor used.)
    const DirectCheck direct
        = store != MakoStore::copy ? mako_direct(store).load(std::memory_order_relaxed) : DirectCheck::differs;
    // Until one frame showed it, the first frame whose generated frame is not
    // drawn (the history not ready yet, or Mako alone) checks it: Mako stores
    // into the real frame's output, the copy of its image goes as before into
    // the generated output, free in this list, that copy is shown, and the
    // CPU compares the two once the GPU is done (finish_frame_body).
    const bool mako_check = direct == DirectCheck::unknown && !frame.check
        && (gen == nullptr || !(gen->ready_after_advance() && frame.show_generated)) && (into_input || g_upscaled);
    const DkImage* const mako_output
        = direct == DirectCheck::same || mako_check ? &g_bridge.output_store(capture, real_output) : nullptr;
    const bool mako_alone = mako_output != nullptr && gen == nullptr && store == MakoStore::rgba && !mako_check;
    g_mako_output.store(mako_output != nullptr && !mako_check, std::memory_order_relaxed);
    if (frame.upscale && !into_input && !mako_alone && !g_upscaled) {
        // Mako's image went with a rebuild: the frame as it is.
        return false;
    }
    stage(12);

    const CropRect crop = frame.crop;
    const std::uint32_t width = g_bridge.width();
    const std::uint32_t height = g_bridge.height();
    // The capture: the game's crop, in an image of the window's size, or
    // that crop in the generator's input already (NvnBridge::from_drawn,
    // never with Mako).
    const bool drawn = g_bridge.from_drawn();
    const Rect real_crop{0, 0, static_cast<std::uint32_t>(crop.width), static_cast<std::uint32_t>(crop.height)};

    DkCmdBuf commands = g_gpu.begin();
    // The list's first command: nothing is in flight before it to wait for.
    g_gpu.timestamp(commands, timestamp_list_start);
    // From the drawn texture with two slots: that crop at the generator's size,
    // in the slot's scaled image until the generated frame is drawn there.
    const bool small = g_bridge.several() && !g_bridge.has_inputs();
    const DkImage* real = small ? &g_bridge.scaled(capture) : &g_bridge.capture(capture);
    Rect real_rect = small ? Rect{0, 0, g_bridge.scaled_width(), g_bridge.scaled_height()} : real_crop;
    const std::uint32_t real_width = small ? g_bridge.scaled_width() : width;
    const std::uint32_t real_height = small ? g_bridge.scaled_height() : height;
    const DkImage* mako = nullptr;
    // What the chain's begin() follows in this list.
    Before before = Before::nothing;
    // The antialiasing first, over the capture: the real frame shown, the
    // upscaler and the generator all take it from there. It writes down its
    // marks where this frame has nothing yet: the slot's output (or scaled
    // image) and the generator's input, both written further on.
    bool smoothed = false;
    Antialias* const filter = frame.antialias ? g_antialias.get() : nullptr;
    DkImage drawn_image;
    const CropRect seen = g_bridge.shown_rect();
    if (frame.in_place && g_window_images) {
        // In the game's texture, from its first pixel to the crop's last.
        const auto across = static_cast<std::uint32_t>(seen.x + seen.width);
        const auto down = static_cast<std::uint32_t>(seen.y + seen.height);
        g_window_images->init_image(
            drawn_in(frame), frame.strip ? g_window_images->height() : down, drawn_image);
        if (frame.strip) {
            DkImageView view;
            dkImageViewDefaults(&view, &drawn_image);
            const DkImageRect strip{
                frame.strip_x, frame.strip_y, 0, NvnBridge::strip_width, NvnBridge::strip_height, 1};
            const DkCopyBuf to{g_bridge.strip_address(), NvnBridge::strip_row,
                NvnBridge::strip_row * NvnBridge::strip_height};
            dkCmdBufCopyImageToBuffer(commands, &view, &strip, &to, 0);
        } else if (filter != nullptr) {
            const std::uint32_t whole = g_window_images->width();
            if (across < whole) {
                Gpu::go_on(commands, drawn_image, across, std::min(aa::margin, whole - across), down);
                dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
            }
            smoothed = g_gpu.antialias(commands, *filter, drawn_image, across, down, whole, g_bridge.bgr(),
                aa::Scratch{g_bridge.free_address(capture), g_bridge.free_bytes()},
                gen != nullptr ? aa::Scratch{g_bridge.input_address(gen->input_index()),
                                     NvnBridge::scaled_bytes(g_bridge.scaled_width(), g_bridge.scaled_height())}
                               : aa::Scratch{});
        }
    } else if (filter != nullptr) {
        DkImage part;
        const OwnImage* const input = gen != nullptr ? gen->own_input() : nullptr;
        smoothed = g_bridge.init_capture_part(capture, real_crop.width, real_crop.height, part)
            && g_gpu.antialias(commands, *filter, part, real_crop.width, real_crop.height, real_crop.width,
                g_bridge.bgr(), aa::Scratch{g_bridge.free_address(capture), g_bridge.free_bytes()},
                input != nullptr ? aa::Scratch{input->memory(), input->memory_bytes()} : aa::Scratch{});
    }
    if (smoothed) {
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        g_gpu.timestamp(commands, timestamp_aa_end);
        before = Before::tables;
    }
    g_smoothed.store(smoothed, std::memory_order_relaxed);
    // The upscaler by itself, over the picture where it is.
    bool larger = false;
    if (frame.scale && g_within) {
        DkImage whole;
        bool there = true;
        if (frame.in_place) {
            g_window_images->init_image(drawn_in(frame), height, whole);
        } else {
            there = g_bridge.init_capture_part(capture, width, height, whole);
        }
        larger = there
            && g_gpu.upscale_within(commands, *g_within, frame.filter, frame.fp16, frame.edges, whole, width, height,
                Rect{static_cast<std::uint32_t>(crop.x), static_cast<std::uint32_t>(crop.y),
                    static_cast<std::uint32_t>(crop.width), static_cast<std::uint32_t>(crop.height)},
                frame.shown_width, frame.shown_height, frame.sharpness, frame.flat);
        if (larger) {
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
            g_gpu.timestamp(commands, timestamp_mako_end);
        }
    }
    g_enlarged.store(larger, std::memory_order_relaxed);
    if (frame.upscale) {
        mako = into_input ? &gen->input() : mako_alone ? mako_output : &g_upscaled->image();
        // The list's first work (its start is the list's timestamp): its
        // tables bound with no invalidation (the submission's start
        // invalidated every descriptor cache), and its parameters pushed only
        // when they changed. With the generator, the real frame's output is
        // the second image every store goes to.
        g_gpu.upscale(commands, frame.filter, frame.fp16, frame.edges, *real, real_crop, width, height, *mako, width,
            height, frame.sharpness, frame.flat, mako_alone ? nullptr : mako_output, store == MakoStore::bgr);
        // Into the generator's input, its begin() barrier follows at once
        // (a full one, images invalidated): two drains of the GPU were one.
        if (!into_input || mako_check) {
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        }
        // The check: the copy as before, into the generated output, which no
        // generated frame takes in this list.
        if (mako_check) {
            g_gpu.blit(commands, *mako, Rect{0, 0, width, height}, g_bridge.output(capture, 0),
                Rect{0, 0, width, height});
        }
        // Also the chain's start: nothing is recorded between the two.
        g_gpu.timestamp(commands, timestamp_mako_end);
        real = mako;
        real_rect = Rect{0, 0, width, height};
        // Into the generator's input with nothing after it, the chain follows
        // Mako's dispatch as one wave follows another (Before::compute).
        before = into_input && !mako_check ? Before::compute : Before::tables;
    }

    // The generated frame's size in its output: the window's with Mako, the
    // game's crop without (the window shows only that rectangle).
    const std::uint32_t out_width = frame.upscale ? width : static_cast<std::uint32_t>(crop.width);
    const std::uint32_t out_height = frame.upscale ? height : static_cast<std::uint32_t>(crop.height);
    bool shown = false;
    bool checking = false;
    bool checked_input = false;
    bool lsfg_direct = false;
    bool lsfg_check = false;
    bool scaled = false;
    g_bridge.show_scaled(capture, false);
    float timestamp = 0.5F;
    std::uint32_t chain_end = timestamp_chain_end;
    if (gen != nullptr) {
        const GenConfig& config = gen->config();
        // Smoothed in the game's texture, its input comes from there.
        if (frame.in_place && frame.antialias) {
            g_gpu.blit(commands, drawn_image,
                Rect{static_cast<std::uint32_t>(seen.x), static_cast<std::uint32_t>(seen.y),
                    static_cast<std::uint32_t>(seen.width), static_cast<std::uint32_t>(seen.height)},
                gen->input(), Rect{0, 0, config.width, config.height});
            if (before == Before::nothing) {
                before = Before::copy;
            }
        }
        // Without Mako the chain's start is the list's timestamp.
        if (g_draw_into_history == 0 && !into_input) {
            if (has(opts, protocol::opt_blit_copies)) {
                g_gpu.blit(commands, *real, real_rect, gen->input(), Rect{0, 0, config.width, config.height});
                if (before == Before::nothing) {
                    before = Before::copy;
                }
            } else {
                g_gpu.draw(commands, *real, real_rect, real_width, real_height, gen->input(), config.width,
                    config.height);
                before = Before::tables;
            }
        }
        // Whether this frame's generated frames will be drawn: advance()'s
        // answer and the bypass (renut_lsfg_check needs the whole chain).
        // opt_scale_once: the pass stores at the generator's size and NVN's
        // copy into the window scales it, when the frame shows all of the
        // window. A smaller crop is drawn, as before; without the output the
        // draw needs, the real frame goes alone until the bridge has it.
        // From the drawn texture that copy goes to the crop, whatever it is.
        // The light form's draw goes into that image, at its size.
        const bool can_scale = !mako_check && !frame.check && has(opts, protocol::opt_scale_once)
            && (gen->direct_outputs() || gen->light()) && g_bridge.scaled_ready() && config.width == g_bridge.scaled_width()
            && config.height == g_bridge.scaled_height() && (drawn || (out_width == width && out_height == height));
        const bool show_generated = frame.show_generated && (can_scale || g_bridge.has_output(0));
        const bool will_show = gen->ready_after_advance() && show_generated;
        RecordOptions record;
        record.waves = has(opts, protocol::opt_waves);
        record.pass_marks = false;
        record.recorded = has(opts, protocol::opt_recorded);
        record.may_record = record.recorded
            && (!game_heap::ready() || game_heap::free_bytes() >= frame_margin + FrameGen::recorded_list_bytes);
        // renut_lsfg_skip_unshown (648): frames nobody will see get the
        // prepass only, in its own waves, when the graph shows the next
        // frames get from it what they would from the whole chain.
        record.prepass_only = !will_show && !frame.check && gen->has_prepass_order();
        // renut_lsfg_direct_out (g_lsfg_direct): the generate pass stores the
        // frame to be drawn into its output itself, and the draw goes. Until
        // one frame showed it, the first such frame checks it: the pass
        // stores into the output, runs once more into the chain's own image,
        // and that is drawn as every frame before into an image laid out as
        // the output; the CPU compares the two once the GPU is done
        // (finish_frame_body). Not in Mako's check (the generated output
        // holds its copy) nor in renut_lsfg_check (it reads the chain's image).
        const DirectCheck lsfg_state = g_lsfg_direct.load(std::memory_order_relaxed);
        // Nor in the light form, which has no such pass.
        const bool lsfg_fits = will_show && !mako_check && !frame.check && lsfg_state != DirectCheck::differs
            && !gen->light()
            && has(opts, protocol::opt_direct_out) && gen->direct_outputs() && g_bridge.outputs_rgba8()
            && config.width == width && config.height == height && out_width == width && out_height == height;
        lsfg_check = lsfg_fits && lsfg_state == DirectCheck::unknown && gen->generate_last() && prepare_lsfg_check();
        lsfg_direct = lsfg_fits && (lsfg_state == DirectCheck::same || lsfg_check);
        scaled = will_show && can_scale;
        record.direct_slot = lsfg_direct || scaled ? static_cast<int>(capture) : -1;
        const std::uint32_t phase = gen->phase();
        gen->begin(commands, before);
        // The steady pace's timestamp, pushed before the chain reads it; the
        // pace as ready puts the chain's own back.
        if (!record.prepass_only) {
            timestamp = steady_timestamp(frame, *gen);
            gen->push_timestamp(commands, 0, timestamp);
        }
        g_gpu.tables_replaced();
        gen->dispatches(commands, phase, record);
        // renut_lsfg_check: the phase once more as the graph's order gives it,
        // with every barrier and flush. The chain's only state from frame to
        // frame is in images this run rewrites with the same texels, so the two
        // generated frames must be the same bytes; so must the input drawn
        // and blitted when the blit made it.
        checking = frame.check && !gen->light() && gen->ready() && !record.prepass_only && prepare_check(config);
        checked_input = checking && g_draw_into_history == 0 && has(opts, protocol::opt_blit_copies);
        if (checking) {
            const std::uint32_t texels = config.width * config.height * 4U;
            gen->end(commands);
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
            read_back(commands, gen->generated(0), config.width, config.height, 0);
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
            gen->begin(commands, Before::check);
            gen->dispatches(commands, gen->phase(), RecordOptions{});
            gen->end(commands);
            read_back(commands, gen->generated(0), config.width, config.height, texels);
            if (checked_input) {
                g_gpu.draw(commands, *real, real_rect, real_width, real_height, g_check_input->image(), config.width,
                    config.height);
                dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
                read_back(commands, gen->input(), config.width, config.height, 2U * texels);
                read_back(commands, g_check_input->image(), config.width, config.height, 3U * texels);
            }
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_L2Cache);
        }
        const bool valid = gen->advance();
        g_history_valid.store(valid, std::memory_order_relaxed);
        if (valid && show_generated && !record.prepass_only && !mako_check) {
            // renut_lsfg_present_light_barrier (646): the chain done, as
            // between two waves, the tables left as they are. With LSFG's own
            // store nothing is drawn and, but for a copy of Mako's image,
            // nothing else follows the chain: the list's last barrier waits
            // for it, and the list's end is the chain's.
            if (lsfg_direct && !lsfg_check && !(frame.upscale && mako_output == nullptr)) {
                chain_end = timestamp_list_end;
            } else {
                gen->end_for_present(commands);
            }
            // The check's input draw bound the runtime's tables again.
            const bool chain_tables = !checked_input;
            const Rect from{0, 0, config.width, config.height};
            if (lsfg_check) {
                // LSFG's check: the generate pass once more, into the chain's
                // own image (the output holds its store), then that drawn as
                // every frame before, into the image laid out as the output.
                static_cast<void>(gen->generate_again(commands, phase, -1));
                gen->end_for_present(commands);
                g_gpu.draw_bound(commands, gen->present_texture(0), from, config.width, config.height,
                    g_lsfg_twin->image, out_width, out_height);
            }
            for (std::uint32_t index = 0; index < gen->generated_count() && !lsfg_direct && !scaled; ++index) {
                // Into the game's crop, as the real frame is: the window
                // shows only that rectangle.
                // Drawn, not blitted: the 2D engine's writes into the
                // pitch-linear outputs never showed (the real one read the
                // same texel in every scene). Sampled from the chain's own
                // tables: the same view and sampler the runtime's held.
                if (chain_tables) {
                    g_gpu.draw_bound(commands, gen->present_texture(index), from, config.width, config.height,
                        g_bridge.output(capture, index), out_width, out_height);
                } else {
                    g_gpu.draw(commands, gen->generated(index), from, config.width, config.height,
                        g_bridge.output(capture, index), out_width, out_height);
                }
            }
            if (gen->light()) {
                // The light form: the two real frames along the motion field,
                // straight into the output (or the image NVN scales).
                const LightDraw light = gen->light_draw(phase, timestamp);
                if (scaled) {
                    g_gpu.draw_light(commands, light, g_bridge.scaled(capture), g_bridge.scaled_part_width(capture),
                        g_bridge.scaled_part_height(capture));
                } else {
                    g_gpu.draw_light(commands, light, g_bridge.output(capture, 0), out_width, out_height);
                }
            }
            g_lsfg_output.store(lsfg_direct && !lsfg_check, std::memory_order_relaxed);
            g_bridge.show_scaled(capture, scaled);
            g_scaled_output.store(scaled, std::memory_order_relaxed);
            shown = true;
        } else if (!checking && frame.upscale && into_input && mako_output == nullptr) {
            // Mako's image is the chain's input, and the blit below reads it.
            gen->end(commands);
        }
        // renut_lsfg_one_closing_barrier (644): nothing drawn after the
        // chain, no barrier closes it but the list's last.
        if (chain_end == timestamp_chain_end) {
            g_gpu.timestamp(commands, timestamp_chain_end);
        }
    }
    // The real frame's output: stored by Mako itself, or Mako's image copied.
    if (frame.upscale && mako_output == nullptr) {
        g_gpu.blit(commands, *mako, Rect{0, 0, width, height}, g_bridge.output(capture, real_output),
            Rect{0, 0, width, height});
    }
    // No L2 flush (renut_lsfg_skip_l2_flush): the fence that closes the
    // submission cleans the L2 itself (SyncptAction with FlushCache) before
    // the CPU sees it, and NVN reads the outputs through the same L2.
    dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
    // After the barrier every command before it is done: the list's end.
    g_gpu.timestamp(commands, timestamp_list_end);
    // Not waited for here: the game goes on drawing while the GPU generates,
    // and the presents follow at the game's next acquire (finish_frame), on
    // the game's own thread still (presenting from another thread broke the
    // game's acquire).
    g_gpu.submit(false);
    g_pending
        = Pending{Phase::generating, frame, shown, checking, checked_input, capture, captured_ns, now_ns(), timestamp,
            mako_check ? store : MakoStore::copy, lsfg_check, chain_end,
            smoothed ? timestamp_aa_end : timestamp_list_start, larger};
    g_pending_valid = true;
    return true;
}

// Time the plugin held the game's thread since the last real frame.
std::uint64_t g_hook_ns{};

void max_per_second(const protocol::DiagCounter counter, std::uint32_t& worst, std::uint64_t& start,
    const std::uint32_t value) noexcept {
    worst = std::max(worst, value);
    const std::uint64_t now = now_ns();
    if (now - start > 1'000'000'000ULL) {
        link::set(counter, worst);
        worst = 0;
        start = now;
    }
}

void finish_frame_body() noexcept;

// An average over about the last 128 samples (two seconds at 60 real
// frames) for the overlay, which compares options in the same scene with it
// (a single frame's time swings with what the GPU ran for the game).
void average_into(const protocol::DiagCounter counter, float& average, const std::uint64_t from_ns,
    const std::uint64_t to_ns) noexcept {
    // A slot not written yet, or a list that took longer than a second.
    if (to_ns <= from_ns || to_ns - from_ns > 1'000'000'000ULL) {
        return;
    }
    const auto us = static_cast<float>((to_ns - from_ns) / 1000U);
    average = average == 0.0F ? us : average + (us - average) * (1.0F / 128.0F);
    link::set(counter, static_cast<std::uint32_t>(average + 0.5F));
}
float g_mako_avg_us{};
float g_aa_avg_us{};
float g_chain_avg_us{};
float g_list_avg_us{};

// The worker is one of the SDK's threads: the NVN driver allocates with the
// game's allocator, which aborts on a libnx thread.
alignas(16) std::array<std::byte, 0x400> g_os_thread{};
bool g_sdk_worker{};
// The SDK's calls for its priority and cores, null where the game's has none.
struct OsCalls {
    using ChangePriority = int (*)(void*, int);
    using Priority = int (*)(const void*);
    using Current = void* (*)();
    using SetCores = void (*)(void*, int, std::uint64_t);
    using Cores = std::uint64_t (*)();
    ChangePriority change_priority{};
    Priority priority{};
    Current current{};
    SetCores set_cores{};
    Cores cores{};
};
OsCalls g_os_calls{};
// nn::os 16 is the svc's 0x2c, the SDK's normal one: for the builds, which
// take long.
constexpr int worker_priority = 16;
int g_worker_priority{worker_priority};  // the worker's own

void set_worker_priority(const int wanted) noexcept {
    if (wanted >= 0 && wanted != g_worker_priority && g_os_calls.change_priority != nullptr) {
        static_cast<void>(g_os_calls.change_priority(g_os_thread.data(), wanted));
        g_worker_priority = wanted;
    }
}

// Before the worker's first start, on the present thread: any of the game's
// cores, and its priority over this thread's.
void ready_worker() noexcept {
    if (g_start_priority.load(std::memory_order_relaxed) >= 0 || g_os_calls.current == nullptr
        || g_os_calls.priority == nullptr) {
        return;
    }
    if (g_os_calls.set_cores != nullptr && g_os_calls.cores != nullptr) {
        // -3: the core it prefers stays.
        g_os_calls.set_cores(g_os_thread.data(), -3, g_os_calls.cores());
    }
    g_start_priority.store(std::max(g_os_calls.priority(g_os_calls.current()) - 1, 0), std::memory_order_relaxed);
}

// Moves the frames in flight on: generation once the capture is done, the
// presents once the generation is. none: what is ready only; capture: the
// oldest frame's generation on the GPU, waiting for its capture (bounded);
// head: the oldest frame shown, waiting for each step, the next ones as far
// as they are ready; all: every frame shown.
enum class Wait : std::uint8_t { none, capture, head, all };
bool g_advancing{};

// ---- the generation started by the worker (opt_start_at_once) -----------
//
// The present thread sees a capture done from the game's next NVN call. A
// game that sends its whole frame at once makes none until it is ready:
// Sonic Colors docked, 7 ms after its present, the GPU idle by then, and the
// generation then took turns with that new frame, 10 ms for its 4.8, with the
// game's next present waiting for it: 56 real frames and a quarter of the GPU
// free. The worker waits for the capture instead and submits the generation
// right behind it. Presents stay on the game's thread.

// Waits for the worker to be out of a state, a frame's timeout at most.
[[nodiscard]] bool wait_starter_out(const Starter state) noexcept {
    if (g_starter.load(std::memory_order_acquire) != state) {
        return true;
    }
    const std::uint64_t deadline = now_ns() + frame_timeout_ns;
    mutexLock(&g_state_lock);
    while (g_starter.load(std::memory_order_acquire) == state) {
        const std::uint64_t now = now_ns();
        if (now >= deadline) {
            break;
        }
        sync::wait(&g_idle, &g_state_lock, deadline - now);
    }
    mutexUnlock(&g_state_lock);
    return g_starter.load(std::memory_order_acquire) != state;
}

// The frame in flight back to the calling thread, before it looks at it or
// moves it on. only_ready: when that takes no wait and the capture is done;
// else the worker keeps it. False: the worker has it.
[[nodiscard]] bool take_start(const bool only_ready) noexcept {
    for (;;) {
        Starter state = g_starter.load(std::memory_order_acquire);
        if (state == Starter::none || state == Starter::taken) {
            return true;
        }
        if (state == Starter::waiting) {
            if (only_ready) {
                const int done = g_chain.sync_wait(g_bridge.sync(g_start_slot), 0);
                if (done != 0 && done != 1) {
                    return false;
                }
            }
            if (g_starter.compare_exchange_strong(state, Starter::taken, std::memory_order_acq_rel)) {
                return true;
            }
            continue;
        }
        if (only_ready) {
            return false;
        }
        if (!wait_starter_out(Starter::starting)) {
            abandon(Stall::frame);
            return false;
        }
    }
}

// The worker off the slots' syncs, before one is fenced again or goes. Its
// frame was taken back first, so what it waits for has passed.
void let_go_of_syncs() noexcept {
    if (!take_start(false) || !wait_starter_out(Starter::taken)) {
        abandon(Stall::frame);
    }
}

// The head of the frames in flight to the worker, when its capture is all it
// waits for. From the present thread, with nothing more to do to it.
void arm_start() noexcept {
    // The antialiasing or the upscaler by themselves in the game's textures
    // always: the game's next frame waits for them (acquire_ahead).
    if (!g_pending_valid || g_pending.phase != Phase::captured || g_pending.frame.check || !g_sdk_worker
        || !(has(g_control.optimizations, protocol::opt_start_at_once)
            || (g_pending.frame.in_place && !g_pending.frame.generate))
        || g_abandoned.load(std::memory_order_relaxed) || g_gpu.timed_out()) {
        return;
    }
    Starter state = g_starter.load(std::memory_order_acquire);
    if (state == Starter::taken && g_start_slot == g_pending.capture) {
        // Still in its wait for this very capture (no sync is fenced again
        // with the worker on it): the frame is its again.
        if (g_starter.compare_exchange_strong(state, Starter::waiting, std::memory_order_acq_rel)) {
            return;
        }
    }
    if (state != Starter::none) {
        return;
    }
    ready_worker();
    g_start_slot = g_pending.capture;
    g_starter.store(Starter::waiting, std::memory_order_release);
    mutexLock(&g_state_lock);
    g_start_pending = true;
    sync::wake_all(&g_wake);
    mutexUnlock(&g_state_lock);
}

// On the worker.
void start_generation() noexcept {
    if (g_starter.load(std::memory_order_acquire) == Starter::waiting) {
        const int state = g_chain.sync_wait(g_bridge.sync(g_start_slot), gpu_timeout_ns);
        Starter expected = Starter::waiting;
        // A capture that takes longer is the present thread's to give up on.
        if ((state == 0 || state == 1)
            && g_starter.compare_exchange_strong(expected, Starter::starting, std::memory_order_acq_rel)) {
            const std::uint64_t seen = now_ns();
            const std::uint64_t captured_ns = g_pending.captured_ns;
            if (!g_abandoned.load(std::memory_order_relaxed) && !g_gpu.timed_out()
                && generate_frame(g_pending.frame, g_pending.capture, captured_ns)) {
                add(g_timing.capture_latency, seen - captured_ns);
                bump(g_timing.capture_seen);
                g_started_apart.store(true, std::memory_order_relaxed);
            }
        }
    }
    mutexLock(&g_state_lock);
    g_starter.store(Starter::none, std::memory_order_release);
    sync::wake_all(&g_idle);
    mutexUnlock(&g_state_lock);
}

void advance_head(const bool block, const bool block_generation) noexcept {
    if (g_pending.phase == Phase::captured) {
        nvn::Sync* const sync = g_bridge.sync(g_pending.capture);
        const int state = g_chain.sync_wait(sync, 0);
        bool done = state == 0 || state == 1;
        if (!done && block) {
            const std::uint64_t asked = now_ns();
            done = gpu_wait(sync);
            add(g_timing.capture_wait, now_ns() - asked);
        }
        if (done) {
            add(g_timing.capture_latency, now_ns() - g_pending.captured_ns);
            bump(g_timing.capture_seen);
            g_pending_valid = false;
            ++g_progress;
            // With the GPU behind (a wait ran out of time), no more work for
            // it: the frame as the game made it, not 250 ms more of waiting
            // for a command slice.
            if (g_abandoned.load(std::memory_order_relaxed) || g_gpu.timed_out()
                || !generate_frame(g_pending.frame, g_pending.capture, g_pending.captured_ns)) {
                present_captured(g_pending.frame, g_pending.capture);
            }
            g_started_apart.store(false, std::memory_order_relaxed);
        } else if (block) {
            g_pending_valid = false;
            ++g_progress;
            present_captured(g_pending.frame, g_pending.capture);
        }
    }
    if (g_pending_valid && g_pending.phase == Phase::generating && (block_generation || g_gpu.current_done())) {
        ++g_progress;
        finish_frame_body();
    }
}

void advance(const Wait wait) noexcept {
    if (g_advancing || (!g_pending_valid && !g_queued_valid)) {
        return;
    }
    const std::uint64_t begin = now_ns();
    if (!take_start(wait == Wait::none)) {
        return;
    }
    g_advancing = true;
    bool block = wait != Wait::none;
    for (;;) {
        if (!g_pending_valid) {
            if (!g_queued_valid) {
                break;
            }
            // The frame behind becomes the head once the head is shown.
            g_pending = g_queued;
            g_queued_valid = false;
            g_pending_valid = true;
        }
        advance_head(block, block && wait != Wait::capture);
        if (g_pending_valid) {
            break;
        }
        // Shown: with head, a slot is free and the rest go on unwaited.
        if (wait != Wait::all) {
            block = false;
        }
    }
    g_hook_ns += now_ns() - begin;
    g_advancing = false;
}

void finish_frame() noexcept {
    advance(Wait::all);
}

// Before a frame is captured: a slot free for it, the oldest frame shown
// first when every slot is taken. With two slots the game's present waits
// only when the frame before last is not shown yet.
[[nodiscard]] bool make_room() noexcept {
    advance(Wait::none);
    const std::uint32_t slots = std::max(g_bridge.slots(), 1U);
    while (in_flight() >= slots) {
        if (g_advancing) {
            return false;
        }
        advance(Wait::head);
    }
    return true;
}

void finish_frame_body() noexcept {
    g_pending_valid = false;
    const Frame frame = g_pending.frame;
    bool shown = g_pending.shown;
    const bool checking = g_pending.checking;
    const bool checked_input = g_pending.checked_input;
    const std::uint32_t capture = g_pending.capture;
    const std::uint64_t generating_ns = g_pending.generating_ns;
    const float timestamp = g_pending.timestamp;
    const MakoStore mako_check = g_pending.mako_check;
    const bool lsfg_check = g_pending.lsfg_check;
    const std::uint32_t chain_end = g_pending.chain_end;
    const std::uint32_t work_start = g_pending.work_start;
    const bool larger = g_pending.larger;
    FrameGen* const gen = frame.generate ? g_gen.get() : nullptr;
    const CropRect crop = frame.crop;
    g_pair_due_ns = 0;
    stage(17);
    {
        const std::uint64_t asked = now_ns();
        g_gpu.wait_current();
        const std::uint64_t seen = now_ns();
        static std::uint32_t worst = 0;
        static std::uint64_t start = 0;
        max_per_second(protocol::diag_gpu_wait_max_us, worst, start, static_cast<std::uint32_t>((seen - asked) / 1000U));
        add(g_timing.gen_wait, seen - asked);
        if (generating_ns != 0) {
            add(g_timing.gen_latency, seen - generating_ns);
            bump(g_timing.gen_seen);
        }
    }
    stage(18);
    // The wait ran out of time: the generated frames and the timestamps are
    // not written yet (a gen time of 1271 s once). The real frame, from the
    // capture its sync covered.
    const bool late = g_gpu.timed_out();
    if (late) {
        shown = false;
    }
    // A shared window: what the frame took from its start to here, against
    // the refreshes its pair stays, decides when the next one starts.
    if (const std::uint64_t start = frame.start_ns; start != 0) {
        std::uint64_t ready = now_ns();
        // Settled, the pair waited for the game's next commands: its
        // generation was done before.
        if (g_settling && !late && generating_ns != 0) {
            ready = std::min(ready, generating_ns + g_gpu.timestamp_ns(timestamp_list_end)
                    - g_gpu.timestamp_ns(timestamp_list_start));
        }
        if (late) {
            g_start_hold.reset();
        } else if (shown && ready > start) {
            g_start_hold.frame(ready - start,
                static_cast<std::uint64_t>(std::max(g_pace_generated, 1) + std::max(g_pace_real, 1)) * g_refresh_ns);
        }
    }
    if (!late) {
        average_into(protocol::diag_gpu_list_avg_us, g_list_avg_us, g_gpu.timestamp_ns(timestamp_list_start),
            g_gpu.timestamp_ns(timestamp_list_end));
        if (work_start == timestamp_aa_end) {
            average_into(protocol::diag_gpu_aa_avg_us, g_aa_avg_us, g_gpu.timestamp_ns(timestamp_list_start),
                g_gpu.timestamp_ns(timestamp_aa_end));
        }
    }

    // How the game's texture is laid out, by the strip read both ways.
    if (frame.strip && !late && g_window_images) {
        g_window_images->note(drawn_in(frame), g_bridge.strips_seen());
        if (g_window_images->refused()) {
            g_drawn_unmapped.store(true, std::memory_order_release);
        }
    }

    // The chain's time, from a list where something waited for it before
    // the last timestamp (a frame not drawn closes no barrier on it).
    if (gen != nullptr && !late && (shown || checking)) {
        const std::uint32_t chain_start = frame.upscale ? timestamp_mako_end : work_start;
        const std::uint64_t spent = g_gpu.timestamp_ns(chain_end) - g_gpu.timestamp_ns(chain_start);
        average_into(protocol::diag_gpu_chain_avg_us, g_chain_avg_us, g_gpu.timestamp_ns(chain_start),
            g_gpu.timestamp_ns(chain_end));
        // With two slots the game's present waits for no generation, short or
        // long: nothing to make up for.
        g_light_hold_ns.store(gen->light() && g_bridge.slots() < 2U ? policy::light_hold_ns(g_chain_avg_us) : 0U,
            std::memory_order_relaxed);
        const auto us = static_cast<std::uint32_t>(spent / 1000U);
        g_gen_time_us.store(us, std::memory_order_relaxed);
        if (us > g_gen_time_max_us.load(std::memory_order_relaxed)) {
            g_gen_time_max_us.store(us, std::memory_order_relaxed);
        }
        // max_generation_time_us: a chain that ran late shows the real frame only.
        if (frame.max_generation_us != 0 && us > frame.max_generation_us) {
            g_missed.fetch_add(1, std::memory_order_relaxed);
            shown = false;
        }
    }
    if (checking && !late) {
        // The submit waited: the read-backs are in memory.
        const GenConfig& config = gen->config();
        const std::size_t size = std::size_t{config.width} * config.height * 4U;
        armDCacheFlush(g_check_block->cpu(), g_check_bytes);
        const auto* const bytes = static_cast<const std::uint8_t*>(g_check_block->cpu());
        const bool same = same_bytes(bytes, bytes + size, size)
            && (!checked_input || same_bytes(bytes + 2U * size, bytes + 3U * size, size));
        g_checks.fetch_add(1, std::memory_order_relaxed);
        if (!same) {
            g_check_failures.fetch_add(1, std::memory_order_relaxed);
        }
    }
    // LSFG's check (generate_frame): its store into the generated frame's
    // output against the draw into the image laid out as it. The same: used
    // from now on, and this frame shows it. Not: never used, and this frame
    // shows the real one alone (the output holds the store). A frame the GPU
    // did not finish checks nothing and keeps the image: a later one checks.
    if (lsfg_check && !late && g_lsfg_twin) {
        const bool same = g_bridge.output_same_as(
            capture, 0, g_lsfg_twin->memory.cpu(), mako_check_row_step, g_bridge.shown_bytes());
        g_lsfg_direct.store(same ? DirectCheck::same : DirectCheck::differs, std::memory_order_relaxed);
        g_lsfg_twin.reset();
        if (!same) {
            shown = false;
        }
    }
    if ((frame.upscale || larger) && !late) {
        g_upscale_time_us.store(static_cast<std::uint32_t>(
                                    (g_gpu.timestamp_ns(timestamp_mako_end) - g_gpu.timestamp_ns(work_start)) / 1000U),
            std::memory_order_relaxed);
        average_into(protocol::diag_gpu_mako_avg_us, g_mako_avg_us, g_gpu.timestamp_ns(work_start),
            g_gpu.timestamp_ns(timestamp_mako_end));
    }

    // The first generated frame goes into the game's own texture and is
    // presented; each later frame, the real one last, into a texture
    // acquired after that: the present before it frees the one on screen at
    // the next flip, so three window textures are enough (acquiring before
    // any present waited forever with three). NX-FPS, behind these
    // presents, spaces them at the output rate.
    if (shown) {
        stage(13);
        // Where the generated frame sits: the CPU reads a grid of the
        // previous capture, the current one and the generated output.
        if (gen != nullptr && g_draw_into_history != 0 && !g_bridge.from_drawn()) {
            static std::uint32_t every = 0;
            static std::uint64_t sums[3] = {};
            static std::uint32_t samples = 0;
            if (every++ % 4 == 0) {
                const std::uint32_t previous = (capture + 1U) % std::max(g_bridge.slots(), 1U);
                const auto channel_diff = [](const std::uint32_t a, const std::uint32_t b) {
                    std::uint32_t total = 0;
                    for (std::uint32_t shift = 0; shift < 24; shift += 8) {
                        const int d = static_cast<int>((a >> shift) & 0xFFU) - static_cast<int>((b >> shift) & 0xFFU);
                        total += static_cast<std::uint32_t>(d < 0 ? -d : d);
                    }
                    return total;
                };
                const auto cw = static_cast<std::uint32_t>(crop.width);
                const auto ch = static_cast<std::uint32_t>(crop.height);
                for (std::uint32_t gy = 1; gy < 18; ++gy) {
                    for (std::uint32_t gx = 1; gx < 32; ++gx) {
                        const std::uint32_t x = cw * gx / 32U;
                        const std::uint32_t y = ch * gy / 18U;
                        const std::uint32_t p = g_bridge.capture_texel(previous, x, y);
                        const std::uint32_t c = g_bridge.capture_texel(capture, x, y);
                        const std::uint32_t g = g_bridge.output_texel(capture, 0, x, y);
                        sums[0] += channel_diff(g, p);
                        sums[1] += channel_diff(g, c);
                        sums[2] += channel_diff(p, c);
                        ++samples;
                    }
                }
                if (samples >= 31U * 17U * 8U) {
                    link::set(protocol::diag_gen_vs_prev, static_cast<std::uint32_t>(sums[0] * 100U / samples));
                    link::set(protocol::diag_gen_vs_cur, static_cast<std::uint32_t>(sums[1] * 100U / samples));
                    link::set(protocol::diag_prev_vs_cur, static_cast<std::uint32_t>(sums[2] * 100U / samples));
                    sums[0] = sums[1] = sums[2] = 0;
                    samples = 0;
                }
            }
        }
        {
            // By thirds: the generated frame against the real one. Every 30th
            // shown frame, not every 4th: some 800 uncached reads on the
            // game's thread each time, for a figure the overlay shows.
            static std::uint32_t every = 0;
            static std::uint64_t sums[3] = {};
            static std::uint32_t samples = 0;
            if (every++ % 30 == 0 && !g_bridge.from_drawn()) {
                const auto cw = static_cast<std::uint32_t>(crop.width);
                const auto ch = static_cast<std::uint32_t>(crop.height);
                for (std::uint32_t gy = 1; gy < 18; ++gy) {
                    for (std::uint32_t gx = 1; gx < 48; ++gx) {
                        const std::uint32_t x = cw * gx / 48U;
                        const std::uint32_t y = ch * gy / 18U;
                        const std::uint32_t a = g_bridge.capture_texel(capture, x, y);
                        const std::uint32_t b = g_bridge.output_texel(capture, 0, x, y);
                        std::uint32_t total = 0;
                        for (std::uint32_t shift = 0; shift < 24; shift += 8) {
                            const int d = static_cast<int>((a >> shift) & 0xFFU) - static_cast<int>((b >> shift) & 0xFFU);
                            total += static_cast<std::uint32_t>(d < 0 ? -d : d);
                        }
                        sums[std::min(2U, gx * 3U / 48U)] += total;
                    }
                }
                ++samples;
                if (samples >= 8U) {
                    const std::uint64_t per_third = std::uint64_t{samples} * 17U * 16U;
                    link::set(protocol::diag_third_left, static_cast<std::uint32_t>(sums[0] * 100U / per_third));
                    link::set(protocol::diag_third_middle, static_cast<std::uint32_t>(sums[1] * 100U / per_third));
                    link::set(protocol::diag_third_right, static_cast<std::uint32_t>(sums[2] * 100U / per_third));
                    sums[0] = sums[1] = sums[2] = 0;
                    samples = 0;
                }
            }
        }
        static std::uint32_t sample = 0;
        if (sample++ % 30 == 0) {
            const std::uint32_t x = static_cast<std::uint32_t>(crop.width) / 2U;
            const std::uint32_t y = static_cast<std::uint32_t>(crop.height) / 2U;
            link::set(protocol::diag_texel_capture, g_bridge.capture_texel(capture, x, y));
            if (g_bridge.output_count() > real_output) {
                link::set(protocol::diag_texel_real, g_bridge.output_texel(capture, real_output, x, y));
            }
            link::set(protocol::diag_texel_generated, g_bridge.output_texel(capture, 0, x, y));
            link::set(protocol::diag_texel_capture_left, g_bridge.capture_texel(capture, x / 2U, y));
            link::set(protocol::diag_texel_capture_right, g_bridge.capture_texel(capture, x + x / 2U, y));
            link::set(protocol::diag_texel_capture_up, g_bridge.output_texel(capture, 0, x / 2U, y));
            link::set(protocol::diag_crop_size, (static_cast<std::uint32_t>(crop.width) << 16U)
                    | (static_cast<std::uint32_t>(crop.height) & 0xFFFFU));
        }
        // With the window the runtime's, the generated frame's texture too is
        // acquired here.
        int first = frame.texture;
        if (first < 0) {
            first = acquire_target(frame.queue, frame.window);
            if (first < 0) {
                return;
            }
        }
        // The steady pace: this pair's delay, and when its real frame gives
        // way to the next pair (the game's present, its period and the delay
        // nine pairs in ten stayed under), when the period leaves room. The
        // generated frame shows the game between its real frames, at its
        // timestamp.
        {
            const std::uint64_t at = now_ns();
            const std::uint64_t game_ns = frame.submitted_ns;
            if (game_ns != 0 && at > game_ns) {
                g_steady.note_delay(at - game_ns);
                g_second.delay_ms
                    = std::max(g_second.delay_ms, static_cast<std::uint32_t>((at - game_ns) / 1'000'000U));
            }
            if (generating_ns != 0 && at > generating_ns) {
                g_present_lead_ns = (g_present_lead_ns * 7U + (at - generating_ns)) / 8U;
            }
            const auto period = static_cast<std::uint64_t>(g_own_pacing.average_ns());
            if (period > steady_low_enter_ns) {
                g_steady_low = true;
            } else if (period < steady_low_leave_ns) {
                g_steady_low = false;
            }
            g_steady_holding = steady_pace(frame) && game_ns != 0
                && policy::SteadyPace::has_room(period, static_cast<std::uint32_t>(std::max(g_pace_generated, 1)),
                    static_cast<std::uint32_t>(std::max(g_pace_real, 1)), g_refresh_ns);
            g_pair_due_ns = g_steady_holding
                ? game_ns + period + g_steady.delay_quantile() + policy::SteadyPace::latch_ns
                : 0;
            g_present_content_ns = g_last_real_ns != 0 && g_last_real_ns < game_ns
                ? g_last_real_ns
                    + static_cast<std::uint64_t>(static_cast<double>(game_ns - g_last_real_ns) * timestamp)
                : game_ns;
        }
        present_copy(frame.queue, frame.window, g_bridge.present_from(capture, 0, static_cast<std::uint32_t>(first)),
            first, Shown::generated);
        g_generated_presents.fetch_add(1, std::memory_order_relaxed);
        link::count(protocol::diag_generated_presents);
        stage(20);
        const std::uint32_t count = gen->frames_made();
        NvnObject& acquire_sync = g_acquire_sync;
        const bool acquire_ready = g_acquire_ready;
        for (std::uint32_t index = 1; index <= count; ++index) {
            const std::uint32_t output = index < count ? index : real_output;
            int target = -1;
            stage(14);
            const std::uint64_t asked = now_ns();
            if (!acquire_ready || g_chain.acquire(frame.window, acquire_sync.as<nvn::Sync>(), &target) != 0
                || target < 0) {
                break;
            }
            g_release_unseen = true;
            {
                static std::uint64_t window_start = 0;
                static std::uint32_t worst = 0;
                const std::uint64_t got = now_ns();
                add(g_timing.acquires, got - asked);
                g_display_held_ns += got - asked;
                const auto waited = static_cast<std::uint32_t>((got - asked) / 1000U);
                worst = std::max(worst, waited);
                if (got - window_start > 1'000'000'000ULL) {
                    link::set(protocol::diag_present_wait_max_us, worst);
                    worst = 0;
                    window_start = got;
                }
            }
            stage(15);
            // The texture is free once the display lets it go, up to two
            // refreshes from now. Waiting for that on the CPU held the
            // game's thread up to 28 ms (every real frame over 40 ms had
            // it); the queue waits instead, ahead of the copy and present.
            if (g_chain.queue_wait_sync != nullptr) {
                using QueueWaitSync = int (*)(nvn::Queue*, const nvn::Sync*);
                reinterpret_cast<QueueWaitSync>(g_chain.queue_wait_sync)(frame.queue, acquire_sync.as<nvn::Sync>());
            } else if (!gpu_wait(acquire_sync.as<nvn::Sync>())) {
                break;
            }
            stage(16);
            // The real frame straight from the capture NVN made (not upscaled).
            const std::uint64_t copy = frame.generated_only
                ? g_bridge.present_from(capture, 0, static_cast<std::uint32_t>(target))
                : output == real_output && !frame.upscale
                ? g_bridge.restore_from(capture, static_cast<std::uint32_t>(target))
                : g_bridge.present_from(capture, output, static_cast<std::uint32_t>(target));
            if (index == count) {
                g_present_content_ns = frame.submitted_ns;
            }
            present_copy(frame.queue, frame.window, copy, target, index < count ? Shown::generated : Shown::real_after);
            if (index == count) {
                free_behind_copy(frame.queue, frame.game);
            }
            if (index < count) {
                g_generated_presents.fetch_add(1, std::memory_order_relaxed);
                link::count(protocol::diag_generated_presents);
            }
        }
        g_pair_due_ns = 0;
        return;
    }
    if (frame.upscale) {
        // The check's frame: the copy of Mako's image is in the generated
        // output, and that is what shows. Mako's own store is used from now
        // on if it holds the same bytes (a frame the GPU did not finish
        // checks nothing: a later one does).
        std::uint32_t output = real_output;
        if (mako_check != MakoStore::copy) {
            output = 0;
            if (!late) {
                const bool same
                    = g_bridge.outputs_same(capture, 0, real_output, mako_check_row_step, g_bridge.shown_bytes());
                mako_direct(mako_check).store(same ? DirectCheck::same : DirectCheck::differs, std::memory_order_relaxed);
            }
        }
        int target = frame.texture >= 0 ? frame.texture : acquire_target(frame.queue, frame.window);
        if (target < 0) {
            return;
        }
        g_present_content_ns = frame.submitted_ns;
        present_copy(frame.queue, frame.window,
            g_bridge.present_from(capture, output, static_cast<std::uint32_t>(target)), target);
        return;
    }
    // A real frame shown alone (the generated ones not ready, bypassed or
    // late): from the capture, the crop and its margin, as the real frame
    // after the generated ones is, not the game's whole texture (which the
    // game may be drawing into again while frames are in flight).
    present_captured(frame, capture, gen != nullptr ? Shown::alone : Shown::game, larger);
}

void worker(void*) {
    for (;;) {
        mutexLock(&g_state_lock);
        while (!g_frame_pending && !g_build_pending && !g_start_pending) {
            sync::wait(&g_wake, &g_state_lock);
        }
        const bool start_now = std::exchange(g_start_pending, false);
        const bool build_now = g_build_pending;
        const Build wanted = g_wanted_build;
        const instrument::SwapchainMap map = g_map;
        const std::uint64_t generation = g_map_generation;
        const CropRect crop = g_game_crop;
        const bool frame_now = g_frame_pending;
        const Frame frame = g_frame;
        mutexUnlock(&g_state_lock);

        if (start_now) {
            set_worker_priority(g_start_priority.load(std::memory_order_relaxed));
            start_generation();
        }
        if (build_now) {
            set_worker_priority(worker_priority);
            stage(1);
            build(wanted, generation, map, crop);
            if (!g_build_ok && (wanted.antialiasing != protocol::Antialiasing::off || wanted.scale)) {
                // Whatever it lacked, generation goes before the antialiasing.
                g_antialias.reset();
                g_within.reset();
                g_alone_short.store(true, std::memory_order_release);
                if (!works_alone(wanted)) {
                    build(without_antialiasing(wanted), generation, map, crop);
                }
            }
            stage(g_build_ok ? 2 : 3);
            if (!g_build_ok) {
                link::count(protocol::diag_builds_failed);
                g_build_failed_once = true;
            }
        }
        if (frame_now) {
            if (g_build_ok && !g_abandoned.load()) {
                run_frame(frame);
                stage(19);
                if (g_gpu.timed_out()) {
                    abandon();
                }
            } else {
                present_texture(frame.queue, frame.window, frame.texture);
            }
        }

        mutexLock(&g_state_lock);
        if (build_now) {
            g_build_pending = false;
        }
        if (frame_now) {
            g_frame_pending = false;
        }
        g_frame_busy = g_frame_pending;
        g_busy = g_frame_pending || g_build_pending;
        if (!g_busy) {
            sync::wake_all(&g_idle);
        }
        mutexUnlock(&g_state_lock);
    }
}

[[nodiscard]] bool start_sdk_worker() noexcept {
    using CreateThread = std::uint32_t (*)(void*, void (*)(void*), void*, void*, std::size_t, int, int);
    using StartThread = void (*)(void*);
    using SetThreadName = void (*)(void*, const char*);
    const auto create = reinterpret_cast<CreateThread>(
        symbols::function("_ZN2nn2os12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mii"));
    const auto start = reinterpret_cast<StartThread>(symbols::function("_ZN2nn2os11StartThreadEPNS0_10ThreadTypeE"));
    const auto name = reinterpret_cast<SetThreadName>(
        symbols::function("_ZN2nn2os13SetThreadNameEPNS0_10ThreadTypeEPKc"));
    if (create == nullptr || start == nullptr) {
        return false;
    }
    // nn::os priority 16 is the svc's 0x2c; -2 the default core.
    if (create(g_os_thread.data(), &worker, nullptr, g_stack.data(), g_stack.size(), worker_priority, -2) != 0) {
        return false;
    }
    g_os_calls.change_priority = reinterpret_cast<OsCalls::ChangePriority>(
        symbols::function("_ZN2nn2os20ChangeThreadPriorityEPNS0_10ThreadTypeEi"));
    g_os_calls.priority = reinterpret_cast<OsCalls::Priority>(
        symbols::function("_ZN2nn2os17GetThreadPriorityEPKNS0_10ThreadTypeE"));
    g_os_calls.current = reinterpret_cast<OsCalls::Current>(symbols::function("_ZN2nn2os16GetCurrentThreadEv"));
    g_os_calls.set_cores = reinterpret_cast<OsCalls::SetCores>(
        symbols::function("_ZN2nn2os17SetThreadCoreMaskEPNS0_10ThreadTypeEim"));
    g_os_calls.cores
        = reinterpret_cast<OsCalls::Cores>(symbols::function("_ZN2nn2os26GetThreadAvailableCoreMaskEv"));
    if (name != nullptr) {
        name(g_os_thread.data(), "leaven_nx");
    }
    start(g_os_thread.data());
    return true;
}

[[nodiscard]] bool start_worker() noexcept {
    if (g_thread_started) {
        return true;
    }
    if (start_sdk_worker()) {
        g_thread_started = true;
        g_sdk_worker = true;
        link::set(protocol::diag_worker_kind, 1);
        return true;
    }
    link::set(protocol::diag_worker_kind, 2);
    // The thread inherits newlib's global state, not the hooking thread's.
    auto** const reent_slot
        = reinterpret_cast<_reent**>(static_cast<std::byte*>(armGetTls()) + newlib_reent_tls_offset);
    _reent* const saved = *reent_slot;
    *reent_slot = _impure_ptr != nullptr ? _impure_ptr : &_impure_data;
    const ::Result created = threadCreate(&g_thread, &worker, nullptr, g_stack.data(), g_stack.size(), 0x2c, -2);
    *reent_slot = saved;
    if (R_FAILED(created)) {
        return false;
    }
    if (R_FAILED(threadStart(&g_thread))) {
        threadClose(&g_thread);
        return false;
    }
    g_thread_started = true;
    return true;
}

// Generation given up when a wait ran out of time comes back once all that
// was in flight has run, and a while later: the GPU was slow, not stuck
// (Sparking Zero entering a fight docked: one frame's chain over 250 ms,
// and generation stayed off for the rest of the run, whatever was done).
// A GPU that never catches up keeps it off, and so does a black screen.
[[nodiscard]] bool recovered() noexcept {
    if (g_stall == Stall::black || now_ns() - g_abandoned_at < g_recover_after_ns || in_flight() != 0) {
        return false;
    }
    mutexLock(&g_state_lock);
    const bool busy = g_busy || g_build_pending;
    mutexUnlock(&g_state_lock);
    if (busy) {
        return false;
    }
    if (g_gpu.valid() && !g_gpu.caught_up()) {
        return false;
    }
    if (g_stall == Stall::sync && g_bridge.valid()) {
        for (std::uint32_t slot = 0; slot < g_bridge.slots(); ++slot) {
            if (!g_slot_fenced[slot]) {
                continue;
            }
            const int state = g_chain.sync_wait(g_bridge.sync(slot), 0);
            if (state != 0 && state != 1) {
                return false;
            }
        }
    }
    g_recovered_at = now_ns();
    ++g_recoveries;
    publish_timeouts();
    g_failure = "";
    g_abandoned.store(false);
    return true;
}

// The game's threads wait for the frame in the worker, never for a build,
// and never past frame_timeout_ns: then generation is given up.
void wait_idle() noexcept {
    if (g_abandoned.load(std::memory_order_relaxed)) {
        return;
    }
    const std::uint64_t deadline = now_ns() + frame_timeout_ns;
    mutexLock(&g_state_lock);
    while (g_frame_busy) {
        const std::uint64_t now = now_ns();
        if (now >= deadline) {
            abandon(Stall::frame);
            break;
        }
        sync::wait(&g_idle, &g_state_lock, deadline - now);
    }
    mutexUnlock(&g_state_lock);
}

// At exit: the build too, for two seconds at most.
void wait_all() noexcept {
    const std::uint64_t deadline = now_ns() + 2'000'000'000ULL;
    mutexLock(&g_state_lock);
    while (g_busy) {
        const std::uint64_t now = now_ns();
        if (now >= deadline) {
            break;
        }
        sync::wait(&g_idle, &g_state_lock, deadline - now);
    }
    mutexUnlock(&g_state_lock);
}

// The channel given to the game's video decoder: 0 kept, 1 asked for,
// 2 given back, 3 to be taken again.
std::atomic<std::uint32_t> g_yield{};

// The game's video decoder asked for the channel: given back between frames,
// nothing in flight; the game's frames are shown as they are until it is
// taken again. Returns how that stands: 0, the channel is the plugin's.
[[nodiscard]] std::uint32_t lend_channel(const bool building) noexcept {
    const std::uint32_t yield = g_yield.load(std::memory_order_acquire);
    if (yield == 1 && !building && g_gpu.valid()) {
        finish_frame();
        g_gpu.idle();
        g_gpu.release_queue();
        g_yield.store(2, std::memory_order_release);
        return 2;
    }
    if (yield == 3) {
        if (g_gpu.restore_queue()) {
            g_yield.store(0, std::memory_order_release);
            return 0;
        }
        g_failure = "the GPU channel could not be taken back after a video";
        g_yield.store(2, std::memory_order_release);
        return 2;
    }
    return yield;
}

void request_build(const Build& wanted) noexcept {
    // None while the channel is given back: the build would need it.
    if (g_yield.load(std::memory_order_acquire) != 0) {
        return;
    }
    mutexLock(&g_state_lock);
    // No frame runs on the old build while the new one is made, and the
    // overlay no longer shows why the one before it failed.
    g_build_ok = false;
    // Nothing is built until the worker says so. A build that failed left the
    // one before it here, and going back to its settings then looked like
    // having it already: no build, and no generation for the rest of the game
    // (a display set to 110 Hz for a second and back to 60). How far the
    // copies reached stays, as they never reach less within a window.
    Build none;
    none.copy_width = g_built.copy_width;
    none.copy_height = g_built.copy_height;
    g_built = none;
    g_failure = "making the generator for these settings";
    g_wanted_build = wanted;
    g_build_pending = true;
    g_busy = true;
    sync::wake_all(&g_wake);
    mutexUnlock(&g_state_lock);
}

// ---- the game thread ----------------------------------------------------

void read_control() noexcept {
    protocol::ControlBlock control;
    if (link::read_control(control)) {
        if (control.memory_mb != g_control.memory_mb) {
            // Other memory: a build that had none is worth another try.
            game_heap::set_limit(std::size_t{control.memory_mb} << 20U);
            g_build_failed_once = false;
            // Lowered: what is over it and nothing uses goes back at once.
            if (game_heap::limit() != 0 && game_heap::pool_bytes() > game_heap::limit()) {
                game_heap::trim();
            }
        }
        g_control = control;
    }
}

constexpr const char* failure_off_at_start = "off when the game started: save this game's profile and restart it";

[[nodiscard]] const char* state_word(const protocol::RuntimeState state) noexcept {
    switch (state) {
    case protocol::RuntimeState::active:
        return "active";
    case protocol::RuntimeState::warming:
        return "warming";
    case protocol::RuntimeState::bypass:
        return "bypass";
    default:
        return "unavailable";
    }
}

// The runtime log: every change of what the runtime does, and while it is
// enabled a line of counts every ten seconds.
void log_status(const protocol::StatusBlock& status, const Build& build) noexcept {
    if (!runtime_log::enabled()) {
        return;
    }
    struct Seen {
        protocol::RuntimeState state{protocol::RuntimeState::unavailable};
        GenerationMode mode{GenerationMode::off};
        std::uint8_t enabled{0xff};
        std::uint32_t textures{};
        std::uint32_t width{};
        std::uint32_t height{};
        bool docked{};
        bool upscale{};
        const char* failure{};
    };
    static Seen seen;
    static std::uint64_t next_counts_ns = 0;
    const bool upscale = (status.flags & protocol::status_upscale_active) != 0;
    const Seen now_seen{status.state, status.active_mode, g_control.enabled, g_map.texture_count, build.width,
        build.height, (status.flags & protocol::status_docked) != 0, upscale, g_failure};
    if (now_seen.state != seen.state || now_seen.mode != seen.mode || now_seen.enabled != seen.enabled
        || now_seen.textures != seen.textures || now_seen.width != seen.width || now_seen.height != seen.height
        || now_seen.docked != seen.docked || now_seen.upscale != seen.upscale
        || std::strcmp(now_seen.failure, seen.failure != nullptr ? seen.failure : "") != 0) {
        seen = now_seen;
        const std::string_view mode_text = protocol::mode_name(status.active_mode);
        runtime_log::line("leaven_nx: %s, enabled %u, mode %.*s, %s, window %u textures%s %ux%u fmt %u, "
                          "generator %ux%u, Mako %s, '%s'",
            state_word(status.state), static_cast<unsigned>(g_control.enabled), static_cast<int>(mode_text.size()),
            mode_text.data(), now_seen.docked ? "docked" : "handheld", static_cast<unsigned>(g_map.texture_count),
            virtual_window::owns(reinterpret_cast<const nvn::Window*>(g_map.window)) ? " (virtual)" : "",
            static_cast<unsigned>(status.swapchain_width), static_cast<unsigned>(status.swapchain_height),
            static_cast<unsigned>(status.swapchain_format), static_cast<unsigned>(build.width),
            static_cast<unsigned>(build.height), upscale ? "on" : "off", g_failure);
    }
    const std::uint64_t now = now_ns();
    if (g_control.enabled != 0 && now >= next_counts_ns) {
        next_counts_ns = now + 10'000'000'000ULL;
        runtime_log::line("leaven_nx: real %u.%01u fps, generated %u.%01u fps, presented %u.%01u fps (NX-FPS %u), "
                          "%llu generated in all, gen %u us (max %u), late %llu, A/B %u/%u same, refresh %u Hz, "
                          "pace %d+%d (alone %d), lock %u",
            status.real_fps_millis / 1000U, (status.real_fps_millis % 1000U) / 100U,
            status.generated_fps_millis / 1000U, (status.generated_fps_millis % 1000U) / 100U,
            status.present_fps_millis / 1000U, (status.present_fps_millis % 1000U) / 100U,
            static_cast<unsigned>(limiter::presented_fps()),
            static_cast<unsigned long long>(g_generated_presents.load(std::memory_order_relaxed)),
            status.generation_time_avg_us, status.generation_time_max_us,
            static_cast<unsigned long long>(status.missed_deadlines),
            static_cast<unsigned>(status.checks - status.check_failures), static_cast<unsigned>(status.checks),
            static_cast<unsigned>(limiter::current_refresh()), g_pace_generated, g_pace_real, g_pace_alone,
            static_cast<unsigned>(limiter::fps_lock(g_docked)));
    }
}

void publish(const GenerationMode mode, const Build& build, const bool upscale) noexcept {
    {
        const auto units = [](const std::size_t bytes) noexcept {
            return static_cast<std::uint32_t>(std::min<std::size_t>(bytes >> 16U, 0xFFFFU));
        };
        link::set(protocol::diag_heap_free, (units(g_free_after_build) << 16U) | units(game_heap::free_bytes()));
    }
    // What the plugin took while the game runs, and what the game has left
    // for itself: at the least seen it is how near it came to its limit.
    // With ask_game, how much more could have been set aside.
    link::set(protocol::diag_memory_used_kib, static_cast<std::uint32_t>(pool_used() >> 10U));
    if (game_heap::limit() != 0) {
        link::set(protocol::diag_heap_bytes, static_cast<std::uint32_t>(game_heap::pool_bytes() >> 10U));
    }
    if (game_heap::maps_while_running() || game_heap::asks_game() || game_heap::limit() != 0) {
        const game_heap::Mapped mapped = game_heap::mapped();
        const auto left = static_cast<std::uint32_t>(std::min<std::size_t>(mapped.left >> 10U, 0xFFFFFFFFU));
        static std::uint32_t least = 0xFFFFFFFFU;
        least = std::min(least, left);
        if (game_heap::maps_while_running() || game_heap::takes_startup_block()) {
            link::set(protocol::diag_mapped_kib, static_cast<std::uint32_t>(mapped.bytes >> 10U));
            link::set(protocol::diag_mapped_refused, mapped.refused);
        }
        link::set(protocol::diag_left_kib, left);
        link::set(protocol::diag_left_least_kib, least);
    }
    protocol::StatusBlock status;
    status.abi_version = protocol::abi_version;
    status.struct_size = sizeof(protocol::StatusBlock);
    status.runtime_version = lsfg::version::runtime_version;
    status.api = protocol::GraphicsApi::nvn;
    status.state = !g_build_ok         ? protocol::RuntimeState::unavailable
        : mode == GenerationMode::off ? protocol::RuntimeState::bypass
        : g_history_valid.load()       ? protocol::RuntimeState::active
                                       : protocol::RuntimeState::warming;
    status.swapchain_buffers = static_cast<std::uint8_t>(g_map.texture_count);
    status.swapchain_width = g_map.textures[0].width;
    status.swapchain_height = g_map.textures[0].height;
    status.swapchain_format = g_map.textures[0].format;
    const double average = g_pacing.average_ns();
    const std::uint32_t real_milli = average > 0.0 ? static_cast<std::uint32_t>(1e12 / average) : 0U;
    status.real_fps_millis = real_milli;
    g_real_milli = real_milli;
    // Generated frames presented per second, measured over at least a second.
    {
        const std::uint64_t now = now_ns();
        const std::uint64_t count = g_generated_presents.load(std::memory_order_relaxed);
        if (g_generated_seen_ns == 0) {
            g_generated_seen_ns = now;
            g_generated_seen = count;
        } else if (now - g_generated_seen_ns >= 1'000'000'000ULL) {
            g_generated_milli = static_cast<std::uint32_t>(
                (count - g_generated_seen) * 1'000'000'000'000ULL / (now - g_generated_seen_ns));
            g_generated_seen = count;
            g_generated_seen_ns = now;
        }
    }
    status.generated_fps_millis = g_generated_milli;
    // NX-FPS counts every present that reaches it, generated ones included
    // (its FPSticks alternate 0.3 ms and the real interval); without it, the
    // real and the generated frames counted here. While the runtime
    // presents, the real frames are written over NX-FPS's count, so
    // FPSLocker shows the game's own fps against its lock.
    if (g_active) {
        status.present_fps_millis = real_milli + g_generated_milli;
        limiter::report_presented(real_milli);
    } else {
        status.present_fps_millis
            = limiter::presented_fps() != 0 ? limiter::presented_fps() * 1000U : real_milli + g_generated_milli;
    }
    status.generation_time_avg_us = g_gen_time_us.load();
    status.generation_time_max_us = g_gen_time_max_us.load();
    status.missed_deadlines = g_missed.load();
    status.game_sync_waits = g_game_sync_waits.load(std::memory_order_relaxed);
    status.game_sync_detail = (std::min(g_game_sync_sooner.load(std::memory_order_relaxed), 0xFFFFU) << 16U)
        | g_game_sync_max_us.exchange(0, std::memory_order_relaxed);
    status.checks = g_checks.load(std::memory_order_relaxed);
    status.check_failures = g_check_failures.load(std::memory_order_relaxed);
    status.history_valid = g_history_valid.load() ? 1 : 0;
    status.active_mode = mode;
    const protocol::UpscaleSettings& upscaler = g_docked ? g_control.upscale_docked : g_control.upscale_handheld;
    status.upscale_filter = upscaler.filter;
    const bool smoothed
        = (mode != GenerationMode::off || upscale || g_active) && g_smoothed.load(std::memory_order_relaxed);
    const bool smooth_edges = upscale && upscaler.smooth_edges != 0 && !smoothed
        && g_gpu.smooths_edges(upscaler.filter);
    // The way Mako's store takes with this window, and how its check went.
    const MakoStore store = upscale ? mako_store(g_control.optimizations) : MakoStore::copy;
    const DirectCheck checked
        = store != MakoStore::copy ? mako_direct(store).load(std::memory_order_relaxed) : DirectCheck::unknown;
    const DirectCheck lsfg_checked = g_lsfg_direct.load(std::memory_order_relaxed);
    const bool lsfg_output = mode != GenerationMode::off && g_lsfg_output.load(std::memory_order_relaxed);
    const bool scaled_output = mode != GenerationMode::off && g_scaled_output.load(std::memory_order_relaxed);
    status.flags = (g_docked ? protocol::status_docked : 0U) | (limiter::engaged() ? protocol::status_limiter_engaged : 0U)
        | (upscale ? protocol::status_upscale_active : 0U)
        | (upscale && g_mako_output.load(std::memory_order_relaxed) ? protocol::status_mako_output : 0U)
        | (store == MakoStore::bgr ? protocol::status_mako_bgr : 0U)
        | (checked == DirectCheck::same ? protocol::status_mako_checked : 0U)
        | (checked == DirectCheck::differs ? protocol::status_mako_check_failed : 0U)
        | (lsfg_output ? protocol::status_lsfg_output : 0U)
        | (scaled_output ? protocol::status_scaled_output : 0U)
        | (g_scaled_refused ? protocol::status_scaled_refused : 0U)
        | (lsfg_checked == DirectCheck::same ? protocol::status_lsfg_checked : 0U)
        | (lsfg_checked == DirectCheck::differs ? protocol::status_lsfg_check_failed : 0U)
        | (upscale && upscaler.filter == protocol::UpscaleFilter::mako && upscaler.fp16 != 0 && !smooth_edges
                  && g_gpu.fp16_available()
              ? protocol::status_mako_fp16
              : 0U)
        | (smooth_edges ? protocol::status_smooth_edges : 0U)
        | (!smoothed                                               ? 0U
                  : g_built.antialiasing == protocol::Antialiasing::smaa ? protocol::status_smaa
                                                                   : protocol::status_fxaa)
        | g_left_out
        | (g_gen && g_gen->has_waves() && has(g_control.optimizations, protocol::opt_waves) ? protocol::status_waves_active : 0U)
        | (g_release_holding.load(std::memory_order_relaxed) ? protocol::status_low_latency_hold : 0U);
    status.generator_width = static_cast<std::uint16_t>(build.width);
    status.generator_height = static_cast<std::uint16_t>(build.height);
    status.render_width = static_cast<std::uint16_t>(g_game_crop.width);
    status.render_height = static_cast<std::uint16_t>(g_game_crop.height);
    // The display's own, not the mode's 60 or 120: it may be set to any other.
    status.output_refresh_hz = static_cast<std::uint16_t>((1'000'000'000ULL + g_refresh_ns / 2U) / g_refresh_ns);
    status.base_fps = static_cast<std::uint16_t>(policy::info(mode).base_fps);
    status.reserve_needed_mb = static_cast<std::uint16_t>(g_reserve_needed_mb.load(std::memory_order_relaxed));
    status.barriers_per_frame = g_gen ? static_cast<std::uint16_t>(g_gen->barriers_per_frame(has(g_control.optimizations, protocol::opt_waves))) : 0;
    status.upscale_time_us = g_upscale_time_us.load();
    // Under the NVN bridge the real frame is presented in place, so real
    // from history and draw into slot have nothing to remove; direct out
    // counts while LSFG's own store is used.
    constexpr std::uint32_t inherent = protocol::opt_real_from_history
        | protocol::opt_scale_at_present | protocol::opt_draw_into_slot | protocol::opt_one_flush
        | protocol::opt_skip_l2_flush | protocol::opt_one_closing_barrier | protocol::opt_present_light_barrier
        | protocol::opt_skip_unshown;
    status.active_optimizations = g_control.optimizations & ~inherent;
    if (!lsfg_output) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_direct_out);
    }
    if (!scaled_output) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_scale_once);
    }
    if (!g_bridge.valid() || !g_bridge.several()) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_few_copies);
    }
    if (g_draw_into_history == 0) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_draw_into_history);
    }
    if (g_started_ungenerated && g_control.enabled != 0) {
        status.flags |= protocol::status_off_at_start;
    }
    if (g_started_off && g_control.antialiasing != protocol::Antialiasing::off) {
        status.flags |= protocol::status_antialiasing_off_at_start;
    }
    if (g_started_off && upscaler.mode != protocol::UpscaleMode::off) {
        status.flags |= protocol::status_upscale_off_at_start;
    }
    if (!g_gen || !g_gen->light()) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_light);
    }
    if (!g_gen || !g_gen->agree()) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_agree);
    }
    if (!g_gen || !g_gen->config().compute_wait) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_compute_wait);
    }
    if (!g_gen || g_gen->recorded_lists() == 0) {
        status.active_optimizations &= ~static_cast<std::uint32_t>(protocol::opt_recorded);
    }
    const std::size_t length = std::min(std::strlen(g_failure), status.message.size());
    std::memcpy(status.message.data(), g_failure, length);
    status.message_size = static_cast<std::uint16_t>(length);
    link::write_status(status);
    link::count(protocol::diag_publishes);
    log_status(status, build);
}

void deactivate() noexcept {
    g_light_hold_ns.store(0, std::memory_order_relaxed);
    finish_frame();
    keep_promise();
    let_go_of_syncs();
    g_owns_window = false;
    g_game_sync.store(nullptr, std::memory_order_release);
    g_drawn_wanted.store(false, std::memory_order_release);
    g_drawn_last.store(-1, std::memory_order_release);
    g_sends_first.reset();
    for (std::atomic<bool>& fenced : g_texture_fenced) {
        fenced.store(false, std::memory_order_relaxed);
    }
    wait_idle();
    if (g_active_window != nullptr) {
        g_chain.set_interval(g_active_window, g_game_interval);
        g_applied_interval = 0;
        if (g_crop_owned && g_crop_seen) {
            set_crop(g_active_window, g_game_crop);
        }
    }
    g_crop_owned = false;
    g_enlarged.store(false, std::memory_order_relaxed);
    g_active = false;
    g_active_window = nullptr;
    g_start_hold.reset();
    g_frame_start_ns = 0;
    g_release_unseen = false;
    g_started_early = false;
    g_pair.store(Pair::none, std::memory_order_release);
    limiter::release(docked_now());
    if (g_gen) {
        g_gen->reset();
    }
    g_pacing.reset();
    g_own_pacing.reset();
    g_display_held_ns = 0;
}

} // namespace

void seed(const protocol::ControlBlock& control) noexcept {
    g_control = control;
    game_heap::set_limit(std::size_t{control.memory_mb} << 20U);
}

void seed_window_textures(const std::uint8_t setting) noexcept {
    g_window_textures = setting;
}

void seed_start(const bool generating, const bool by_itself) noexcept {
    g_started_off = !generating && !by_itself;
    g_started_ungenerated = !generating;
    g_carried = g_control.antialiasing;
}

bool started_off() noexcept {
    return g_started_off;
}

namespace {

// All that a build makes, back to the pool: nothing in flight, on the worker
// or on the game's queue (drain, or free_build).
void release_build() noexcept {
    g_gpu.idle();
    g_build_ok = false;
    // How far the copies reached stays, as in request_build.
    Build none;
    none.copy_width = g_built.copy_width;
    none.copy_height = g_built.copy_height;
    g_built = none;
    g_check_block.reset();
    g_check_input.reset();
    g_check_bytes = 0;
    g_lsfg_twin.reset();
    g_upscaled.reset();
    g_antialias.reset();
    g_within.reset();
    g_window_images.reset();
    g_bridge.destroy();
    g_gen.reset();
}

// The memory bar's choice of window, its memory and the build's in the pool.
struct BarWindow {
    bool shared{};
    std::uint32_t textures{};  // the window's
    std::uint32_t own{};       // of them, the plugin's
    Build build{};
};

[[nodiscard]] BarWindow bar_window(
    const instrument::TextureRecord& layout, const std::uint32_t game_count, const std::uint32_t wanted) noexcept {
    const policy::Extent window{layout.width, layout.height};
    const std::size_t texture = virtual_window::bytes_for(layout, 1);
    std::uint32_t why = 0;
    g_shared_window = false;
    const Build own = expected_build(layout.width, layout.height);
    const std::uint32_t fewest = std::max(game_count + 1U, virtual_window::min_textures);
    for (std::uint32_t count = wanted; count >= fewest; --count) {
        if (room_for(own, window, layout.format, texture, count, why)) {
            return {false, count, count, own};
        }
        game_heap::trim();
    }
    g_shared_window = true;
    const Build shared = expected_build(layout.width, layout.height);
    const std::uint32_t kept = std::min(game_count > 1U ? game_count - 1U : 0U, virtual_window::shared_textures - 1U);
    Build build = shared;
    for (std::uint32_t lines = shared.height; lines != 0; lines = policy::lower_height(lines)) {
        build = at_height(shared, window, lines);
        if (room_for(build, window, layout.format, texture, virtual_window::shared_textures - kept, why)) {
            break;
        }
        game_heap::trim();
    }
    return {true, virtual_window::shared_textures, virtual_window::shared_textures - kept, build};
}

void note_extension(const std::uint32_t word) noexcept {
    g_extend_word = word;
    link::set(protocol::diag_window_extend, word);
}

// NVN's flag for a compressed texture.
constexpr std::uint32_t texture_compressible = 0x8;

// Whether WindowImages takes textures, as they are or had they not been
// compressed ones.
[[nodiscard]] bool can_map_all(const instrument::TextureRecord* const records, const std::uint32_t count,
    const std::uint32_t but = 0) noexcept {
    return count != 0 && std::all_of(records, records + count, [but](instrument::TextureRecord record) {
        record.flags &= ~but;
        return WindowImages::can_map(record);
    });
}

// The window for the antialiasing by itself, where it cannot work in the
// game's own textures (Ahead): textures of the runtime's so that
// the game draws its next frame while the last one is smoothed
// (virtual_window::Kind::pair). Without the memory for them, and for the build
// that follows, fewer, or only the game's (single). Without that much, the
// window stays the game's own: smoothed just the same, with the game's next
// acquire waiting for it.
[[nodiscard]] bool extend_to_smooth(const nvn::WindowBuilder* const builder, nvn::Texture* const* const game,
    const std::uint32_t game_count, const instrument::TextureRecord& layout, nvn::Texture* const*& textures,
    std::uint32_t& count) noexcept {
    if (!NvnBridge::antialiased_format(layout.format)) {
        note_extension(3);
        return false;
    }
    if (game_count <= g_game_records.size() && can_map_all(g_game_records.data(), game_count)) {
        note_extension(7U | (game_count << 8U));
        return false;
    }
    if (g_bridge.valid() && (g_bridge.width() != layout.width || g_bridge.height() != layout.height)) {
        drain();
        release_build();
    }
    const std::size_t leave
        = build_bytes(expected_build(layout.width, layout.height), layout.width, layout.height, layout.format);
    bool added = false;
    for (const virtual_window::Kind kind : {virtual_window::Kind::pair, virtual_window::Kind::single}) {
        nvn::Texture* const* own = nullptr;
        std::uint32_t own_count = 0;
        added = virtual_window::extend(g_procs, builder, game, game_count, virtual_window::pair_textures, layout, own,
            own_count, leave, kind);
        if (added && game_heap::ready() && game_heap::free_bytes() < leave && !game_heap::reserve(leave)) {
            // They would take the antialiasing's own memory.
            virtual_window::release();
            added = false;
        }
        if (added) {
            textures = own;
            count = own_count;
            break;
        }
        game_heap::trim();
    }
    note_extension((added ? 6U : 5U) | ((added ? count : game_count) << 8U)
        | (static_cast<std::uint32_t>(virtual_window::last_failure()) << 16U));
    return added;
}

} // namespace

bool extend_window(const nvn::WindowBuilder* const builder, nvn::Texture* const* const game,
    const std::uint32_t game_count, const instrument::TextureRecord* const records, nvn::Texture* const*& textures,
    std::uint32_t& count) noexcept {
    const instrument::TextureRecord& layout = records[0];
    // Every title its profile enables gets them (the profile can turn them
    // off; a title that starts with everything off gets none, as they come
    // from the game's own heap, and one with only the antialiasing on fewer,
    // extend_to_smooth): the window is built once at the game's
    // start (Pokemon Legends Arceus: two, "too few window textures"). A
    // generated frame
    // needs a texture free besides the one on screen, the real one the
    // worker holds and the one the game renders into next: three plus one
    // per generated frame (three was too few: acquiring waited forever).
    if (!g_configured) {
        note_extension(1);
        return false;
    }
    settle();
    let_go_of_window(nullptr);
    for (std::uint32_t index = 0; index < g_game_records.size(); ++index) {
        g_game_records[index] = index < game_count ? records[index] : instrument::TextureRecord{};
    }
    game_heap::take_startup_block();
    g_shared_window = false;
    if (g_window_textures == profile::Presentation::window_textures_off) {
        note_extension(3);
        return false;
    }
    if (g_started_ungenerated) {
        // The upscaler by itself takes no memory for a window before its game
        // is seen to draw into less of it: where it cannot work in the game's
        // textures it does in a copy, with the window left as it is.
        if (to_carry() == protocol::Antialiasing::off) {
            note_extension(4U | (game_count << 8U));
            return false;
        }
        return extend_to_smooth(builder, game, game_count, layout, textures, count);
    }
    // Three are enough to show the frames, but then the game's next acquire
    // waits until both the generated and the real frame are on screen, and
    // a game near its frame budget misses frames (Batman: 27 real fps, 50 to
    // 60 shown, judder). One texture more per generated frame lets the game
    // draw while they are shown. (The crash once blamed on these textures
    // came from the worker using the window; frames now run on the game's
    // thread.)
    std::uint32_t wanted = g_window_textures;
    // Or the game draws into one of its own and its others stay in the
    // window (virtual_window::shared_textures): the runtime makes the rest.
    bool shared = g_window_textures == profile::Presentation::window_textures_shared;
    if (shared) {
        wanted = virtual_window::shared_textures;
    } else if (g_window_textures == profile::Presentation::window_textures_auto) {
        // One more than the frames need: two frames' presents queued at once
        // (one late, the next on time) left none free, and the runtime's
        // acquire held the game's present for a refresh or two (Batman:
        // the plugin up to 62 ms in a frame, real frames over 40 ms).
        wanted = 4U + std::max(policy::generated_frames(g_control.mode), 1U);
    }
    if (!shared && game_count >= wanted) {
        note_extension(4U | (game_count << 8U));
        return false;
    }
    // The game's window made again at another size (docked, undocked): the
    // bridge, Mako's image and the check's are the old window's size and
    // serve the new one no more, and holding them while its textures were
    // made left no room for those (Sparking Zero docked: 1080p textures,
    // 27 MB of the 720p build still held, "too few window textures"). The
    // generator stays when the new window gives it the same size. The GPU is
    // done with them as with the window's own textures virtual_window frees
    // here: the frames' fences covered the captures, and the game made the
    // old window's textures go before it gave these.
    g_shared_window = shared;
    Build expected = expected_build(layout.width, layout.height);
    // With the memory bar, and the window left to the plugin: one of its own
    // when the bar and the game have the memory for it and for the generator
    // asked for, else one shared with the game's textures, which takes one or
    // two in place of four or five.
    g_bar_shared = false;
    const bool by_bar
        = game_heap::limit() != 0 && g_window_textures == profile::Presentation::window_textures_auto;
    bool fitted = false;
    if (by_bar) {
        if (!virtual_window::keeps(layout, shared)) {
            drain();
            release_build();
            virtual_window::release();
            game_heap::trim();
            const BarWindow chosen = bar_window(layout, game_count, wanted);
            shared = chosen.shared;
            wanted = chosen.textures;
            expected = chosen.build;
            fitted = true;
            // The textures, which stay as long as the window, in a chunk of
            // their own: with the generator's in the same one, the game would
            // get nothing back when the bar is lowered.
            game_heap::trim();
            std::array<std::size_t, virtual_window::max_textures> pieces{};
            const std::uint32_t own = std::min(chosen.own, virtual_window::max_textures);
            std::fill_n(pieces.begin(), own, virtual_window::bytes_for(layout, 1));
            static_cast<void>(game_heap::prepare(std::span<const std::size_t>{pieces.data(), own}));
        } else if (shared) {
            wanted = virtual_window::shared_textures;
        }
        g_shared_window = shared;
    }
    const bool resized = g_bridge.valid() && (g_bridge.width() != layout.width || g_bridge.height() != layout.height);
    const bool regenerate = g_gen != nullptr
        && !generator_serves(expected, history_outside(expected, layout.width, layout.height, layout.format));
    if (resized || regenerate) {
        drain();
        g_gpu.idle();
        g_build_ok = false;
        g_built = Build{};
        g_check_block.reset();
        g_check_input.reset();
        g_check_bytes = 0;
        g_upscaled.reset();
        if (resized) {
            g_bridge.destroy();
        }
        if (regenerate) {
            g_gen.reset();
        }
    }
    // As many textures as leave the build that follows its memory.
    const std::size_t needed = build_bytes(expected, layout.width, layout.height, layout.format);
    const std::size_t leave = fitted ? 0U : needed;
    const bool added = virtual_window::extend(g_procs, builder, game, game_count, wanted, layout, textures, count, leave,
        shared ? virtual_window::Kind::shared : virtual_window::Kind::own);
    // No textures for want of memory: what all of them and the build need.
    if (!added && virtual_window::last_failure() == virtual_window::Failure::memory) {
        const std::uint32_t made = shared ? wanted - std::min(wanted, game_count - 1U) : wanted;
        note_short(virtual_window::bytes_for(layout, made) + needed);
    }
    if (fitted && added) {
        // The build's now, before the game takes it for something else.
        std::uint32_t why = 0;
        static_cast<void>(
            room_for(expected, policy::Extent{layout.width, layout.height}, layout.format, 0, 0, why));
    }
    const bool over_bar = game_heap::limit() != 0 && game_heap::refused() == protocol::memory_over_bar;
    if (!added && game_heap::limit() != 0) {
        game_heap::trim();
    }
    // Without them the window is the game's own, as with none asked for.
    g_shared_window = shared && added;
    g_bar_shared = by_bar && shared && added;
    g_window_short = !added && virtual_window::last_failure() == virtual_window::Failure::memory;
    g_window_over_bar = g_window_short && (over_bar || game_heap::maps_while_running());
    note_extension((added ? 6U : 5U) | ((added ? count : game_count) << 8U)
        | (static_cast<std::uint32_t>(virtual_window::last_failure()) << 16U));
    return added;
}

void configure(const NvnProcs& procs, const NvnChain& chain) noexcept {
    g_procs = procs;
    g_chain = chain;
    g_operation_mode = reinterpret_cast<OeQuery>(symbols::function("_ZN2nn2oe16GetOperationModeEv"));
    g_focus_state = reinterpret_cast<OeQuery>(symbols::function("_ZN2nn2oe20GetCurrentFocusStateEv"));
    mutexInit(&g_queue_lock);
    mutexInit(&g_state_lock);
    mutexInit(&g_pair_lock);
    condvarInit(&g_wake);
    condvarInit(&g_idle);
    g_configured = procs.complete() && chain.acquire != nullptr && chain.present != nullptr && chain.submit != nullptr
        && chain.fence_sync != nullptr && chain.sync_wait != nullptr && chain.set_interval != nullptr
        && chain.queue_flush != nullptr && chain.window_set_crop != nullptr
        // Nothing to build in a game that started with generation off: no
        // thread of the plugin's in it either.
        && (g_started_off || start_worker());
    if (!g_configured) {
        g_failure = "the game's NVN lacks a function the present path needs";
    }
    {
        const void* const pieces[] = {chain.acquire ? reinterpret_cast<const void*>(chain.acquire) : nullptr,
            chain.present ? reinterpret_cast<const void*>(chain.present) : nullptr,
            chain.submit ? reinterpret_cast<const void*>(chain.submit) : nullptr,
            chain.fence_sync ? reinterpret_cast<const void*>(chain.fence_sync) : nullptr,
            chain.sync_wait ? reinterpret_cast<const void*>(chain.sync_wait) : nullptr,
            chain.set_interval ? reinterpret_cast<const void*>(chain.set_interval) : nullptr, chain.queue_flush,
            chain.window_set_crop};
        std::uint32_t missing = procs.complete() ? 0U : 1U << 31;
        for (std::uint32_t index = 0; index < std::size(pieces); ++index) {
            if (pieces[index] == nullptr) {
                missing |= 1U << index;
            }
        }
        if (!g_thread_started && !g_started_off) {
            missing |= 1U << 30;
        }
        link::set(protocol::diag_missing_procs, missing);
        link::set(protocol::diag_configured, g_configured ? 1U : 2U);
    }
}

void on_swapchain(const instrument::SwapchainMap& map) noexcept {
    if (g_active) {
        deactivate();
    }
    wait_idle();
    // A new window: the game saw its queue through with the old one's
    // textures (and so with every copy of the runtime's into or out of them),
    // and may have made its queue again too: no fence on the old one.
    g_game_queue = nullptr;
    g_map = map;
    g_map_valid = map.complete() && map.uniform;
    {
        // In a window of the runtime's own the bridge has a capture, and the
        // antialiasing works there.
        const bool apart = virtual_window::owns(reinterpret_cast<const nvn::Window*>(map.window));
        const instrument::TextureRecord* const drawn = apart ? g_game_records.data() : map.textures.data();
        const std::uint32_t count = apart ? virtual_window::game_texture_count() : map.texture_count;
        g_drawn_maps = g_map_valid && (!apart || virtual_window::shared()) && can_map_all(drawn, count);
        g_drawn_unmapped.store(false, std::memory_order_relaxed);
        // For the dump, in the bits nothing else has: their flags, whether
        // their memory is known and whether they can be worked on.
        note_extension((g_extend_word & 0xFFFFFFU) | ((drawn[0].flags & 0x1FU) << 24U)
            | (drawn[0].pool_memory != 0 ? 1U << 29U : 0U) | (g_drawn_maps ? 1U << 30U : 0U));
        runtime_log::line("leaven_nx: the game's textures: flags %x, pool flags %x, %llu bytes each, memory %s: %s",
            static_cast<unsigned>(drawn[0].flags), static_cast<unsigned>(drawn[0].pool_flags),
            static_cast<unsigned long long>(drawn[0].storage_size), drawn[0].pool_memory != 0 ? "known" : "not known",
            g_drawn_maps ? "they can be worked on where they are" : "what works on them needs a copy");
    }
    g_ahead = Ahead{};
    link::count(protocol::diag_swapchain_maps);
    link::set(protocol::diag_map_valid, g_map_valid ? 1U : 2U);
    ++g_map_generation;
    g_crop_seen = false;
    g_game_crop = CropRect{0, 0, static_cast<std::int32_t>(map.textures[0].width),
        static_cast<std::int32_t>(map.textures[0].height)};
    // The interval the window was made with: a game may never set it again
    // (Animal Crossing: 2 from the start), and given 1 back when generation
    // stopped it ran at 43 to 46 fps instead of 30 (tester's report).
    if (map.present_interval >= 1 && map.present_interval <= 4) {
        g_game_interval = map.present_interval;
    }
    g_built = Build{};
    g_build_ok = false;
}

void on_crop(const nvn::Window* const window, const CropRect crop) noexcept {
    if (g_map.window != reinterpret_cast<std::uint64_t>(window)) {
        return;
    }
    // The pair of a frame of the last crop: before the window has the new one.
    // With the upscaler by itself the window never has it: each present says
    // what it shows (show_part).
    if (crop != g_game_crop && !(g_crop_owned && g_built.scale)) {
        settle();
        // Smoothed by itself, a frame goes out behind the game's back.
        if (works_alone(g_built) && in_flight() != 0 && armGetTls() == g_present_thread) {
            finish_frame();
            if (g_gpu.timed_out()) {
                abandon();
            }
        }
    }
    g_game_crop = crop;
    g_crop_seen = true;
}

bool owns_crop(const nvn::Window* const window) noexcept {
    return g_crop_owned && window == g_active_window;
}

bool on_interval(const nvn::Window* const window, const int interval) noexcept {
    if (g_map.window == reinterpret_cast<std::uint64_t>(window)) {
        g_game_interval = interval;
    }
    return g_active && window == g_active_window;
}

// Before a build: every command of the runtime's still on the game's queue
// done. Its copies read and write the bridge's pool, and their recorded
// commands live in the bridge's command memory, all of it freed at once
// when a build makes the bridge again. Mako turned off in Burnout Paradise
// (the real frame's own output dropped, two outputs to one, so the bridge
// was made again) freed it under copies still queued behind the game's
// frame and the window's releases: a GPU page fault, and the system closed
// the game (nn::oe's GPU error handler, on NxSystemThread), twice. A fence
// behind everything queued, waited for here on the present thread, which
// owns the queue then (as the acquire's fence does). Bounded: a wait that
// runs out gives generation up (Stall::sync), and recovered() waits for the
// fence before anything is built again.
[[nodiscard]] bool drain_game_queue() noexcept {
    if (g_game_queue == nullptr || !g_bridge.valid() || g_chain.fence_sync == nullptr) {
        return true;
    }
    let_go_of_syncs();
    nvn::Sync* const sync = g_bridge.sync(0);
    lock_queue();
    g_chain.fence_sync(g_game_queue, sync, 0, 0);
    flush(g_game_queue);
    unlock_queue();
    g_slot_fenced[0] = true;
    return gpu_wait(sync);
}

namespace {

enum class Fitted : std::uint8_t { ready, later, none };

// What the antialiasing and the upscaler by itself were refused for: a build,
// the copies' reach aside, in a window and with a memory bar. One for each of
// the two and one for both at once, which may be too much when either is not.
struct Refused {
    Build build{};
    std::uint64_t generation{};
    std::uint32_t memory_mb{};
    friend bool operator==(const Refused&, const Refused&) = default;
};
std::array<Refused, 4> g_refused{};
[[nodiscard]] Refused& refused_place(const Build& wanted) noexcept {
    return g_refused[(wanted.antialiasing != protocol::Antialiasing::off ? 1U : 0U) + (wanted.scale ? 2U : 0U)];
}
[[nodiscard]] Refused refused_key(Build wanted) noexcept {
    wanted.copy_width = 0;
    wanted.copy_height = 0;
    // The bar's own choice of height comes after.
    if (g_control.memory_mb != 0) {
        wanted.width = 0;
        wanted.height = 0;
    }
    return Refused{wanted, g_map_generation, g_control.memory_mb};
}
// Whether a build asks for one of the two and was refused it.
[[nodiscard]] bool refused(const Build& wanted) noexcept {
    return (wanted.antialiasing != protocol::Antialiasing::off || wanted.scale)
        && refused_place(wanted) == refused_key(wanted);
}
void note_refused(const Build& wanted) noexcept {
    refused_place(wanted) = refused_key(wanted);
}

// The generator's height within the memory bar, into wanted, chosen again
// when the bar, the window or a setting changes: the build there is goes
// first, what the pool has of the game's goes back to it, and the tallest
// that can be had is asked for. The bar moved to where the same generator
// comes out changes nothing.
// The antialiasing goes after it: never fewer lines for its sake, but no
// antialiasing when there is no memory for both (wanted without it, then).
[[nodiscard]] Fitted fit_to_bar(Build& wanted) noexcept {
    const policy::Extent window{g_map.textures[0].width, g_map.textures[0].height};
    const std::uint32_t format = g_map.textures[0].format;
    const std::uint32_t mb = g_control.memory_mb;
    Build asked = wanted;
    asked.copy_width = 0;
    asked.copy_height = 0;
    const Build plain = without_antialiasing(asked);
    const bool smooth = asked.antialiasing != protocol::Antialiasing::off;
    // The antialiasing alone changed: the build there is stays, and what it
    // adds, a little or nothing, goes beside it. A shared window's bridge is
    // another with it, and so is one without a capture.
    if (g_fit.valid && g_fit.generation == g_map_generation && g_fit.memory_mb == mb && g_fit.lines != 0
        && !g_shared_window && !straight_from_drawn(plain) && g_build_ok && g_fit.asked != asked
        && without_antialiasing(g_fit.asked) == plain) {
        mutexLock(&g_state_lock);
        const bool building = g_build_pending;
        mutexUnlock(&g_state_lock);
        if (building) {
            return Fitted::later;
        }
        std::uint32_t why = 0;
        g_fit.asked = asked;
        g_fit.antialiased = smooth && room_for(at_height(asked, window, g_fit.lines), window, format, 0, 0, why);
    }
    const bool same = g_fit.valid && g_fit.generation == g_map_generation && g_fit.asked == asked;
    if (same && g_fit.memory_mb != mb && g_build_ok && g_fit.lines != 0
        && (!smooth || g_fit.antialiased || mb < g_fit.memory_mb)
        && g_fit.best(game_heap::limit()) == g_fit.lines && pool_used() <= game_heap::limit()) {
        g_fit.memory_mb = mb;
    }
    if (!same || g_fit.memory_mb != mb) {
        mutexLock(&g_state_lock);
        const bool building = g_build_pending;
        mutexUnlock(&g_state_lock);
        if (building) {
            return Fitted::later;
        }
        if (g_active) {
            deactivate();
        }
        finish_frame();
        if (!drain_game_queue()) {
            return Fitted::later;
        }
        release_build();
        // Lowered: the game gets what is over it back. Else what the pool has
        // stays (the window's making asked for this build's memory too), and
        // goes back only when it does not serve.
        if (game_heap::pool_bytes() > game_heap::limit()) {
            game_heap::trim();
        }
        g_fit = Fit{};
        g_fit.valid = true;
        g_fit.generation = g_map_generation;
        g_fit.memory_mb = mb;
        g_fit.asked = asked;
        g_fit.base = pool_used();
        for (std::uint32_t lines = asked.height; lines != 0 && g_fit.count < Fit::most;
             lines = policy::lower_height(lines)) {
            const Build build = at_height(plain, window, lines);
            g_fit.heights[g_fit.count] = lines;
            g_fit.bytes[g_fit.count++] = build_bytes(build, window.width, window.height, format);
            if (g_fit.lines != 0) {
                continue;
            }
            bool room = room_for(build, window, format, 0, 0, g_fit.why);
            if (!room && g_fit.why != protocol::memory_over_bar) {
                // In pieces too small for it, maybe: once more with none.
                game_heap::trim();
                room = room_for(build, window, format, 0, 0, g_fit.why);
            }
            if (room) {
                g_fit.lines = lines;
            }
        }
        if (g_fit.lines == 0) {
            game_heap::trim();
        } else if (smooth) {
            std::uint32_t why = 0;
            g_fit.antialiased = room_for(at_height(asked, window, g_fit.lines), window, format, 0, 0, why);
            // What was set ready for both goes to the generator's alone.
            if (!g_fit.antialiased && !room_for(at_height(plain, window, g_fit.lines), window, format, 0, 0, why)) {
                game_heap::trim();
                static_cast<void>(room_for(at_height(plain, window, g_fit.lines), window, format, 0, 0, why));
            }
        }
        g_build_failed_once = false;
        note_sizes(plain, window, format, g_fit.lines, g_fit.why);
        if (g_fit.lines == 0) {
            link::count(protocol::diag_heap_short);
            static std::array<char, protocol::message_capacity> message{};
            // Never what the bar has already: the pool may be in pieces that
            // lose a little.
            const std::size_t least = std::max(g_fit.base + (g_fit.count != 0 ? g_fit.bytes[g_fit.count - 1U] : 0U),
                g_fit.why == protocol::memory_over_bar ? (std::size_t{mb} + 1U) << 20U : std::size_t{0});
            std::snprintf(message.data(), message.size(),
                g_fit.why == protocol::memory_over_bar ? "the memory bar is too low: %u MB at least"
                    : g_fit.why == protocol::memory_not_asked && !game_heap::takes_startup_block()
                    ? "this game gives no memory once it runs: set %u MB aside for its next start"
                    : "the game cannot spare the %u MB the generator needs",
                static_cast<unsigned>((least + (1U << 20U) - 1U) >> 20U));
            g_failure = message.data();
        }
    }
    if (g_fit.lines == 0) {
        return Fitted::none;
    }
    wanted = at_height(wanted, window, g_fit.lines);
    if (smooth && !g_fit.antialiased) {
        wanted = without_antialiasing(wanted);
    }
    return Fitted::ready;
}

} // namespace

bool planned(const nvn::Window* const window) noexcept {
    // What follows changes what a generation reads.
    static_cast<void>(take_start(false));
    if (g_abandoned.load(std::memory_order_relaxed)) {
        if (g_active) {
            deactivate();
        }
        if (!recovered()) {
            if (++g_frames % status_period == 0) {
                publish(GenerationMode::off, g_wanted_build, false);
            }
            return false;
        }
    }
    link::count(protocol::diag_planned_calls);
    if (!g_configured || !g_map_valid || g_map.window != reinterpret_cast<std::uint64_t>(window)) {
        link::count(!g_configured ? protocol::diag_planned_unconfigured
                : !g_map_valid    ? protocol::diag_planned_no_map
                                  : protocol::diag_planned_other_window);
        // Still say why to the overlay, now and then.
        static std::uint32_t turned_away = 0;
        if (turned_away++ % 60 == 0) {
            // Turned on from the overlay since: a restart is what it needs,
            // whatever became of the window.
            read_control();
            if (g_started_ungenerated && g_control.enabled != 0) {
                g_failure = failure_off_at_start;
            } else if (g_configured && !g_map_valid) {
                g_failure = "the game's window was not seen being created";
            }
            publish(GenerationMode::off, Build{}, false);
        }
        return false;
    }
    read_control();
    const std::uint64_t now = now_ns();
    const bool docked = docked_now();
    const bool dock_changed = docked != g_docked;
    g_docked = docked;
    // The display switches over for a moment after docking; a refresh set
    // meanwhile went to the console's own screen. Frames wait for it.
    static std::uint64_t dock_since = 0;
    if (dock_changed || dock_since == 0) {
        dock_since = now;
    }
    const bool dock_settling = docked && now - dock_since < 3'000'000'000ULL;
    // No refresh setting of our own: Auto stays at 60 Hz; a mode over 60
    // chosen by hand in the dock needs the display set over 60 with
    // FPSLocker's overclock wizard.
    // The display's refresh as it is (NX-FPS reads it; 120 Hz in the dock
    // only after FPSLocker's wizard), never set from here.
    std::uint32_t refresh = 60U;
    if (docked) {
        const std::uint32_t current = limiter::current_refresh();
        refresh = current >= 40U && current <= 240U ? current : 60U;
    }
    g_refresh_ns = 1'000'000'000ULL / refresh;

    GenerationMode mode = GenerationMode::off;
    if (g_started_ungenerated && g_control.enabled != 0) {
        g_failure = failure_off_at_start;
    }
    const bool may_run = g_control.emergency_bypass == 0 && in_focus();
    if (generation_on() && may_run) {
        // One mode, x2, whatever the profile or the control says and
        // whatever the display is set to: base 60 where it shows 120, base
        // 30 below, and a game under 60 is paced as 30.
        mode = policy::x2_for(docked, refresh);
    }
    // Every frame needs a window texture of its own besides the real one
    // being held and the one on screen.
    std::uint32_t generated = policy::generated_frames(mode);
    const std::uint32_t textures = g_map.texture_count;
    // One on screen, one the game draws into, one the frames take turns in.
    if (textures < 3) {
        generated = 0;
        if (mode != GenerationMode::off) {
            g_failure = !g_window_short ? "too few window textures"
                : g_window_over_bar ? "no memory for the window: raise the memory bar, save and restart the game"
                                    : window_needs_aside();
        }
    }
    if (generated == 0) {
        mode = GenerationMode::off;
    }

    const protocol::UpscaleSettings& upscale_settings = docked ? g_control.upscale_docked : g_control.upscale_handheld;
    const bool upscale = generation_on() && game_cropped() && upscale_settings.mode != protocol::UpscaleMode::off;
    // The antialiasing needs neither: by itself it runs whatever generation
    // does, but in a game that started with everything off.
    const protocol::Antialiasing smoothing = g_control.antialiasing;
    const bool can_smooth = NvnBridge::antialiased_format(g_map.textures[0].format);
    const bool alone = mode == GenerationMode::off && !upscale;
    // Nor does the upscaler: by itself once the game has drawn into less of
    // this window than the screen shows, and from then on, as one with a
    // dynamic resolution fills it now and then.
    static std::uint64_t enlarged_generation = ~std::uint64_t{0};
    const bool scaling = alone && upscale_settings.mode != protocol::UpscaleMode::off;
    if (scaling && enlarges(g_game_crop, docked)) {
        enlarged_generation = g_map_generation;
    }
    const bool scale = scaling && can_smooth && enlarged_generation == g_map_generation;
    // Turned off in a window made for it (to_carry).
    const bool carried = alone && !scale && g_started_ungenerated && !g_started_off
        && smoothing == protocol::Antialiasing::off
        && virtual_window::owns(reinterpret_cast<const nvn::Window*>(g_map.window));
    const protocol::Antialiasing to_build = carried ? to_carry() : smoothing;
    g_left_out = can_smooth ? 0U
        : (smoothing != protocol::Antialiasing::off ? protocol::status_antialiasing_no_format : 0U)
            | (scaling && enlarged_generation == g_map_generation ? protocol::status_upscale_no_format : 0U);

    // A change of dock, of mode or of focus drains first.
    if (g_active && (dock_changed || mode != g_mode || !in_focus())) {
        deactivate();
    }
    g_mode = mode;
    if (alone
        && (g_started_off || !may_run || !can_smooth || (to_build == protocol::Antialiasing::off && !scale))) {
        if (g_active) {
            deactivate();
        }
        if (++g_frames % status_period == 0) {
            publish(mode, Build{}, false);
        }
        return false;
    }

    Build wanted;
    wanted.generate = mode != GenerationMode::off;
    wanted.upscale = upscale;
    wanted.mako_direct = wanted.upscale && !wanted.generate && has(g_control.optimizations, protocol::opt_mako_direct);
    bool straight = false;  // straight_from_drawn, with the antialiasing asked for
    if (wanted.generate) {
        const std::uint32_t max_height = policy::generator_max_height(
            docked, g_control.height_docked, g_control.height_handheld, g_control.max_height);
        // The generator's size from the window, not from the crop, so a
        // dynamic resolution does not rebuild it (the input is drawn to it).
        const policy::Extent source{g_map.textures[0].width, g_map.textures[0].height};
        const policy::Extent extent = policy::generator_extent(source, max_height);
        wanted.width = extent.width;
        wanted.height = extent.height;
        wanted.generated = generated;
        wanted.flow = g_control.flow_denominator;
        wanted.performance = g_control.preset == protocol::QualityPreset::performance;
        wanted.base_level = has(g_control.optimizations, protocol::opt_sampler_base_level);
        wanted.light = light_wanted();
        wanted.agree = wanted.light && has(g_control.optimizations, protocol::opt_agree);
        wanted.compute_wait = has(g_control.optimizations, protocol::opt_compute_wait);
        wanted.one_frame = one_frame_wanted(
            virtual_window::owns(reinterpret_cast<const nvn::Window*>(g_map.window)) && !virtual_window::shared());
        wanted.two_frames = !wanted.one_frame && has(g_control.optimizations, protocol::opt_two_frames);
        // A game that drew into less than its window, without Mako, may do
        // so again: this window keeps the output the draw needs, rather than
        // make the bridge again each time the resolution changes. A shared
        // window needs none: its copies follow the crop (submit_frame), and
        // there would be no memory for it (Splatoon 2 in handheld mode, the
        // same 1080p window showing 720p of it).
        static std::uint64_t cropped_generation = ~std::uint64_t{0};
        if (!wanted.upscale && game_cropped()) {
            cropped_generation = g_map_generation;
        }
        // Nor does a window whose frames come straight from the game's
        // textures: each one's copies are its own.
        wanted.few_copies = !g_shared_window
            && virtual_window::owns(reinterpret_cast<const nvn::Window*>(g_map.window))
            && few_copies_for(wanted.one_frame, virtual_window::game_texture_count(), upscale_settings);
        straight = straight_from_drawn(wanted) && smoothing == protocol::Antialiasing::off;
        wanted.scale_once = has(g_control.optimizations, protocol::opt_scale_once)
            && (wanted.upscale || g_shared_window || straight || cropped_generation != g_map_generation);
    }
    // A smaller crop needs no build: it is drawn from what the copies bring
    // (games with a dynamic resolution change it often). One past their
    // reach does, or its far edges would never be copied again.
    // Those that follow the crop frame by frame are not the build's.
    const bool follow = g_shared_window
        || (straight && from_drawn(wanted, g_map.textures[0].width, g_map.textures[0].height, g_map.textures[0].format));
    wanted.copy_width = follow ? g_map.textures[0].width
                               : copy_extent(g_game_crop.x, g_game_crop.width, g_map.textures[0].width);
    wanted.copy_height = follow ? g_map.textures[0].height
                                : copy_extent(g_game_crop.y, g_game_crop.height, g_map.textures[0].height);
    if (g_bridge_generation == g_map_generation) {
        wanted.copy_width = std::max(wanted.copy_width, g_built.copy_width);
        wanted.copy_height = std::max(wanted.copy_height, g_built.copy_height);
    }
    if (can_smooth) {
        wanted.antialiasing = to_build;
        wanted.scale = scale;
        wanted.mapped = (to_build != protocol::Antialiasing::off || scale) && g_drawn_maps
            && !g_drawn_unmapped.load(std::memory_order_acquire);
    }
    // Refused already for these settings and this window: not asked again. Of
    // the two, the antialiasing stays when only one fits.
    if (g_alone_short.exchange(false, std::memory_order_acquire)) {
        mutexLock(&g_state_lock);
        note_refused(g_wanted_build);
        mutexUnlock(&g_state_lock);
    }
    if (refused(wanted)) {
        const Build smoothed = without_upscaler(wanted);
        const Build larger = without_antialiasing(wanted);
        if (wanted.scale && smoothed.antialiasing != protocol::Antialiasing::off && !refused(smoothed)) {
            wanted = smoothed;
        } else if (larger.scale && !refused(larger)) {
            wanted = larger;
        } else {
            wanted = without_upscaler(larger);
        }
    }
    if (wanted.generate && g_control.memory_mb != 0) {
        if (fit_to_bar(wanted) != Fitted::ready) {
            if (++g_frames % status_period == 0) {
                publish(GenerationMode::off, wanted, false);
            }
            return false;
        }
    } else {
        g_fit.valid = false;
    }
    if (can_smooth && (wanted.antialiasing != to_build || wanted.scale != scale)) {
        // Turned on in a game that made its textures compressed: at its next
        // start it makes them so no more (plain_textures), and no copy of the
        // frame is needed.
        const bool apart = virtual_window::owns(reinterpret_cast<const nvn::Window*>(g_map.window));
        const bool next_start = !g_drawn_maps && (!apart || virtual_window::shared())
            && can_map_all(apart ? g_game_records.data() : g_map.textures.data(),
                apart ? virtual_window::game_texture_count() : g_map.texture_count, texture_compressible);
        if (wanted.antialiasing != to_build && !carried) {
            g_left_out |= next_start ? protocol::status_antialiasing_off_at_start : protocol::status_antialiasing_no_memory;
        }
        if (wanted.scale != scale) {
            g_left_out |= next_start ? protocol::status_upscale_off_at_start : protocol::status_upscale_no_memory;
        }
        // It was all there was to do: the game's own frames, and the memory
        // back to the pool.
        if (alone && !works_alone(wanted)) {
            if (g_active) {
                deactivate();
            }
            mutexLock(&g_state_lock);
            const bool building = g_build_pending;
            mutexUnlock(&g_state_lock);
            if (!building && g_bridge.valid()) {
                finish_frame();
                if (drain_game_queue()) {
                    release_build();
                    game_heap::trim();
                }
            }
            if (++g_frames % status_period == 0) {
                publish(GenerationMode::off, wanted, false);
            }
            return false;
        }
    }
    const bool rebuild = wanted != g_built || g_bridge_generation != g_map_generation;
    // A build that failed is not tried again for the same settings and the
    // same window: the game runs on without generation until the overlay
    // changes something (or the swapchain is rebuilt). No retries, so no
    // hitches.
    static Build failed_build{};
    static std::uint64_t failed_generation = ~std::uint64_t{0};
    if (rebuild && !g_build_ok && g_build_failed_once && wanted == failed_build
        && g_map_generation == failed_generation) {
        if (++g_frames % status_period == 0) {
            publish(GenerationMode::off, wanted, false);
        }
        return false;
    }
    if (rebuild) {
        failed_build = wanted;
        failed_generation = g_map_generation;
        g_build_failed_once = false;
        mutexLock(&g_state_lock);
        const bool building = g_build_pending;
        mutexUnlock(&g_state_lock);
        if (!building) {
            if (g_active) {
                deactivate();
            }
            // A setting changed while the game's video has the channel: no
            // build without it, and no frame runs that would take it back
            // (submit_frame_body) before there is one. Taken back here, or
            // generation never came again in that run.
            if (lend_channel(false) != 0) {
                if (++g_frames % status_period == 0) {
                    publish(GenerationMode::off, wanted, false);
                }
                return false;
            }
            // The generator there is goes first when the pool has no room for
            // both: docked and handheld have heights of their own, and a game
            // with no memory to spare would stop generating on going to the
            // dock for want of what the old one still held.
            if (g_gen
                && !generator_serves(wanted, history_outside(wanted, g_map.textures[0].width,
                                                 g_map.textures[0].height, g_map.textures[0].format))
                && game_heap::usable_bytes() < build_bytes(wanted, g_map.textures[0].width, g_map.textures[0].height,
                       g_map.textures[0].format)) {
                finish_frame();
                if (!drain_game_queue()) {
                    if (++g_frames % status_period == 0) {
                        publish(GenerationMode::off, wanted, false);
                    }
                    return false;
                }
                release_build();
            }
            // The worker cannot take the game's memory itself: the present
            // thread sets enough aside first. reserve() takes nothing when
            // the pool already has it free.
            make_room_for_two(
                wanted, g_map.textures[0].width, g_map.textures[0].height, g_map.textures[0].format);
            const bool enough
                = game_heap::reserve(build_bytes(wanted, g_map.textures[0].width, g_map.textures[0].height,
                    g_map.textures[0].format));
            link::set(protocol::diag_heap_bytes, static_cast<std::uint32_t>(game_heap::pool_bytes() >> 10));
            if (!enough && (wanted.antialiasing != protocol::Antialiasing::off || wanted.scale)) {
                if (alone) {
                    link::count(protocol::diag_heap_short);
                    note_short(build_bytes(wanted, g_map.textures[0].width, g_map.textures[0].height,
                        g_map.textures[0].format));
                }
                // Without it, at the next present.
                note_refused(wanted);
                return false;
            }
            if (!enough) {
                // deko3d aborts the process when an allocation fails: no
                // build without the memory it needs.
                link::count(protocol::diag_heap_short);
                note_short(build_bytes(wanted, g_map.textures[0].width, g_map.textures[0].height,
                    g_map.textures[0].format));
                note_sizes(wanted, policy::Extent{g_map.textures[0].width, g_map.textures[0].height},
                    g_map.textures[0].format, 0, game_heap::refused());
                g_failure = "not enough memory for generation: move the overlay's memory bar";
                g_build_failed_once = true;
                if (++g_frames % status_period == 0) {
                    publish(GenerationMode::off, wanted, false);
                }
                return false;
            }
            finish_frame();
            // The build may make the bridge again: the game's queue done with
            // the old one first.
            if (!drain_game_queue()) {
                if (++g_frames % status_period == 0) {
                    publish(GenerationMode::off, wanted, false);
                }
                return false;
            }
            request_build(wanted);
        }
        if (++g_frames % status_period == 0) {
            publish(GenerationMode::off, wanted, false);
        }
        return false;
    }
    if (!g_build_ok) {
        if (++g_frames % status_period == 0) {
            publish(GenerationMode::off, wanted, false);
        }
        return false;
    }

    if (!g_active && dock_settling) {
        return false;
    }
    // The real frames doubled, whatever their rate (50 real: 100 shown). The
    // two presents of a frame go out back to back (NX-FPS saw them 0.3 ms
    // apart), so the generated frame stays on screen exactly its own
    // interval: about half the real frames' interval as the game lives it,
    // the runtime's waits in it. Taken from the game's own work alone, 10
    // real fps (0100A3D008C5C000, the runtime waiting on the GPU) were seen
    // as 30: the generated frame showed 16 ms of every 98. The real frame
    // after it gets the least FPSLocker's lock leaves (1 without one); no
    // pair is longer than the period (3 % to spare), so the pace never slows
    // the game. Mako alone keeps one interval for the game's frames, from
    // its own work (a game held by the display is not taken for a slow
    // one). A new pace holds a second first.
    {
        int generated = 1;
        int real = 1;
        int by_itself = 1;
        if (mode != GenerationMode::off) {
            const policy::X2Pace pace = policy::x2_pace(
                static_cast<std::uint64_t>(g_own_pacing.average_ns()), refresh, limiter::fps_lock(docked));
            generated = static_cast<int>(pace.generated);
            real = static_cast<int>(pace.real);
            // A real frame without its generated one (warming, late) keeps
            // the pair's time.
            by_itself = std::min(generated + real, 4);
        } else if (!upscale) {
            // The antialiasing or the upscaler alone: the game's own (pace_present).
            generated = real = by_itself = std::clamp(g_game_interval, 1, 4);
        } else {
            const std::uint32_t potential = g_auto.fps_milli() != 0 ? g_auto.fps_milli() : g_real_milli;
            if (potential != 0) {
                const std::uint64_t ratio_milli
                    = std::uint64_t{refresh} * 1'000'000ULL * 103ULL / 100ULL / std::uint64_t{potential};
                generated = static_cast<int>(std::clamp<std::uint64_t>(ratio_milli / 1000ULL, 1ULL, 4ULL));
            }
            real = generated;
            by_itself = generated;
        }
        const auto packed = [](const int a, const int b, const int c) noexcept {
            return static_cast<std::uint32_t>(a) | (static_cast<std::uint32_t>(b) << 4U)
                | (static_cast<std::uint32_t>(c) << 8U);
        };
        const std::uint32_t wanted = packed(generated, real, by_itself);
        static std::uint32_t candidate = 0;
        static std::uint64_t since = 0;
        bool take = !g_active;
        if (wanted == packed(g_pace_generated, g_pace_real, g_pace_alone)) {
            candidate = 0;
        } else if (wanted != candidate) {
            candidate = wanted;
            since = now;
        } else if (now - since >= 1'000'000'000ULL) {
            take = true;
        }
        if (take) {
            g_pace_generated = generated;
            g_pace_real = real;
            g_pace_alone = by_itself;
            candidate = 0;
        }
    }
    if (!g_active) {
        g_active_window = const_cast<nvn::Window*>(window);
        if (!alone) {
            set_pace(g_active_window, g_pace_alone);
            g_applied_interval = g_pace_alone;
        }
        if (upscale) {
            set_crop(g_active_window,
                CropRect{0, 0, static_cast<std::int32_t>(g_map.textures[0].width),
                    static_cast<std::int32_t>(g_map.textures[0].height)});
            g_crop_owned = true;
        } else if (wanted.scale) {
            // The window has the game's until a present shows more.
            g_crop_owned = true;
            g_shown_part = CropRect{-1, -1, -1, -1};
        }
        // FPSLocker's lock is the user's, as FPSLocker sets it: the runtime
        // does not write it.
        g_active = true;
    }
    if (++g_frames % status_period == 0) {
        publish(mode, wanted, upscale || g_enlarged.load(std::memory_order_relaxed));
    }
    return true;
}

bool active() noexcept {
    return g_active;
}

void submit_frame_body(nvn::Queue* queue, nvn::Window* window, int texture) noexcept;

namespace {

void note_arrival() noexcept;

// The timing's window (diag_t_*): averages per real frame, published every
// two seconds of generation. A gap over a quarter of a second (a pause, a
// loading screen) starts it again.
void time_frame(const std::uint64_t now, const std::uint64_t period, const std::uint64_t held) noexcept {
    const auto reset = [now]() noexcept {
        g_timing_start = now;
        g_timing_frames = 0;
        for (std::atomic<std::uint64_t>* sum : {&g_timing.period, &g_timing.period_max, &g_timing.held,
                 &g_timing.held_max, &g_timing.capture_wait, &g_timing.gen_wait, &g_timing.presents,
                 &g_timing.acquires, &g_timing.game_wait_present, &g_timing.game_wait_other, &g_timing.finish,
                 &g_timing.lock, &g_timing.submit_hooks, &g_timing.acquire_hooks, &g_timing.capture_latency,
                 &g_timing.gen_latency, &g_timing.release_held, &g_timing.release_lead, &g_timing.screen,
                 &g_timing.screen_max, &g_timing.to_done}) {
            sum->store(0, std::memory_order_relaxed);
        }
        for (std::atomic<std::uint32_t>* count : {&g_timing.game_calls_present, &g_timing.game_calls_other,
                 &g_timing.capture_seen, &g_timing.gen_seen, &g_timing.heads[0], &g_timing.heads[1],
                 &g_timing.heads[2], &g_timing.captures[0], &g_timing.captures[1], &g_timing.captures[2],
                 &g_timing.polls, &g_timing.moved, &g_timing.release_frames, &g_timing.release_pairs,
                 &g_timing.intervals[0], &g_timing.intervals[1], &g_timing.intervals[2], &g_timing.intervals[3],
                 &g_timing.screens, &g_timing.to_done_seen}) {
            count->store(0, std::memory_order_relaxed);
        }
    };
    if (g_timing_start == 0 || period > 250'000'000ULL) {
        reset();
        return;
    }
    ++g_timing_frames;
    add(g_timing.period, period);
    keep_max(g_timing.period_max, period);
    add(g_timing.held, held);
    keep_max(g_timing.held_max, held);
    note_arrival();
    if (now - g_timing_start < timing_window_ns) {
        return;
    }
    const std::uint64_t frames = g_timing_frames;
    const auto half = [](const std::uint64_t value) noexcept {
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(value, 0xFFFFU));
    };
    const auto pair = [&half](const std::uint64_t low, const std::uint64_t high) noexcept {
        return half(low) | (half(high) << 16U);
    };
    // Per real frame, in us.
    const auto us = [frames](const std::atomic<std::uint64_t>& sum) noexcept {
        return sum.load(std::memory_order_relaxed) / frames / 1000U;
    };
    const auto most = [](const std::atomic<std::uint64_t>& value) noexcept {
        return value.load(std::memory_order_relaxed) / 1000U;
    };
    // Per real frame, x10.
    const auto tenths = [frames](const std::atomic<std::uint32_t>& count) noexcept {
        return std::uint64_t{count.load(std::memory_order_relaxed)} * 10U / frames;
    };
    const auto mean = [](const std::atomic<std::uint64_t>& sum, const std::atomic<std::uint32_t>& count) noexcept {
        const std::uint32_t seen = count.load(std::memory_order_relaxed);
        return seen != 0 ? sum.load(std::memory_order_relaxed) / seen / 1000U : 0U;
    };
    const auto ten_bits = [](const std::atomic<std::uint32_t>& count) noexcept {
        return std::min(count.load(std::memory_order_relaxed), 1023U);
    };
    link::set(protocol::diag_t_frames, pair(frames, (now - g_timing_start) / 1'000'000U));
    link::set(protocol::diag_t_period, pair(us(g_timing.period), most(g_timing.period_max)));
    link::set(protocol::diag_t_held, pair(us(g_timing.held), most(g_timing.held_max)));
    link::set(protocol::diag_t_waits, pair(us(g_timing.capture_wait), us(g_timing.gen_wait)));
    link::set(protocol::diag_t_presents, pair(us(g_timing.presents), us(g_timing.acquires)));
    link::set(protocol::diag_t_game_waits, pair(us(g_timing.game_wait_present), us(g_timing.game_wait_other)));
    link::set(protocol::diag_t_game_wait_calls,
        pair(tenths(g_timing.game_calls_present), tenths(g_timing.game_calls_other)));
    link::set(protocol::diag_t_finish, pair(us(g_timing.finish), us(g_timing.lock)));
    link::set(protocol::diag_t_hooks, pair(us(g_timing.submit_hooks), us(g_timing.acquire_hooks)));
    link::set(protocol::diag_t_latency,
        pair(mean(g_timing.capture_latency, g_timing.capture_seen), mean(g_timing.gen_latency, g_timing.gen_seen)));
    link::set(protocol::diag_t_heads, ten_bits(g_timing.heads[0]) | (ten_bits(g_timing.heads[1]) << 10U)
            | (ten_bits(g_timing.heads[2]) << 20U));
    link::set(protocol::diag_t_captures, ten_bits(g_timing.captures[0]) | (ten_bits(g_timing.captures[1]) << 10U)
            | (ten_bits(g_timing.captures[2]) << 20U));
    link::set(protocol::diag_t_polls, pair(tenths(g_timing.polls), tenths(g_timing.moved)));
    link::set(protocol::diag_t_layout, g_layout_word | (g_start_hold.holding() ? protocol::layout_held : 0U)
            | (g_started_early ? protocol::layout_early : 0U)
            | (g_sends_first.taken() && virtual_window::shared() ? protocol::layout_sends_first : 0U)
            | (g_started_apart.load(std::memory_order_relaxed) ? protocol::layout_started_apart : 0U));
    {
        // The steady pace: the steps on screen against the game's (RMS, us),
        // the delay it holds for (100 us), whether it held; pairs in time and late.
        const policy::SteadyPace::Steps steps = g_steady.take_steps();
        const auto rms = steps.count != 0
            ? static_cast<std::uint32_t>(std::sqrt(static_cast<double>(steps.squares) / steps.count))
            : 0U;
        const auto delay = static_cast<std::uint32_t>(std::min<std::uint64_t>(g_steady.delay_quantile() / 100'000U, 0x7FFFU));
        link::set(protocol::diag_t_steady,
            std::min(rms, 0xFFFFU) | (delay << 16U) | (g_steady_holding ? 0x8000'0000U : 0U));
        link::set(protocol::diag_t_steady_pairs, pair(steps.early, steps.late));
    }
    {
        // Low latency: how long before its refresh a pair was presented and
        // the game's present held for it a frame (100 us), finishing,
        // holding; the game's frames from its present coming back, in
        // refreshes; its present to its real frame on screen (100 us);
        // holding with the frames in flight, its present back to the next
        // capture done and what finishing that frame would leave (100 us).
        const auto tenth_ms = [](const std::uint64_t ns) noexcept { return ns / 100'000U; };
        const std::uint32_t pairs = g_timing.release_pairs.load(std::memory_order_relaxed);
        const std::uint32_t ran = g_timing.release_frames.load(std::memory_order_relaxed);
        const std::uint64_t lead = pairs != 0 ? tenth_ms(g_timing.release_lead.load(std::memory_order_relaxed) / pairs) : 0;
        const std::uint64_t hold = ran != 0 ? tenth_ms(g_timing.release_held.load(std::memory_order_relaxed) / ran) : 0;
        link::set(protocol::diag_t_release, half(lead) | (static_cast<std::uint32_t>(std::min<std::uint64_t>(hold, 0x3FFFU)) << 16U)
                | (g_release.finishing() ? 1U << 30U : 0U) | (g_release.holding() ? 1U << 31U : 0U));
        const auto byte = [](const std::atomic<std::uint32_t>& count) noexcept {
            return std::min(count.load(std::memory_order_relaxed), 255U);
        };
        link::set(protocol::diag_t_intervals, byte(g_timing.intervals[0]) | (byte(g_timing.intervals[1]) << 8U)
                | (byte(g_timing.intervals[2]) << 16U) | (byte(g_timing.intervals[3]) << 24U));
        const std::uint32_t screens = g_timing.screens.load(std::memory_order_relaxed);
        link::set(protocol::diag_t_screen,
            pair(screens != 0 ? tenth_ms(g_timing.screen.load(std::memory_order_relaxed) / screens) : 0,
                tenth_ms(g_timing.screen_max.load(std::memory_order_relaxed))));
        const std::uint32_t seen = g_timing.to_done_seen.load(std::memory_order_relaxed);
        const auto left = static_cast<std::int16_t>(std::clamp<std::int64_t>(g_release.finish_lead() / 100'000, -32768, 32767));
        link::set(protocol::diag_t_finishing,
            half(seen != 0 ? tenth_ms(g_timing.to_done.load(std::memory_order_relaxed) / seen) : 0)
                | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(left)) << 16U));
    }
    reset();
}

// What the present finds of the frame before: shown already, its
// generation on the GPU, generated and not shown; or captured only, its
// copy done or not.
void note_arrival() noexcept {
    if (!g_pending_valid) {
        bump(g_timing.heads[0]);
    } else if (g_pending.phase == Phase::generating) {
        bump(g_gpu.current_done() ? g_timing.heads[2] : g_timing.heads[1]);
    } else {
        const int state = g_chain.sync_wait(g_bridge.sync(g_pending.capture), 0);
        bump(state == 0 || state == 1 ? g_timing.captures[0] : g_timing.captures[1]);
    }
}

// Low latency (ControlBlock::low_latency): under 30 real with the window's
// queue holding the pairs, the game's present comes back when the pair it
// presented goes on screen (policy::SteadyRelease): its next frame starts on
// the display's grid, the same refresh every time. With the frames in
// flight, the capture this present made is watched until then: the pair's
// copies went to the game's queue ahead of it (in time for their refresh or
// not), and how long the frame would take to finish in its own present.
void hold_release() noexcept {
    const std::uint64_t now = now_ns();
    const bool ran = g_captured_now;
    g_captured_now = false;
    const bool pair_before = g_pair_before_capture;
    g_pair_before_capture = false;
    const bool on = ran && g_active && g_control.low_latency != 0 && g_steady_low;
    if (!on) {
        g_release.reset();
    }
    std::uint64_t release = on ? g_release.release_at(now) : 0;
    if (on && pair_before && g_release.holding() && !g_release.finishing()) {
        const std::uint64_t until = std::max(release, now);
        stage(22);
        const int state = g_chain.sync_wait(g_bridge.sync(g_capture_slot), until - now);
        const std::uint64_t seen = now_ns();
        const bool done = state == 0 || state == 1;
        if (done && g_last_back_ns != 0 && seen > g_last_back_ns) {
            add(g_timing.to_done, seen - g_last_back_ns);
            bump(g_timing.to_done_seen);
        }
        g_release.note_capture(
            done ? seen : 0, seen, std::uint64_t{g_gen_time_us.load(std::memory_order_relaxed)} * 1000U);
        if (!g_release.holding()) {
            release = 0;
        }
    }
    if (release != 0) {
        const std::uint64_t at = now_ns();
        if (release > at) {
            stage(23);
            svcSleepThread(static_cast<s64>(release - at));
            // For the display, not the game: left in the game's own period,
            // this hold kept x2_pace at the rate it was itself making
            // (g_own_pacing). The wait for the capture above stays in it.
            g_display_held_ns += now_ns() - at;
        }
    }
    const std::uint64_t back = now_ns();
    if (ran) {
        add(g_timing.release_held, back - now);
        bump(g_timing.release_frames);
        if (g_last_back_ns != 0 && back > g_last_back_ns && g_refresh_ns != 0) {
            // From the last time, in refreshes: under 1.5, about 2, 3, 4 and more.
            const std::uint64_t halves = (back - g_last_back_ns) * 2U / g_refresh_ns;
            const std::uint64_t bucket = halves < 3U ? 0U : std::min<std::uint64_t>((halves - 1U) / 2U, 3U);
            bump(g_timing.intervals[static_cast<std::size_t>(bucket)]);
        }
    }
    g_last_back_ns = back;
    g_release.released(back);
    g_release_holding.store(g_release.holding(), std::memory_order_relaxed);
}

} // namespace

void submit_frame(nvn::Queue* const queue, nvn::Window* const window, const int texture) noexcept {
    const std::uint64_t begin = now_ns();
    static std::uint64_t last = 0;
    if (last != 0 && (g_built.generate || works_alone(g_built))) {
        if (begin - last > 40'000'000ULL) {
            link::count(protocol::diag_long_reals);
            if (g_hook_ns > 8'000'000ULL) {
                link::count(protocol::diag_long_reals_ours);
            }
        }
        static std::uint32_t worst = 0;
        static std::uint64_t start = 0;
        max_per_second(protocol::diag_hook_max_us, worst, start, static_cast<std::uint32_t>(g_hook_ns / 1000U));
        time_frame(begin, begin - last, g_hook_ns);
        note_second(begin, begin - last);
    }
    last = begin;
    g_hook_ns = 0;
    g_captured_now = false;
    submit_frame_body(queue, window, texture);
    // advance() in there counted its own time already: the body's, once.
    g_hook_ns = now_ns() - begin;
    if (in_flight() == 2U) {
        bump(g_timing.captures[2]);
    }
    arm_start();
    hold_release();
    // The game's own work starts again here: the waits for the display in
    // the presents above, and low latency's hold, are not its frame time.
    g_last_idle_ns = now_ns();
}

void submit_frame_body(nvn::Queue* const queue, nvn::Window* const window, const int texture) noexcept {
    const std::uint64_t now = now_ns();
    // The acquire's sync is the game's again (acquire_wait), but for a wait on
    // it still to come.
    nvn::Sync* const acquired = g_game_sync.exchange(nullptr, std::memory_order_acq_rel);
    if (acquired != nullptr && virtual_window::shared()) {
        g_presented_syncs[g_presented_next++ % g_presented_syncs.size()].store(acquired, std::memory_order_release);
    }
    g_sends_first.presented();
    {
        const std::uint32_t sent = g_drawn_now.load(std::memory_order_relaxed);
        const std::uint32_t next = (sent + 1U) % g_drawn.size();
        const bool wanted = g_drawn_ready && g_owns_window && !virtual_window::reused()
            && has(g_control.optimizations, protocol::opt_start_at_once);
        const bool fenced = wanted && g_drawn_fenced[sent].load(std::memory_order_acquire);
        g_drawn_last.store(fenced ? static_cast<int>(sent) : -1, std::memory_order_release);
        g_drawn_fenced[next].store(false, std::memory_order_relaxed);
        g_drawn_now.store(next, std::memory_order_release);
        g_drawn_wanted.store(wanted, std::memory_order_release);
    }
    g_asked.store(false, std::memory_order_release);
    static_cast<void>(g_pacing.on_real(now));
    static_cast<void>(g_own_pacing.on_real(now, std::exchange(g_display_held_ns, 0)));
    // Status Monitor clears NX-FPS's mark and gives it 100 ms to come back:
    // every frame, not with the status every status_period.
    limiter::mark_active();
    // Auto measures the game's own work: from the end of the last wait to this
    // present, which leaves out the limiter's hold.
    if (g_last_idle_ns != 0 && now > g_last_idle_ns) {
        g_auto.on_frame(now, now - g_last_idle_ns);
    }
    g_last_submit_ns = now;

    const protocol::UpscaleSettings& settings = g_docked ? g_control.upscale_docked : g_control.upscale_handheld;
    Frame frame;
    frame.queue = queue;
    frame.window = window;
    frame.texture = texture;
    frame.source = static_cast<std::uint32_t>(texture);
    if (virtual_window::owns(window)) {
        frame.game = texture;
        frame.texture = virtual_window::real_of(texture);
        // The bridge's list: the map's textures, then the game's.
        frame.source = g_map.texture_count + static_cast<std::uint32_t>(texture);
    }
    frame.submitted_ns = now;
    frame.start_ns = std::exchange(g_frame_start_ns, 0);
    frame.generate = g_built.generate;
    frame.upscale = g_crop_owned && g_built.upscale;
    frame.optimizations = g_control.optimizations;
    frame.filter = settings.filter;
    frame.fp16 = settings.fp16 != 0;
    frame.antialias = g_built.antialiasing != protocol::Antialiasing::off && g_antialias != nullptr
        && g_control.antialiasing != protocol::Antialiasing::off;
    frame.in_place = g_bridge.valid() && g_bridge.in_place();
    // The antialiasing smoothed them already.
    frame.edges = settings.smooth_edges != 0 && !frame.antialias;
    frame.sharpness = milli(settings.sharpness_milli);
    frame.flat = milli(settings.flat_milli);
    frame.max_generation_us = g_control.max_generation_time_us;
    frame.show_generated = g_control.emergency_bypass == 0;
    frame.generated_only = g_control.debug_view == protocol::DebugView::generated_only;
    frame.crop = g_game_crop;
    if (g_built.scale && g_within != nullptr && g_crop_owned) {
        const policy::Extent to = enlarged(frame.crop, g_docked);
        frame.scale = enlarges(frame.crop, g_docked);
        frame.shown_width = to.width;
        frame.shown_height = to.height;
    }
    if (g_control.check_period_s != 0 && frame.generate && now >= g_next_check_ns) {
        frame.check = true;
        g_next_check_ns = now + std::uint64_t{g_control.check_period_s} * 1'000'000'000ULL;
    }

    // The frame runs here, on the game's own present thread: acquiring and
    // presenting window textures from the worker raced the game's acquire on
    // the same window, and NVN's window is not safe across threads (Batman
    // crashed in its acquire, NvRmSyncWait). The worker only builds.
    link::count(protocol::diag_frames_submitted);
    g_present_thread = armGetTls();
    // The screen went black with the game running (sound on), at random on
    // entering: frames kept coming and none reached the screen. Then the
    // runtime gives the window back to the game for the rest of the run.
    if (!g_owns_window) {
        g_frames_unshown = 0;
    } else if (++g_frames_unshown > black_frames) {
        g_failure = "no frame reached the screen: generation off until restart";
        abandon(Stall::black);
        deactivate();
        g_owns_window = false;
        present_game(frame);
        return;
    }
    // The present that would flush the game's frame is the runtime's: what
    // the game queued goes to the GPU now, not after any wait below for the
    // frames before.
    lock_queue();
    flush(queue);
    unlock_queue();
    // What is ready of the frames before goes out; the rest stays in
    // flight (make_room below waits only when every slot is taken).
    advance(Wait::none);
    mutexLock(&g_state_lock);
    const bool building = g_build_pending;
    mutexUnlock(&g_state_lock);
    // Each frame shown as the game made it goes after every frame in
    // flight.
    if (lend_channel(building) != 0) {
        finish_frame();
        g_owns_window = false;
        present_game(frame);
        return;
    }
    if (building || !g_build_ok || g_abandoned.load()) {
        finish_frame();
        g_owns_window = false;
        present_game(frame);
        return;
    }
    // A texture the bridge has no copies for (made before the window was
    // the virtual one) copied nothing: black real frames, white flicker in
    // the generated ones, at random on entering. The game's frame is shown
    // as it is and the bridge is made again with every texture.
    if (frame.source >= g_bridge.window_count() || (frame.texture >= 0
            && static_cast<std::uint32_t>(frame.texture) >= g_bridge.window_count())) {
        finish_frame();
        g_failure = "window textures changed: bridge rebuilt";
        g_bridge_generation = ~std::uint64_t{0};
        g_owns_window = false;
        present_game(frame);
        return;
    }
    g_game_queue = queue;
    // The game's whole window, drawn as large as it gets: nothing to do to it.
    if (g_built.scale && frame.in_place && frame.game < 0 && !frame.scale && !frame.antialias) {
        finish_frame();
        g_enlarged.store(false, std::memory_order_relaxed);
        g_smoothed.store(false, std::memory_order_relaxed);
        g_owns_window = false;
        present_game(frame);
        return;
    }
    g_owns_window = frame.game >= 0;
    // No pace here: each present sets its own (pace_present). NX-FPS puts
    // its lock's interval on the window after every present that reaches it
    // (a lock of 30 on 60 Hz gave 2, and with two presents per real frame
    // the game fell to 15, "15 x2"), so once a frame was not enough.
    // deko3d aborts the game when a command chunk cannot be had: with the
    // pool nearly dry the frame is shown as it is instead.
    if (game_heap::free_bytes() < low_pool_bytes) {
        finish_frame();
        note_short(4U << 20U);
        g_failure = "the plugin's memory ran low: frame shown without generation";
        g_owns_window = false;
        present_game(frame);
        return;
    }
    // A slot for this frame: with two, the last frame's generation may stay
    // on the GPU while the game goes on to its next frame.
    if (!make_room()) {
        g_owns_window = false;
        present_game(frame);
        return;
    }
    // From the game's own texture the copies take what the window shows: with
    // another crop (the dock, a dynamic resolution) they are recorded again
    // first, nothing in flight but the last pair's copies.
    // Of several, those of this frame's slot and texture.
    const bool recorded = g_bridge.several()
        ? g_bridge.take(g_next_slot % g_bridge.slots(), frame.source, frame.crop, g_gen != nullptr && g_gen->light())
        : !g_bridge.from_drawn()
            || g_bridge.set_crop(
                frame.crop, frame.scale ? frame.shown_width : 0U, frame.scale ? frame.shown_height : 0U);
    if (!recorded) {
        g_failure = "the bridge's copies could not be recorded";
        g_bridge_generation = ~std::uint64_t{0};
        g_owns_window = false;
        present_game(frame);
        return;
    }
    run_frame(frame);
    stage(19);
    if (g_gpu.timed_out()) {
        abandon();
    }
    // Low latency with time for it: the frame finished in its own present,
    // its pair out before the game's present comes back, a pair sooner on
    // screen (policy::SteadyRelease).
    if (g_release.finishing() && g_control.low_latency != 0 && g_steady_low && !g_abandoned.load()) {
        finish_frame();
        stage(21);
    }
}

namespace {

// The window's next texture: the one presented longest ago. -1 until every
// one of them was.
[[nodiscard]] int next_in_turn() noexcept {
    int next = -1;
    for (std::uint32_t index = 0; index < g_map.texture_count; ++index) {
        if (index >= g_ahead.presented.size() || g_ahead.presented[index] == 0) {
            return -1;
        }
        if (next < 0 || g_ahead.presented[index] < g_ahead.presented[static_cast<std::size_t>(next)]) {
            next = static_cast<int>(index);
        }
    }
    return next;
}

// Whether the game's acquire may be answered ahead of the window (Ahead).
[[nodiscard]] bool may_promise(const nvn::Window* const window) noexcept {
    return g_active && g_bridge.in_place() && works_alone(g_built) && window == g_active_window && g_acquire_ready
        && g_game_queue != nullptr && !virtual_window::owns(window) && !g_ahead.off && g_ahead.promised < 0
        && g_chain.queue_wait_sync != nullptr && armGetTls() == g_present_thread
        && !g_abandoned.load(std::memory_order_relaxed);
}

// The game's next texture while its last frame is still being worked on, or -1:
// that one is out, and the window gives the next itself.
[[nodiscard]] int acquire_ahead(nvn::Sync* const sync) noexcept {
    poll();
    const int next = sync != nullptr && in_flight() != 0 && !g_gpu.timed_out() ? next_in_turn() : -1;
    if (next < 0) {
        return -1;
    }
    g_ahead.promised = next;
    g_ahead.sync = sync;
    g_ahead.taken = false;
    g_pair.store(Pair::owed, std::memory_order_release);
    // For the GPU, what it waits for with that sync is waited for when the
    // texture is had (keep_promise).
    lock_queue();
    g_chain.fence_sync(g_game_queue, sync, 0, 0);
    flush(g_game_queue);
    unlock_queue();
    return next;
}

} // namespace

bool owns_acquire(const nvn::Window* const window) noexcept {
    return (g_owns_window && g_acquire_ready && g_game_queue != nullptr && virtual_window::owns(window)
               && !g_abandoned.load(std::memory_order_relaxed))
        || may_promise(window);
}

int held_instead(const nvn::Window* const window, const int texture) noexcept {
    if (texture < 0 || g_map.window != reinterpret_cast<std::uint64_t>(window)) {
        return texture;
    }
    const int given = g_ahead.asked == texture ? g_ahead.given : texture;
    g_ahead.asked = -1;
    g_ahead.sync = nullptr;
    if (std::exchange(g_ahead.unseen, false)) {
        g_pair.store(Pair::none, std::memory_order_release);
    }
    if (given >= 0 && static_cast<std::size_t>(given) < g_ahead.presented.size()) {
        g_ahead.presented[static_cast<std::size_t>(given)] = ++g_ahead.presents;
    }
    return given;
}

namespace {

// The last frame is out: the texture the game was told it has, from the window.
void keep_promise() noexcept {
    if (g_ahead.promised < 0) {
        return;
    }
    const int promised = std::exchange(g_ahead.promised, -1);
    const int given = g_active_window != nullptr && g_game_queue != nullptr
        ? acquire_target(g_game_queue, g_active_window)
        : -1;
    g_release_unseen = false;
    g_ahead.taken = given >= 0;
    g_ahead.unseen = g_ahead.taken;
    if (given != promised) {
        // Never seen: what the game draws now is lost, and the window shows
        // what it had in the one it gave.
        g_ahead.off = true;
        g_ahead.asked = promised;
        g_ahead.given = given;
    }
    if (armGetTls() != g_present_thread) {
        g_ahead.off = true;
    }
}

// Waits for the display to let go of the last window texture acquired, and
// says how long that took.
[[nodiscard]] std::uint64_t see_release() noexcept {
    g_release_unseen = false;
    // Not gpu_wait: a display that takes long is no reason to give
    // generation up, and the queue waits for the same sync by itself.
    const std::uint64_t asked = now_ns();
    static_cast<void>(g_chain.sync_wait(g_acquire_sync.as<nvn::Sync>(), 4U * g_refresh_ns));
    const std::uint64_t waited = now_ns() - asked;
    add(g_timing.acquires, waited);
    g_display_held_ns += waited;
    return waited;
}

// A shared window's game gets its texture back: every present of its last
// frame out first, as the real one reads that texture. What it draws then is
// queued behind the pair's copies, and they behind the display letting go of
// the textures they go into, so it waits here for the last of them: let go
// sooner, it would only read its controls earlier for a frame the GPU cannot
// start. Behind time, that is long past and it starts at once. With time to
// spare (policy::StartHold) the next pair's first window texture is acquired
// now, and the game starts when the display lets go of that one, as a game
// does that draws into its window's own textures. Gives that texture, or -1.
// Behind time that way everything is in turn, the game's GPU work, the
// generation and the game's own preparing of its next frame, for which the
// GPU has nothing to do (Super Mario Odyssey docked at 120 Hz: 11.7, 3.5 and
// 4.5 ms, 48 real frames with a fifth of the GPU idle). With opt_early_start
// a game behind that way starts once its last frame is drawn and copied for
// the generator, as done with by the GPU as ever, and prepares the next one
// while the GPU generates; the pair goes out before that one's commands do
// (settle). Not a game whose frames fit: they would only be older on screen.
[[nodiscard]] int start_shared_frame() noexcept {
    static_cast<void>(take_start(false));
    settle();
    // The frame it just presented waited on the GPU behind its last pair's
    // copies, and they for the display: no time that frame needs.
    if (g_started_early && g_release_unseen) {
        const std::uint64_t waited = see_release();
        if (g_pending_valid && g_pending.frame.start_ns != 0) {
            g_pending.frame.start_ns += waited;
        }
    }
    g_started_early = in_flight() != 0 && g_start_hold.behind()
        && has(g_control.optimizations, protocol::opt_early_start);
    if (g_started_early) {
        advance(Wait::capture);
        if (g_gpu.timed_out()) {
            abandon();
        }
        g_frame_start_ns = now_ns();
        g_last_idle_ns = g_frame_start_ns;
        g_pair.store(in_flight() != 0 ? Pair::owed : Pair::none, std::memory_order_release);
        return -1;
    }
    before_draw();
    g_pair.store(Pair::none, std::memory_order_release);
    int taken = -1;
    if (g_active && g_start_hold.holding()) {
        taken = acquire_target(g_game_queue, g_active_window);
    }
    if (g_release_unseen) {
        static_cast<void>(see_release());
    }
    g_frame_start_ns = now_ns();
    g_last_idle_ns = g_frame_start_ns;
    return taken;
}

// The antialiasing or the upscaler by themselves: the last frame is still being worked on when the
// game asks for its next one's texture. The game goes on once the display let
// go of the window's texture taken last: as many frames queued as with a
// window of its own. In a window of three or more, that is the one the last
// frame goes into, taken now and not as it is presented (every frame showed a
// refresh later); with two that would be a frame too soon, and the game ran at
// half its rate.
void start_smoothed_frame() noexcept {
    if (!g_active || !works_alone(g_built) || armGetTls() != g_present_thread) {
        return;
    }
    if (virtual_window::window_texture_count() > virtual_window::pair_textures && g_pending_valid
        && g_pending.frame.texture < 0) {
        g_pending.frame.texture = acquire_target(g_game_queue, g_active_window);
    }
    if (g_release_unseen) {
        static_cast<void>(see_release());
    }
}

} // namespace

namespace {

// Whether a frame in flight was drawn in this texture of the game's.
[[nodiscard]] bool shown_from(const int game) noexcept {
    return (g_pending_valid && g_pending.frame.game == game) || (g_queued_valid && g_queued.frame.game == game);
}

} // namespace

int acquire_for_game(nvn::Sync* const sync) noexcept {
    if (!virtual_window::owns(g_active_window)) {
        return acquire_ahead(sync);
    }
    g_asked.store(true, std::memory_order_release);
    int taken = -1;
    if (virtual_window::shared()) {
        taken = start_shared_frame();
    } else {
        poll();
        start_smoothed_frame();
        // A game that asks for more than one at a time would draw over a frame
        // still to be shown from there.
        if (g_bridge.several() && shown_from(virtual_window::next_game())) {
            finish_frame();
        }
    }
    const int game = virtual_window::acquire_virtual(taken);
    if (game < 0) {
        return -1;
    }
    // The game waits on its sync before drawing: signalled on its queue,
    // behind the copies out of this texture already queued. That is behind
    // the game's whole last frame too, so a wait on it from the CPU goes to
    // acquire_wait instead.
    lock_queue();
    g_chain.fence_sync(g_game_queue, sync, 0, 0);
    flush(g_game_queue);
    unlock_queue();
    // With the generation started apart (opt_start_at_once), a wait on it is
    // for the game's last frame drawn (note_commands). Started late, the generation
    // had the game's present back with most of that frame drawn; started in
    // time, the game wrote its next frame's vertices with the GPU still on
    // the last one's (Sonic Colors: the scenery in shards, in its own frames).
    // The generation runs beside the game's CPU then, so the wait costs
    // little. Never answered sooner, not even 2 ms: the GPU faulted within a
    // minute of it (2520-0000). A shared window's last frame is drawn by now
    // (start_shared_frame).
    const bool drawn = !virtual_window::reused() && has(g_control.optimizations, protocol::opt_start_at_once);
    // Not known where its last frame ended: this fence, behind the plugin's
    // copies too.
    const int last = g_drawn_last.exchange(-1, std::memory_order_acq_rel);
    g_game_sync_texture.store(game, std::memory_order_relaxed);
    g_game_sync_drawn.store(drawn ? last : -1, std::memory_order_relaxed);
    g_game_sync.store(drawn && last < 0 ? nullptr : sync, std::memory_order_release);
    return game;
}

bool acquire_wait(nvn::Sync* const sync, const std::uint64_t timeout_ns, int& result) noexcept {
    // The window's own acquire gives a sync the display signals when it lets
    // the texture go, so the game draws its next frame while the GPU is still
    // on this one. The fence above is behind this whole frame: waited for
    // from the CPU, the game's CPU and GPU took turns (Sifu docked at 120 Hz:
    // 60 fps without generation, 42 real with it, CPU and GPU at 60-70 %).
    // The texture is free once the copy that read it last is done; the
    // game's drawing into it is queued behind that copy on the same queue.
    if (sync == nullptr || g_chain.sync_wait == nullptr) {
        return false;
    }
    if (sync == g_ahead.sync && armGetTls() == g_present_thread) {
        // For the texture it was promised. Had by now: free with the
        // display's own sync. Not yet: the GPU waits for that one before the
        // game's next commands (keep_promise), and the CPU for what it says
        // besides, that the frame shown in its place is drawn. Of two
        // textures that is the last one; of more, one before it, whose
        // antialiasing is done.
        if (g_ahead.taken) {
            result = g_chain.sync_wait(g_acquire_sync.as<nvn::Sync>(), timeout_ns);
            return true;
        }
        if (g_ahead.promised < 0) {
            return false;
        }
        result = g_map.texture_count > 2U || !g_pending_valid
            ? 0
            : g_chain.sync_wait(g_bridge.sync(g_pending.capture), timeout_ns);
        return true;
    }
    if (sync != g_game_sync.load(std::memory_order_acquire)) {
        // A game may wait for it after its present, ahead of its next frame
        // (Sonic Frontiers: 25.7 of every 42.8 ms, the GPU idle a quarter of
        // the time). From NVN it is the display letting go of the texture,
        // before the frame it was acquired for is drawn: long past. The fence
        // acquire_for_game made of it is behind all that the game had sent by
        // then, for this game its whole frame. A shared window's texture was
        // free as the game got it (start_shared_frame).
        for (const std::atomic<nvn::Sync*>& presented : g_presented_syncs) {
            if (presented.load(std::memory_order_acquire) == sync) {
                g_game_sync_waits.fetch_add(1, std::memory_order_relaxed);
                const int own = g_chain.sync_wait(sync, 0);
                if (own != 0 && own != 1) {
                    g_game_sync_sooner.fetch_add(1, std::memory_order_relaxed);
                }
                result = 0;
                return true;
            }
        }
        return false;
    }
    if (const int last = g_game_sync_drawn.load(std::memory_order_relaxed); last >= 0) {
        const std::uint64_t asked = now_ns();
        result = g_chain.sync_wait(g_drawn[static_cast<std::size_t>(last)].as<nvn::Sync>(), timeout_ns);
        const std::uint64_t waited = now_ns() - asked;
        note_game_wait(waited);
        if (waited >= 1'000'000ULL && g_present_thread != nullptr && armGetTls() == g_present_thread
            && g_drawn_holds.load(std::memory_order_relaxed) < drawn_holds_known) {
            g_drawn_holds.fetch_add(1, std::memory_order_relaxed);
        }
        return true;
    }
    const int texture = g_game_sync_texture.load(std::memory_order_relaxed);
    if (texture < 0 || static_cast<std::uint32_t>(texture) >= g_texture_free.size()
        || !g_texture_fenced[static_cast<std::uint32_t>(texture)].load(std::memory_order_acquire)) {
        return false;
    }
    const std::uint64_t begin = now_ns();
    result = g_chain.sync_wait(g_texture_free[static_cast<std::uint32_t>(texture)].as<nvn::Sync>(), timeout_ns);
    // NVN_SYNC_WAIT_RESULT: 0 already signaled, 1 satisfied. The game's own
    // fence not passed yet: the wait it would have had. With LSFG's light
    // form its present came back sooner by what that form saves, and it would
    // prepare its next frame with that much more of its last one still to
    // draw (Sonic Colors: no more of it than ever, or its scenery comes out in
    // shards): it waits for that fence as long as that, and no more, so it
    // goes on no later than it did with the whole chain.
    if (result == 0 || result == 1) {
        const std::uint64_t hold = std::min<std::uint64_t>(g_light_hold_ns.load(std::memory_order_relaxed), timeout_ns);
        const int own = g_chain.sync_wait(sync, hold);
        if (own != 0 && own != 1) {
            g_game_sync_sooner.fetch_add(1, std::memory_order_relaxed);
        }
    }
    const auto waited = static_cast<std::uint32_t>(std::min<std::uint64_t>((now_ns() - begin) / 1000U, 0xFFFFU));
    g_game_sync_waits.fetch_add(1, std::memory_order_relaxed);
    std::uint32_t longest = g_game_sync_max_us.load(std::memory_order_relaxed);
    while (waited > longest
        && !g_game_sync_max_us.compare_exchange_weak(longest, waited, std::memory_order_relaxed)) {
    }
    return true;
}

void note_commands(nvn::Queue* const queue) noexcept {
    if (!g_drawn_wanted.load(std::memory_order_acquire) || queue != g_game_queue) {
        return;
    }
    const std::uint32_t sent = g_drawn_now.load(std::memory_order_acquire);
    g_chain.fence_sync(queue, g_drawn[sent].as<nvn::Sync>(), 0, 0);
    g_drawn_fenced[sent].store(true, std::memory_order_release);
}

void present_virtual(nvn::Queue* const queue, nvn::Window* const window, const int game) noexcept {
    finish_frame();
    Frame frame;
    frame.queue = queue;
    frame.window = window;
    frame.game = game;
    frame.texture = virtual_window::real_of(game);
    present_game(frame);
}

void poll() noexcept {
    // A pair owed goes out with the game's next commands (settle). A frame
    // the game's next texture waits for may sooner: that one comes after.
    if (in_flight() != 0 && armGetTls() == g_present_thread
        && (g_pair.load(std::memory_order_acquire) != Pair::owed || g_ahead.promised >= 0)) {
        const std::uint32_t before = g_progress;
        advance(Wait::none);
        bump(g_timing.polls);
        if (g_progress != before) {
            bump(g_timing.moved);
        }
        if (g_gpu.timed_out()) {
            abandon();
        }
        // With two slots, the frame behind the one that just went out.
        arm_start();
    }
}

void settle(const nvn::Queue* const queue) noexcept {
    // Another queue's commands wait for nothing on the one the copies are on.
    const bool apart = queue != nullptr && queue != g_game_queue;
    if (apart && g_game_queue != nullptr && !g_queue_apart.load(std::memory_order_relaxed)) {
        // Until each texture's next copy, the wait the game asked for.
        for (std::atomic<bool>& fenced : g_texture_fenced) {
            fenced.store(false, std::memory_order_release);
        }
        g_queue_apart.store(true, std::memory_order_relaxed);
    }
    const Pair pair = g_pair.load(std::memory_order_acquire);
    if (pair == Pair::none || (pair == Pair::queued && !apart)) {
        return;
    }
    mutexLock(&g_pair_lock);
    const std::uint64_t begin = now_ns();
    if (g_pair.load(std::memory_order_relaxed) == Pair::owed) {
        g_settling = true;
        finish_frame();
        g_settling = false;
        if (g_gpu.timed_out()) {
            abandon();
        }
        const bool promised = g_ahead.promised >= 0;
        keep_promise();
        g_pair.store(promised && !g_ahead.unseen ? Pair::none : Pair::queued, std::memory_order_release);
    }
    if (apart && g_pair.load(std::memory_order_relaxed) == Pair::queued) {
        if (std::exchange(g_ahead.unseen, false)) {
            // Only the display's hold of the texture is waited for there.
            static_cast<void>(g_chain.sync_wait(g_acquire_sync.as<nvn::Sync>(), 4U * g_refresh_ns));
        } else {
            static_cast<void>(drain_game_queue());
        }
        g_pair.store(Pair::none, std::memory_order_release);
    }
    // Not the time of the frame the game is on, nor its work: the last one's
    // pair.
    const std::uint64_t held = now_ns() - begin;
    if (g_frame_start_ns != 0) {
        g_frame_start_ns += held;
    }
    if (g_last_idle_ns != 0) {
        g_last_idle_ns += held;
    }
    mutexUnlock(&g_pair_lock);
}

void take_back(const nvn::Sync* const sync) noexcept {
    if (sync == nullptr) {
        return;
    }
    for (std::atomic<nvn::Sync*>& presented : g_presented_syncs) {
        if (presented.load(std::memory_order_acquire) == sync) {
            presented.store(nullptr, std::memory_order_release);
        }
    }
}

void before_commands(const nvn::Queue* const queue) noexcept {
    if (!virtual_window::shared() || queue != g_game_queue || g_present_thread == nullptr
        || armGetTls() != g_present_thread) {
        return;
    }
    const bool asked = g_asked.load(std::memory_order_acquire);
    g_sends_first.sent(asked);
    if (asked || !g_sends_first.taken() || in_flight() == 0) {
        return;
    }
    // The GPU has nothing of the game's after its last frame until these:
    // the pair is what it does meanwhile.
    const std::uint64_t begin = now_ns();
    finish_frame();
    if (g_gpu.timed_out()) {
        abandon();
    }
    if (g_last_idle_ns != 0) {
        g_last_idle_ns += now_ns() - begin;
    }
}

void after_wait(const std::uint64_t waited_ns) noexcept {
    if (waited_ns < 1'000'000ULL || !g_sends_first.taken() || !virtual_window::shared()
        || armGetTls() != g_present_thread || g_starter.load(std::memory_order_acquire) != Starter::none
        || !g_pending_valid || g_pending.phase != Phase::captured) {
        return;
    }
    // A fence at the end of its last frame has that frame's capture right
    // behind it; any other leaves the frame in flight as it was.
    static_cast<void>(g_chain.sync_wait(g_bridge.sync(g_pending.capture), 300'000ULL));
    poll();
}

void note_game_wait(const std::uint64_t ns) noexcept {
    if (g_present_thread != nullptr && armGetTls() == g_present_thread) {
        add(g_timing.game_wait_present, ns);
        bump(g_timing.game_calls_present);
    } else {
        add(g_timing.game_wait_other, ns);
        bump(g_timing.game_calls_other);
    }
}

void note_queue_finish(const std::uint64_t ns) noexcept {
    add(g_timing.finish, ns);
}

void note_submit_hook(const std::uint64_t ns) noexcept {
    if (g_present_thread != nullptr && armGetTls() == g_present_thread) {
        add(g_timing.submit_hooks, ns);
    }
}

void note_acquire_hook(const std::uint64_t ns) noexcept {
    add(g_timing.acquire_hooks, ns);
}

void before_draw() noexcept {
    if (!g_thread_started) {
        return;
    }
    settle();
    // Every present of the last frame goes out before the game acquires its
    // next texture: presenting after it (only polling here) broke the
    // window's order and the game's acquire crashed (NvRmSyncWait).
    finish_frame();
    wait_idle();
    g_last_idle_ns = now_ns();
}

void drain() noexcept {
    if (!g_thread_started) {
        return;
    }
    settle();
    if (g_active) {
        deactivate();
    }
    wait_all();
}

void let_go_of_window(const nvn::Window* const window) noexcept {
    if (!g_thread_started || (!g_window_images && !g_wanted_build.mapped)
        || (window != nullptr && g_map.window != reinterpret_cast<std::uint64_t>(window))) {
        return;
    }
    static_cast<void>(take_start(false));
    wait_all();
    if (!g_window_images) {
        return;
    }
    // The game waited for its own work, maybe not for the copy behind it. No
    // command of the plugin's goes out here: its queue may be gone.
    if (g_pending_valid && g_pending.phase == Phase::captured && g_chain.sync_wait != nullptr) {
        static_cast<void>(g_chain.sync_wait(g_bridge.sync(g_pending.capture), 250'000'000ULL));
    }
    g_gpu.idle();
    g_pending_valid = false;
    g_queued_valid = false;
    g_ahead = Ahead{};
    if (g_active) {
        deactivate();
    }
    g_window_images.reset();
    Build none;
    none.copy_width = g_built.copy_width;
    none.copy_height = g_built.copy_height;
    g_built = none;
    g_build_ok = false;
}

bool plain_textures() noexcept {
    // The upscaler works in them without generation only.
    return g_control.antialiasing != protocol::Antialiasing::off
        || (g_started_ungenerated && !g_started_off
            && (g_control.upscale_docked.mode != protocol::UpscaleMode::off
                || g_control.upscale_handheld.mode != protocol::UpscaleMode::off));
}

bool docked() noexcept {
    return docked_now();
}

bool yield_channel(const std::uint64_t timeout_ns) noexcept {
    if (g_gpu.queue_released()) {
        return true;
    }
    if (!g_gpu.valid()) {
        return false;
    }
    std::uint32_t expected = 0;
    static_cast<void>(g_yield.compare_exchange_strong(expected, 1, std::memory_order_acq_rel));
    const std::uint64_t until = now_ns() + timeout_ns;
    while (g_yield.load(std::memory_order_acquire) != 2 && now_ns() < until) {
        svcSleepThread(2'000'000);
    }
    return g_yield.load(std::memory_order_acquire) == 2;
}

void reclaim_channel() noexcept {
    std::uint32_t expected = 2;
    static_cast<void>(g_yield.compare_exchange_strong(expected, 3, std::memory_order_acq_rel));
}

void lock_queue() noexcept {
    // Nobody to keep out: only the game uses its queues in such a run.
    if (g_started_off || mutexTryLock(&g_queue_lock)) {
        return;
    }
    const std::uint64_t asked = now_ns();
    mutexLock(&g_queue_lock);
    add(g_timing.lock, now_ns() - asked);
}

void unlock_queue() noexcept {
    if (!g_started_off) {
        mutexUnlock(&g_queue_lock);
    }
}

} // namespace lsfg::plugin::framegen

// The worker stage from code outside the presenter (gpu.cpp, nv_service.c).
extern "C" void lsfg_plugin_mark(const std::uint32_t step) {
    lsfg::plugin::link::set(lsfg::protocol::diag_worker_stage, step);
}
