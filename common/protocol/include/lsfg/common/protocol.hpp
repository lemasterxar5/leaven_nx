// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <lsfg/common/error.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lsfg::protocol {

// Bump on any layout or semantic change.
// 3: leaven_nx. x3, x4, x2 at a 60 FPS base and Auto; renut's optimisations
// as switches; generator size, flow and low latency; Mako; FPSLocker's limiter
// and Display Sync.
// 4: the diagnostic block grows by 16 counters (where a real frame's time
// goes, diag_t_*).
// 5: low_latency holds the game's present to its pair's refresh under 30
// real fps (policy::SteadyRelease); four counters more (diag_t_release,
// diag_t_intervals, diag_t_screen, diag_t_finishing).
// 6: 96 counters (88 were all taken): the GPU averages per real frame
// (diag_gpu_mako_avg_us, diag_gpu_chain_avg_us, diag_gpu_list_avg_us).
// 7: the last 60 seconds of generation (diag_history).
// 8: the memory taken while the game runs (diag_mapped_kib and the three
// after it).
// 9: memory_mb, the overlay's memory bar, and what it came to
// (diag_memory_state and the five after it).
// 10: the antialiasing's GPU average (diag_gpu_aa_avg_us).
inline constexpr std::uint32_t abi_version = 10;

// memory_mb's range, 0 aside.
inline constexpr std::uint32_t min_memory_mb = 16;
inline constexpr std::uint32_t max_memory_mb = 128;

inline constexpr std::size_t message_capacity = 96;
inline constexpr std::uint64_t report_magic = 0x4c53464752455054;
inline constexpr std::size_t report_line_capacity = 192;
inline constexpr std::size_t report_slot_count = 18;

// The base is the real frame rate the limiter holds while generation runs, and
// the output refresh is base times multiplier.
enum class GenerationMode : std::uint8_t {
    off = 0,
    x2_base30 = 1,  // 60 Hz, handheld and docked
    x3_base30 = 2,  // 90 Hz, docked
    x4_base30 = 3,  // 120 Hz, docked
    x2_base60 = 4,  // 120 Hz, docked
    automatic = 5,  // chosen from the measured frame rate (lsfg::modes::AutoController)
    // lsfg-nx's name for x2 at a 30 FPS base.
    interpolate_2x = x2_base30,
};

// One bit per optimisation ported from renut (docs/optimizations.md). Set means
// on. The defaults are default_optimizations.
enum Optimization : std::uint32_t {
    opt_waves = 1U << 0U,                // renut_lsfg_waves, A/B 640
    // renut_lsfg_direct_out, 641. Under the NVN bridge: LSFG's generate pass
    // stores the generated frame into its output, with no draw after the
    // chain (an RGBA8 window, the generator at its size), checked once a
    // game on the console against the draw.
    opt_direct_out = 1U << 1U,
    opt_real_from_history = 1U << 2U,    // renut_lsfg_real_from_history, 642
    opt_scale_at_present = 1U << 3U,     // renut_lsfg_scale_at_present, 649
    opt_draw_into_history = 1U << 4U,    // renut_lsfg_draw_into_history, 650
    opt_draw_into_slot = 1U << 5U,       // renut_lsfg_draw_into_slot, 652
    opt_blit_copies = 1U << 6U,          // renut_lsfg_blit_copies, 653
    // Withdrawn in renut, reconstructed here and off until measured (643-648).
    opt_skip_l2_flush = 1U << 7U,          // 643
    opt_one_closing_barrier = 1U << 8U,    // 644
    opt_one_flush = 1U << 9U,              // 645
    opt_present_light_barrier = 1U << 10U, // 646
    opt_sampler_base_level = 1U << 11U,    // 647
    opt_skip_unshown = 1U << 12U,          // 648
    // Diagnostics.
    opt_profile_passes = 1U << 13U,      // renut_lsfg_profile_passes
    // Mako stores the real frame's output itself, with no copy of its image
    // after the chain (docs/optimizaciones-gpu.md), each way checked once on
    // the console against the copy: an RGBA8 window's output straight, a
    // BGRX8 or BGRA8 one's through an RGBA8 view of its bytes.
    opt_mako_direct = 1U << 14U,
    opt_mako_direct_bgr = 1U << 15U,
    // One slot in the NVN bridge even when the pool has room for two: one
    // frame between the game's present and the screen's, a steadier pace and
    // less delay, and the game's present waits for the generation. Off by
    // default.
    opt_one_frame = 1U << 16U,
    // The generated frame stored at the generator's size and scaled to the
    // window by one filtered NVN copy, with no draw at the window's size
    // (docs/optimizaciones-gpu.md): less GPU and memory, the copy's filter
    // instead of the draw's.
    opt_scale_once = 1U << 17U,
    // The bridge's second slot also from the game's memory, when the pool has
    // no room for it and the game keeps plenty of its own besides: its
    // present does not wait for the last frame's generation. Off by default:
    // more of the game's memory, and more delay.
    opt_two_frames = 1U << 18U,
    // A window shared with the game's own textures (the profile's
    // window_textures = shared): short of time, the game gets its texture
    // back once its last frame is drawn and copied for the generator, not
    // once that frame's pair is out, and prepares its next frame while the
    // GPU generates. No memory, no pixel changed. Off by default.
    opt_early_start = 1U << 19U,
    // The plugin's own thread waits for each frame's capture and submits its
    // generation right then, not the game's thread from its next NVN call: a
    // game that sends its frame all at once makes none until that frame is
    // ready, with the GPU idle and then two things to do at a time. No
    // memory, no pixel changed. Off by default.
    opt_start_at_once = 1U << 20U,
    // LSFG's light form (docs/optimizaciones-gpu.md): under half of the
    // chain's passes, and the generated frame drawn along its motion field straight
    // into its output. About half the GPU's time and 4 MB less; another
    // image than the whole chain's. Changing it makes the generator again.
    opt_light = 1U << 21U,
    // Each phase's list of dispatches recorded once and called every frame.
    // No pixel changed.
    opt_recorded = 1U << 22U,
    // Less ghosting, with the light form: where the two real frames do not
    // agree along the motion field, the motion they agree on best
    // (backend/light.hpp). A little of the GPU's time; another image than
    // the light form's own.
    opt_agree = 1U << 23U,
    // The waits between waves asked of the compute engine, not of the 3D
    // one (lsfg/deko3d/compute_wait.hpp). No pixel changed.
    opt_compute_wait = 1U << 24U,
    // In a window of the plugin's own, each frame from the texture the game
    // drew it in, as a shared window has it: the generator's input scaled
    // from there by NVN and the real frame copied from there, with no image of
    // the window's size in between (docs/optimizaciones-gpu.md). The game's
    // frames keep every byte; the generator's input is scaled by NVN's filter
    // and not deko3d's.
    opt_few_copies = 1U << 25U,
};

inline constexpr std::uint32_t default_optimizations = opt_waves | opt_direct_out
    | opt_real_from_history | opt_scale_at_present | opt_draw_into_history
    | opt_draw_into_slot | opt_blit_copies | opt_mako_direct | opt_mako_direct_bgr | opt_scale_once
    | opt_light | opt_recorded | opt_agree | opt_compute_wait | opt_few_copies;
inline constexpr std::uint32_t known_optimizations = (opt_few_copies << 1U) - 1U;

// Which upscaler runs when the game renders below the output.
enum class UpscaleMode : std::uint8_t {
    off = 0,
    automatic = 1,  // only when the render resolution is below the output
    always = 2,
};

enum class UpscaleFilter : std::uint8_t {
    mako = 0,
    fsr1 = 1,
    bilinear = 2,
};

// Per console mode, so docking and undocking switch profiles on their own.
struct alignas(4) UpscaleSettings {
    // Off until the player turns it on.
    UpscaleMode mode{UpscaleMode::off};
    UpscaleFilter filter{UpscaleFilter::mako};
    std::uint8_t fp16{1};           // renut_mako_fp16
    // Mako and FSR 1: the steps of slanted edges, in a game that draws them
    // without antialiasing, straightened before the filter. Off by default:
    // it changes the image, and the pass takes longer.
    std::uint8_t smooth_edges{};
    std::uint16_t sharpness_milli{500};  // renut_mako_sharpness, 0-1000
    std::uint16_t flat_milli{0};         // renut_mako_flat, 0 disables the early exit
};

static_assert(sizeof(UpscaleSettings) == 8);

// The steps of slanted edges smoothed in the game's finished picture, before
// anything else is done with it. Off by default: it changes the image and
// takes GPU time.
enum class Antialiasing : std::uint8_t {
    off = 0,
    fxaa = 1,
    smaa = 2,
};

enum class QualityPreset : std::uint8_t {
    conservative = 0,
    balanced = 1,
    performance = 2,
};

enum class DebugView : std::uint8_t {
    none = 0,
    generated_only = 1,
    frame_identifier = 2,
    history_age = 3,
};

enum class RuntimeState : std::uint8_t {
    unavailable = 0,
    bypass = 1,
    warming = 2,
    active = 3,
    degraded = 4,
    error = 5,
};

enum class GraphicsApi : std::uint8_t {
    unknown = 0,
    nvn = 1,
    vulkan = 2,
};

// Written by the overlay, read by the runtime.
struct alignas(8) ControlBlock {
    std::uint32_t abi_version{};
    std::uint32_t struct_size{};
    std::uint64_t sequence{};

    std::uint8_t enabled{};
    GenerationMode mode{GenerationMode::off};
    // performance runs LSFG's light network (renut_lsfg_performance, the
    // default); conservative and balanced run the quality network.
    QualityPreset preset{QualityPreset::performance};
    std::uint8_t strict_targeting{1};
    DebugView debug_view{DebugView::none};
    // Sampled before any generated presentation work rather than at the normal
    // control boundary, so it cannot be delayed by a frame in flight.
    std::uint8_t emergency_bypass{};
    // Was a reserved byte, so off is what an older profile gives.
    Antialiasing antialiasing{Antialiasing::off};
    std::uint8_t reserved0_[1]{};

    std::uint32_t reset_history_counter{};
    std::uint32_t max_generation_time_us{};

    // renut's optimisations, one bit each.
    std::uint32_t optimizations{default_optimizations};

    // renut_lsfg_flow: 1, 2 or 4.
    std::uint8_t flow_denominator{4};
    // x2 under 30 real with the window's queue holding the pairs: the game's
    // present comes back when the pair it presented goes on screen, and the
    // frame is finished in its own present when there is time
    // (policy::SteadyRelease).
    std::uint8_t low_latency{1};
    // Auto and the docked modes target this refresh: 60, 90, 100 or 120.
    // 60 unless the user picks more: at 120 by default, Auto went to x4 and
    // FPSLocker's lock to 120 the moment the console was docked.
    std::uint8_t docked_refresh_hz{60};
    // x2's pace (policy::SteadyPace): 0, the steady one, each real frame on
    // screen until the next pair is due and the generated frame's timestamp
    // from the refreshes each frame stays; 1, each pair as soon as it is
    // ready and the timestamp 0.5 (the pace before it, frames identical to
    // it). Was a reserved byte, so 0 is what an older overlay sends.
    std::uint8_t pace_as_ready{};

    // renut_lsfg_height_docked / _handheld: 360-1080, 0 for the default
    // (policy::generator_max_height: 512 docked, 360 handheld, max_height at
    // the most).
    std::uint16_t height_docked{0};
    std::uint16_t height_handheld{0};
    std::uint16_t max_height{720};
    // The most the plugin's pool may hold, in MB, changed while the game runs
    // (the overlay's memory bar): the generator is made as tall as fits in it,
    // up to the height asked for. 0: what the generator needs at that height,
    // or none. Was a reserved field, so 0 is what an older profile gives.
    std::uint16_t memory_mb{};

    // renut_lsfg_profile and renut_lsfg_check, in seconds; 0 is off.
    std::uint16_t profile_period_s{0};
    std::uint16_t check_period_s{0};

    // Unused since the FPS limiter left leaven_nx (FPSLocker does it, on its
    // own); kept so the block keeps its layout and old profiles still parse.
    std::uint8_t fps_target{0};
    std::uint8_t display_sync{1};
    std::uint8_t reserved3_[2]{};

    UpscaleSettings upscale_docked{};
    UpscaleSettings upscale_handheld{};
};

enum StatusFlag : std::uint32_t {
    status_docked = 1U << 0U,
    status_limiter_engaged = 1U << 1U,
    status_upscale_active = 1U << 2U,
    status_waves_active = 1U << 3U,
    status_low_latency_hold = 1U << 4U,
    status_mako_output = 1U << 5U,  // Mako stored the real frame's output itself (no copy)
    status_mako_fp16 = 1U << 6U,    // the FP16 Mako ran (asked for, and built in)
    // Mako's own store into the real frame's output against the copy of its
    // image, every byte of one row in eight of one frame (a BGRX8 window's
    // fourth byte, which shows nothing, aside): the same (used since) or not
    // (the copy kept). Neither: not checked yet.
    status_mako_checked = 1U << 7U,
    status_mako_check_failed = 1U << 8U,
    // The window is BGRX8 or BGRA8: Mako's store goes through the RGBA8 view.
    status_mako_bgr = 1U << 9U,
    // renut_lsfg_direct_out (opt_direct_out): LSFG's generate pass stored the
    // last generated frame shown into its output itself, with no draw after
    // the chain. Its store against the draw, every byte of one row in eight
    // of one frame: the same (used since) or not (the draw kept). Neither:
    // not checked yet.
    status_lsfg_output = 1U << 10U,
    status_lsfg_checked = 1U << 11U,
    status_lsfg_check_failed = 1U << 12U,
    // opt_scale_once: NVN scaled the last generated frame shown; or the
    // bridge could not make its image (NVN lays it out in another way).
    status_scaled_output = 1U << 13U,
    status_scaled_refused = 1U << 14U,
    // Turned on in a game that started with generation off: from its next
    // start (a game that starts so has next to nothing hooked).
    status_off_at_start = 1U << 16U,
    status_smooth_edges = 1U << 15U,  // the upscaler straightens edges (asked for, and the sizes fit its tile)
    // The antialiasing that runs, one of the two or neither; and asked for but
    // left out: there was no memory for it, or the window's format is another.
    status_fxaa = 1U << 17U,
    status_smaa = 1U << 18U,
    status_antialiasing_no_memory = 1U << 19U,
    status_antialiasing_no_format = 1U << 20U,
    // Or turned on in a game that started with everything off: from its next
    // start.
    status_antialiasing_off_at_start = 1U << 21U,
    // The same of the upscaler without Frame Generation.
    status_upscale_no_memory = 1U << 22U,
    status_upscale_no_format = 1U << 23U,
    status_upscale_off_at_start = 1U << 24U,
};

// Written by the runtime, read by the overlay.
struct alignas(8) StatusBlock {
    std::uint32_t abi_version{};
    std::uint32_t struct_size{};
    std::uint64_t sequence{};

    std::uint32_t runtime_version{};
    std::uint32_t acted_reset_counter{};

    std::uint64_t title_id{};
    std::uint64_t build_id_low{};
    std::uint64_t build_id_high{};
    std::uint64_t missed_deadlines{};

    RuntimeState state{RuntimeState::unavailable};
    GraphicsApi api{GraphicsApi::unknown};
    std::uint8_t history_valid{};
    std::uint8_t swapchain_buffers{};
    // Generated frames presented per second, over the last status period.
    std::uint32_t generated_fps_millis{};

    std::uint32_t swapchain_width{};
    std::uint32_t swapchain_height{};
    std::uint32_t swapchain_format{};

    std::uint32_t real_fps_millis{};
    std::uint32_t present_fps_millis{};

    std::uint32_t generation_time_avg_us{};
    std::uint32_t generation_time_max_us{};

    // The game's waits on the sync its acquire got while the runtime
    // presents (framegen::acquire_wait): how many, and in game_sync_detail
    // the longest over the last status period (us, bits 0-15) and how many
    // came back while the game's own fence, behind its whole last frame, had
    // not passed (bits 16-31, saturating). Two fields no one used, so the
    // ABI stays.
    std::uint32_t game_sync_waits{};
    std::uint32_t game_sync_detail{};

    ErrorCode last_error{ErrorCode::ok};
    std::uint16_t message_size{};
    // The mode generation runs in now; Auto resolves to one of the others.
    GenerationMode active_mode{GenerationMode::off};
    UpscaleFilter upscale_filter{UpscaleFilter::mako};
    std::uint32_t flags{};

    std::uint16_t generator_width{};
    std::uint16_t generator_height{};
    std::uint16_t render_width{};   // the game's crop, what Mako scales from
    std::uint16_t render_height{};
    std::uint16_t output_refresh_hz{};
    std::uint16_t base_fps{};
    std::uint16_t barriers_per_frame{};
    // The profile's reserve_mb that would have given the plugin the memory it
    // lacked this run (all of it, not what is missing), 0 while none lacked:
    // the overlay offers it.
    std::uint16_t reserve_needed_mb{};

    std::uint32_t upscale_time_us{};
    std::uint32_t active_optimizations{};
    std::uint32_t checks{};
    std::uint32_t check_failures{};

    std::array<char, message_capacity> message{};

    [[nodiscard]] std::string_view message_view() const noexcept {
        return {message.data(), message_size};
    }
};

struct alignas(8) ReportSlot {
    std::uint32_t length{};
    std::uint32_t reserved{};
    std::array<char, report_line_capacity> text{};
};

struct alignas(8) ReportBlock {
    std::uint64_t magic{};
    std::uint32_t abi_version{};
    std::uint32_t struct_size{};
    std::uint32_t slot_count{};
    std::uint32_t line_capacity{};

    std::uint64_t write_sequence{};
    std::uint64_t read_sequence{};
    std::uint64_t dropped{};

    std::array<ReportSlot, report_slot_count> slots{};
};

// The overlay and the runtime meet in SaltyNX's shared memory through this
// block, which the runtime reserves at startup and the overlay finds by its
// magic. The writer of each half bumps its sequence to odd, writes, and bumps
// it back to even (sequence_is_stable).
inline constexpr std::uint64_t link_magic = 0x4843'5753'4746'534cULL;  // "LSFGSWCH"

// How far the runtime got, counted from the game's own threads: written
// without a lock, read by the overlay to show where generation stops.
enum DiagCounter : std::uint32_t {
    diag_install_trigger,       // 1 + the deferred trigger that installed the hooks
    diag_install_result,        // 1 + the ErrorCode of the install
    diag_bootstrap_calls,       // nvnBootstrapLoader calls through the hook
    diag_proc_address_hooked,   // nvnDeviceGetProcAddress handed out as ours
    diag_proc_lookups,          // names looked up through it
    diag_functions_hooked,      // of them, hooked
    diag_null_device_lookups,   // looked up without a device
    diag_device_initialized,    // nvnDeviceInitialize through the hook
    diag_present_path_set,      // configure_present_path ran
    diag_configured,            // 1 the present path is complete, 2 it is not
    diag_missing_procs,         // bit per missing function of the present path
    diag_window_inits,          // nvnWindowInitialize through the hook
    diag_swapchain_maps,        // on_swapchain calls
    diag_map_valid,             // 1 the last map was usable, 2 it was not
    diag_present_calls,         // nvnQueuePresentTexture through the hook
    diag_planned_calls,         // presents that reached planned()
    diag_planned_unconfigured,  // turned away: present path not configured
    diag_planned_no_map,        // turned away: no usable swapchain map
    diag_planned_other_window,  // turned away: another window
    diag_frames_submitted,      // frames handed to the worker
    diag_builds_ok,
    diag_builds_failed,
    diag_generated_presents,
    diag_publishes,
    // The first name nvnBootstrapLoader was asked for, 16 characters.
    diag_bootstrap_name,
    diag_heap_short = diag_bootstrap_name + 4,  // reserves the game could not meet
    diag_heap_bytes,                            // the pool, KiB
    diag_worker_kind,                           // 1 an SDK thread, 2 libnx's
    diag_sd_connects,                           // SaltySD sessions opened for the SD card
    diag_sd_connect_failures,                   // and refused
    diag_sd_last_result,                        // the last refusal's result
    diag_sd_device_failures,                    // AddDevice("sdmc") failures
    diag_sd_opens,                              // files opened through it
    diag_sd_open_failures,                      // and refused, with the last result below
    diag_sd_last_open_result,
    // The spare session to sm: (1 held, 2 refused) and its last result.
    diag_spare_state,
    diag_spare_result,
    // Shader cache files read into memory at game start, and their KiB. Above
    // them (start_time_shift), the ms the game waited for the plugin's start
    // and for those files alone (start_time_mask), and start_from_pack.
    diag_preload_files,
    diag_preload_kib,
    // Waits on the GPU or the worker that ran out of time (generation then
    // stops until the GPU caught up): bits 0-7 their count, 8-15 the times
    // generation came back, 16-19 what the last one waited for (1 GPU, 2 the
    // capture's sync, 3 a frame, 4 a black screen: not taken back), bit 20
    // docked then. And the worker's last step (worker_stage).
    diag_timeouts,
    diag_worker_stage,
    // Texels at the middle of the game's crop, once a second while
    // generating: the capture, the real frame's output, the first generated
    // output; and the window format.
    diag_texel_capture,
    diag_texel_real,
    diag_texel_generated,
    diag_window_format,
    // The capture at a quarter and three quarters of the middle row, and a
    // quarter down the middle column; the crop (width << 16 | height).
    diag_texel_capture_left,
    diag_texel_capture_right,
    diag_texel_capture_up,
    diag_crop_size,
    // Window textures added: 1 not configured, 2 generation off at build,
    // 3 profile off, 4 enough already, 5 refused, 6 added; count << 8.
    diag_window_extend,
    // Real presents that waited for a window texture (the game's frame) and
    // the longest such wait in microseconds over the last second.
    diag_present_wait_max_us,
    // Over a grid of the crop, the mean difference (x100, 0-25500) between
    // the generated frame and the previous real one, the generated and the
    // current real one, and the two real ones: an interpolated frame sits
    // between them. And the longest present call (NX-FPS behind it) in us.
    diag_gen_vs_prev,
    diag_gen_vs_cur,
    diag_prev_vs_cur,
    diag_present_call_max_us,
    // The longest the game's own nvnWindowAcquireTexture waited, in us, each
    // second: a window short of textures holds the game here.
    diag_game_acquire_max_us,
    // Where the drops come from: real frames over 40 ms (cumulative), those
    // of them in which the plugin held the game's thread over 8 ms, the
    // longest wait for the generation's GPU work on the game's thread and
    // the longest time in the plugin a real frame (us, each second).
    diag_long_reals,
    diag_long_reals_ours,
    diag_gpu_wait_max_us,
    diag_hook_max_us,
    // The generated frame against the real one it leads to, by thirds of the
    // crop's width (mean channel difference x100): a third far above the
    // others is wrong in the generated frames only.
    diag_third_left,
    diag_third_middle,
    diag_third_right,
    // The pool's free memory, in 64 KiB: when the last build ended << 16,
    // now (each status period) in the low half.
    diag_heap_free,
    // The game's NvRmChannelOpen calls: bits 0-7 calls, 8-15 failures,
    // 16-31 the last NvError (0x8000 | attempts when a retry opened it).
    diag_nv_channel,
    // Where a real frame's time goes, per real frame over the last two
    // seconds of generation (us; two 16-bit halves, low | high << 16):
    // t_frames the frames in it | its length in ms; t_period the frames'
    // interval, average | longest; t_held the plugin on the present thread
    // (all its hooks), average | longest; t_waits blocked on a capture's
    // copy | on the generation; t_presents in the present calls (NX-FPS,
    // vi) | in the real window's acquires; t_game_waits the game's own
    // nvnSyncWait on the present thread | on its other threads, and
    // t_game_wait_calls their calls per frame x10; t_finish nvnQueueFinish
    // on any thread | waiting for the queue's lock; t_hooks in the game's
    // submits on the present thread (polls included) | in its acquires;
    // t_latency a capture's submit to its copy seen done | a generation's
    // submit to it seen done. Counts at the present, 10 bits each: t_heads
    // the last frame already shown | its generation running | generated,
    // not shown; t_captures its copy done | not done | frames in flight
    // after the present: two. t_polls the game's calls that looked at the
    // frames x10 | that moved one on x10. t_layout the game's textures |
    // the window's << 8 | the bridge's slots << 16. t_steady the steps on
    // screen against the game's, RMS in us (policy::SteadyPace's model) |
    // the delay nine pairs in ten stayed under, in 100 us units | 1 << 31
    // the steady pace held real frames; t_steady_pairs the pairs in time for
    // their refresh | late for it (16 bits each, over the window).
    // t_release low latency's hold: how long before its refresh a pair was
    // presented, in 100 us | the game's present held for it a frame, in
    // 100 us << 16 (14 bits) | 1 << 30 frames finished in their own present
    // | 1 << 31 holding. t_intervals the game's frames, from its present
    // coming back to the next time, in refreshes: under 1.5 | 1.5 to 2.5 << 8
    // | 2.5 to 3.5 << 16 | more << 24 (8 bits each). t_screen from the game's
    // present to its real frame on screen by the model, in 100 us: the
    // average | the longest << 16. t_finishing holding with the frames in
    // flight: from the game's present coming back to the next capture done,
    // in 100 us | what finishing the frame in its own present would have
    // left before its refresh, in 100 us, signed << 16.
    diag_t_frames,
    diag_t_period,
    diag_t_held,
    diag_t_waits,
    diag_t_presents,
    diag_t_game_waits,
    diag_t_game_wait_calls,
    diag_t_finish,
    diag_t_hooks,
    diag_t_latency,
    diag_t_heads,
    diag_t_captures,
    diag_t_polls,
    diag_t_layout,
    diag_t_steady,
    diag_t_steady_pairs,
    diag_t_release,
    diag_t_intervals,
    diag_t_screen,
    diag_t_finishing,
    // The plugin's GPU work per real frame in us, averaged over about the
    // last 128 frames (finish_frame_body): Mako's pass, the chain, and the
    // whole list from its first command to its last (Mako, the chain and
    // the copies). Wall time between GPU timestamps: what the GPU ran for
    // the game in between counts as well.
    diag_gpu_mako_avg_us,
    diag_gpu_chain_avg_us,
    diag_gpu_list_avg_us,
    diag_gpu_aa_avg_us,  // and the antialiasing's part of it
    // The memory taken while the game runs (the profile's reserve_when =
    // running, all 0 without it): mapped for the plugin's pool, KiB; why the
    // last piece was refused (MappedRefusal, or the nn::Result), and
    // mapped_unavailable from the start, with or without it, in a game where
    // it cannot be; what the game's process has left to map, KiB, now and
    // the least seen (each status period; with the profile's ask_game too).
    diag_mapped_kib,
    diag_mapped_refused,
    diag_left_kib,
    diag_left_least_kib,
    // The memory bar (memory_mb; all 0 until a build is sized): why the pool
    // could not grow (MemoryRefusal, low byte) | memory_window_shared; what
    // the pool has in use, KiB; the generator's lines, those it is made with
    // (0: none fits) | those asked for << 16; and what the pool would hold,
    // KiB, with the fewest lines and with those asked for, and with the
    // fewest in a window shared with the game's textures, which the bar
    // chooses when the game starts (0: it is shared, or not the bar's).
    diag_memory_state,
    diag_memory_used_kib,
    diag_memory_lines,
    diag_memory_least_kib,
    diag_memory_full_kib,
    diag_memory_restart_kib,
    // The last seconds of generation, a word each (pack_second), written
    // round: a drop is over by the time the overlay is open. history_seconds
    // counts all those written, so the last is at (it - 1) % history_length.
    diag_history_seconds,
    diag_history,
    diag_count_ = diag_history + 60 + (diag_history & 1U),  // even: the blocks are 8 bytes aligned
};
inline constexpr std::uint32_t history_length = 60;
inline constexpr std::uint32_t start_time_shift = 16;
inline constexpr std::uint32_t start_time_mask = 0x7FFF;
inline constexpr std::uint32_t start_from_pack = 1U << 31U;  // all read from one file
static_assert(diag_history + history_length <= diag_count_);

// diag_mapped_refused, below any nn::Result.
enum MappedRefusal : std::uint32_t {
    mapped_not_refused = 0,
    mapped_over_amount = 1,  // the profile's reserve_mb
    mapped_game_keeps = 2,   // the process has that much left, but the game keeps it
    mapped_unavailable = 3,  // the game maps no memory while it runs
};

// diag_memory_state.
enum MemoryRefusal : std::uint32_t {
    memory_not_refused = 0,
    memory_over_bar = 1,      // more than memory_mb
    memory_game_keeps = 2,    // the game has no more, but what it is left
    memory_not_asked = 3,     // the game ends when asked for what it has not
};
inline constexpr std::uint32_t memory_refusal_mask = 0xFFU;
inline constexpr std::uint32_t memory_window_shared = 1U << 8U;

// diag_t_layout, above its three counts: the window shares the game's
// textures (window_textures = shared); the bridge makes no image of the
// window's size (NvnBridge::from_drawn); the game's frames start a refresh
// later, having the time (policy::StartHold); or, short of it, while the pair
// before is generated (opt_early_start); the game sends a frame before it asks
// for its texture, and the last pair goes out ahead of it (policy::SendsFirst);
// and, with any window, the plugin's thread started the last generation
// (opt_start_at_once).
inline constexpr std::uint32_t layout_shared = 1U << 24U;
inline constexpr std::uint32_t layout_from_drawn = 1U << 25U;
inline constexpr std::uint32_t layout_held = 1U << 26U;
inline constexpr std::uint32_t layout_early = 1U << 27U;
inline constexpr std::uint32_t layout_sends_first = 1U << 28U;
inline constexpr std::uint32_t layout_started_apart = 1U << 29U;
inline constexpr std::uint32_t layout_in_place = 1U << 30U;  // smoothed in the game's own texture, no copy of the frame

struct Second {
    std::uint32_t reals{};       // the game's presents
    std::uint32_t generated{};   // generated frames shown
    std::uint32_t late{};        // pairs that missed their refresh
    std::uint32_t longest_ms{};  // the longest between two real frames
    std::uint32_t delay_ms{};    // the longest from the game's present to its pair's
};
// 6, 6 and 5 bits, the longest in 2 ms units in 7, the delay in 8.
[[nodiscard]] constexpr std::uint32_t pack_second(const Second& second) noexcept {
    const auto most = [](const std::uint32_t value, const std::uint32_t limit) { return value < limit ? value : limit; };
    return most(second.reals, 63) | (most(second.generated, 63) << 6U) | (most(second.late, 31) << 12U)
        | (most(second.longest_ms / 2U, 127) << 17U) | (most(second.delay_ms, 255) << 24U);
}
[[nodiscard]] constexpr Second unpack_second(const std::uint32_t word) noexcept {
    return {word & 63U, (word >> 6U) & 63U, (word >> 12U) & 31U, ((word >> 17U) & 127U) * 2U, word >> 24U};
}

struct alignas(8) DiagBlock {
    std::array<std::uint32_t, diag_count_> counters{};
};

struct alignas(8) LinkBlock {
    std::uint64_t magic{};
    std::uint32_t abi_version{};
    std::uint32_t struct_size{};
    ControlBlock control{};
    StatusBlock status{};
    DiagBlock diag{};
};

static_assert(sizeof(ControlBlock) == 72);
static_assert(sizeof(StatusBlock) == 240);
static_assert(diag_count_ % 2 == 0);
static_assert(sizeof(LinkBlock) == 328 + diag_count_ * 4);
static_assert(sizeof(ReportSlot) == 200);
static_assert(sizeof(ReportBlock) == 3648);
static_assert(alignof(ControlBlock) == 8);
static_assert(alignof(StatusBlock) == 8);
static_assert(alignof(ReportBlock) == 8);

[[nodiscard]] constexpr bool sequence_is_stable(const std::uint64_t sequence) noexcept {
    return (sequence & 1U) == 0U;
}

void initialize(ControlBlock& control) noexcept;
void initialize(StatusBlock& status) noexcept;
void initialize(ReportBlock& reports) noexcept;
void initialize(LinkBlock& link) noexcept;
[[nodiscard]] bool link_valid(const LinkBlock& link) noexcept;

[[nodiscard]] ErrorCode validate(const ControlBlock& control) noexcept;
[[nodiscard]] ErrorCode validate(const StatusBlock& status) noexcept;
[[nodiscard]] ErrorCode validate(const ReportBlock& reports) noexcept;

[[nodiscard]] bool push_report(ReportBlock& reports, std::string_view text) noexcept;
[[nodiscard]] std::string_view peek_report(ReportBlock& reports) noexcept;
void consume_report(ReportBlock& reports) noexcept;
[[nodiscard]] std::uint64_t dropped_reports(ReportBlock& reports) noexcept;

void set_message(StatusBlock& status, std::string_view message) noexcept;

[[nodiscard]] std::string_view state_name(RuntimeState state) noexcept;
[[nodiscard]] std::string_view mode_name(GenerationMode mode) noexcept;
[[nodiscard]] std::string_view filter_name(UpscaleFilter filter) noexcept;
[[nodiscard]] std::string_view antialiasing_name(Antialiasing kind) noexcept;

} // namespace lsfg::protocol
