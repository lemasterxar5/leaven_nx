// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "deferred.hpp"
#include "framegen/presenter.hpp"
#include "game_heap.hpp"
#include "imports.hpp"
#include "keeper.hpp"
#include "limiter.hpp"
#include "runtime_log.hpp"
#include "start_log.hpp"
#include "startup_heap.hpp"
#include "preload.hpp"
#include "link.hpp"
#include "nv_channel.hpp"
#include "nv_memory.hpp"
#include "nv_session.hpp"
#include "nvn_hooks.hpp"
#include "report.hpp"
#include "symbols.hpp"
#include "sync.hpp"

#include <lsfg/common/error.hpp>
#include <lsfg/common/profile.hpp>
#include <lsfg/common/version.hpp>

#include <switch.h>

#include <saltysd_core.h>
#include <saltysd_dynamic.h>
#include <saltysd_ipc.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

extern "C" {

u32 __nx_applet_type = AppletType_None;

void __libnx_init(void* ctx, Handle main_thread, void* saved_lr);

void __libc_init_array();

// Internal to libnx and deliberately absent from its headers, but required
// before any allocation that maps address space.
void virtmemSetup();

} // extern "C"

namespace {

// The game owns the process heap. A fixed private arena keeps the plugin from
// perturbing the allocator the game is already using.
char g_heap[0x1000];

void* g_context = nullptr;
Handle g_main_thread = 0;
void* g_saved_lr = nullptr;

// leaven_nx's profiles, then lsfg-nx's for titles recorded before.
constexpr std::array<std::string_view, 2> profile_roots{
    "sdmc:/SaltySD/plugins/leaven_nx/profiles",
    "sdmc:/SaltySD/plugins/lsfg-nx/profiles",
};
// lsfg-nx's report transport takes 3.6 KiB of SaltyNX's 4 KiB shared
// memory, which leaves NX-FPS (FPSLocker) none: a flag of its own, not
// SaltyNX's log.flag, so logging SaltyNX does not stop the limiter. The
// other files of a developer are looked for only with it: each one is a call
// to the card in the start of every game.
constexpr const char* log_flag = "sdmc:/switch/leaven_nx/report.flag";
constexpr const char* trace_flag = "sdmc:/switch/lsfg-nx/trace.flag";
constexpr const char* coexistence_flag = "sdmc:/switch/lsfg-nx/coexist.flag";
constexpr const char* imports_dump = "sdmc:/switch/lsfg-nx/imports.txt";

// Presents between pacing reports while tracing, which is a minute of a title
// running at thirty frames a second.
constexpr std::uint32_t trace_report_period = 1800;

std::array<char, lsfg::profile::max_text_size> g_profile_text{};
std::size_t g_profile_size{};
lsfg::profile::Profile g_profile{};
// The title's profile turns generation, the antialiasing or the upscaler on: only then does
// the plugin do more in the game than watch its window.
bool g_working{};
bool g_reporting_enabled{};
bool g_verbose_trace{};
bool g_run_coexistence_probe{};
std::uint32_t g_cache_files{};

[[nodiscard]] bool flag_present(const char* const path) noexcept {
    FILE* const file = SaltySDCore_fopen(path, "r");
    if (file == nullptr) {
        return false;
    }
    SaltySDCore_fclose(file);
    return true;
}

[[nodiscard]] lsfg::ErrorCode load_profile(const std::uint64_t title_id) noexcept {
    lsfg::ErrorCode result = lsfg::ErrorCode::cache_missing;
    for (const std::string_view root : profile_roots) {
        std::array<char, 128> path{};
        if (!lsfg::profile::path_for(root, title_id, path)) {
            return lsfg::ErrorCode::invalid_argument;
        }

        FILE* const file = SaltySDCore_fopen(path.data(), "rb");
        if (file == nullptr) {
            continue;
        }

        const std::size_t read
            = SaltySDCore_fread(g_profile_text.data(), 1, g_profile_text.size(), file);
        SaltySDCore_fclose(file);

        g_profile_size = read;
        result = lsfg::profile::parse({g_profile_text.data(), read}, g_profile);
        if (lsfg::succeeded(result)) {
            return result;
        }
    }
    return result;
}

// The control block the runtime starts from: the title's profile when it
// has settings, otherwise leaven_nx's defaults with generation off until
// the user enables it for this game in the overlay.
[[nodiscard]] lsfg::protocol::ControlBlock initial_control(const bool profiled) noexcept {
    lsfg::protocol::ControlBlock control{};
    if (profiled && g_profile.has_settings) {
        control = g_profile.settings;
    } else {
        control.enabled = 0;
        control.mode = lsfg::protocol::GenerationMode::automatic;
    }
    control.abi_version = lsfg::protocol::abi_version;
    control.struct_size = sizeof(lsfg::protocol::ControlBlock);
    return control;
}

// Whatever happens to the game, the refresh and FPSLocker's lock go back.
void restore_on_exit() {
    lsfg::plugin::framegen::drain();
    lsfg::plugin::limiter::release(lsfg::plugin::framegen::docked());
}

void register_exit() noexcept {
    using AtExit = int (*)(void (*)());
    const auto at_exit = reinterpret_cast<AtExit>(lsfg::plugin::symbols::function("atexit"));
    if (at_exit != nullptr) {
        static_cast<void>(at_exit(&restore_on_exit));
    }
}

// What this title imports, and how.
void report_import_survey() {
    const lsfg::plugin::imports::Survey survey = lsfg::plugin::imports::survey();
    lsfg::plugin::start_log::line(
        "lsfg-nx: %u modules, %u symbol relocations: %u glob_dat, %u jump_slot, %u other\n",
        static_cast<unsigned>(survey.modules),
        static_cast<unsigned>(survey.symbol_relocations),
        static_cast<unsigned>(survey.glob_dat),
        static_cast<unsigned>(survey.jump_slot),
        static_cast<unsigned>(survey.other_kind));

    for (std::size_t index = 0; index < survey.named; ++index) {
        lsfg::plugin::start_log::line("lsfg-nx: glob_dat import: %s\n", survey.names[index]);
    }

    for (const char* const symbol : {"nvnBootstrapLoader", "_ZN2nn2oe16GetOperationModeEv"}) {
        const lsfg::plugin::imports::Sites sites = lsfg::plugin::imports::find(symbol);
        lsfg::plugin::start_log::line(
            "lsfg-nx: %s: %u sites, %u glob_dat, %u jump_slot, %u other\n",
            symbol,
            static_cast<unsigned>(sites.count),
            static_cast<unsigned>(sites.glob_dat),
            static_cast<unsigned>(sites.jump_slot),
            static_cast<unsigned>(sites.other_kind));
    }

    if (flag_present(imports_dump)) {
        lsfg::plugin::start_log::line("lsfg-nx: import table already written\n");
    } else {
        lsfg::plugin::start_log::line(
            "lsfg-nx: import table %s\n",
            lsfg::plugin::imports::dump(imports_dump) ? "written" : "not written");
    }
}

void install_hooks() {
    // At nnMain the game's allocator may not be set up yet (Unreal sets its
    // own up inside nnMain): the plugin's allocations go to it only from the
    // game's first NVN call, see nvn::bootstrap_loader.
    lsfg::plugin::nvn::Options options{};
    options.reporting_enabled = g_reporting_enabled;
    options.run_coexistence_probe = g_run_coexistence_probe;
    options.verbose_trace = g_verbose_trace;
    options.report_every = options.verbose_trace ? trace_report_period : 0;

    // Both are for the runtime's own GPU channel: a game without one keeps
    // its driver calls as they are.
    if (g_working || g_reporting_enabled) {
        // The memory for the game's nvdrv session, before nnMain initialises it.
        const bool nv_armed = lsfg::plugin::nv_memory::arm();
        lsfg::plugin::runtime_log::line("leaven_nx: nvdrv memory %s", nv_armed ? "armed" : "not armed");
        // The game's channel opens, watched (Sparking Zero's video decoder).
        const bool channel_armed = lsfg::plugin::nv_channel::arm();
        lsfg::plugin::runtime_log::line("leaven_nx: channel watch %s", channel_armed ? "armed" : "not armed");
    }

    const lsfg::ErrorCode result = lsfg::plugin::nvn::install(options);
    lsfg::plugin::report::on_install(result);
    lsfg::plugin::link::set(lsfg::protocol::diag_install_result, static_cast<std::uint32_t>(result) + 1U);
    const std::string_view why = lsfg::error_name(result);
    lsfg::plugin::runtime_log::line("leaven_nx: NVN hooks %s (%.*s)", lsfg::succeeded(result) ? "installed" : "failed",
        static_cast<int>(why.size()), why.data());
    if (g_working) {
        lsfg::plugin::keeper::start();
    }
}

} // namespace

extern "C" void __libnx_init(void* ctx, const Handle main_thread, void* saved_lr) {
    extern char* fake_heap_start;
    extern char* fake_heap_end;

    fake_heap_start = &g_heap[0];
    fake_heap_end = &g_heap[sizeof g_heap];

    g_context = ctx;
    g_main_thread = main_thread;
    g_saved_lr = saved_lr;

    envSetup(nullptr, main_thread, reinterpret_cast<LoaderReturnFn>(saved_lr));
    virtmemSetup();
    __libc_init_array();
}

int main() {
    const std::uint64_t start = armGetSystemTick();
    const lsfg::plugin::start_log::Scope log;
    u64 title_id = 0;
    svcGetInfo(&title_id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    // Only said, never acted on.
    const u64 build_id = lsfg::plugin::start_log::on() ? SaltySD_GetBID() : 0;

    lsfg::plugin::start_log::line(
        "lsfg-nx: loaded (%s%s) tid=%016lX bid=%016lX\n",
        lsfg::version::git_revision.data(),
        lsfg::version::dirty ? "-dirty" : "",
        title_id,
        build_id);

    // The plugin's allocations go to the game's allocator once the game runs.
    if (!lsfg::plugin::game_heap::resolve()) {
        lsfg::plugin::start_log::line("leaven_nx: the game's allocator is not exported, staying out of the way\n");
        return 0;
    }
    if (lsfg::plugin::game_heap::only_set_aside()) {
        lsfg::plugin::start_log::line("leaven_nx: the game's aligned_alloc ends the game when it has nothing: "
                           "the plugin uses only the memory set aside for it\n");
    }
    // Before any of the plugin's threads and its first log line.
    lsfg::plugin::start_log::line("leaven_nx: %s\n",
        lsfg::plugin::sync::detect() ? "waits through the kernel's address arbiter"
                                     : "the game's SDK has no address arbiter, the plugin's waits sleep");

    // leaven_nx loads in every title; a profile only seeds its settings,
    // and the overlay enables generation per game.
    const lsfg::ErrorCode loaded = load_profile(title_id);
    const bool profiled = lsfg::succeeded(loaded);
    if (profiled) {
        const lsfg::ErrorCode allowed
            = lsfg::profile::check(g_profile, title_id, build_id, lsfg::profile::Targeting::strict);
        lsfg::plugin::start_log::line("leaven_nx: profile %s, %u recorded builds, this build %s\n",
            g_profile.name.data(),
            static_cast<unsigned>(g_profile.build_count),
            lsfg::succeeded(allowed) ? "recorded" : "not recorded");
    } else {
        lsfg::plugin::start_log::line("leaven_nx: no profile for this title (%s), generation off until enabled\n",
            lsfg::error_name(loaded).data());
    }

    const lsfg::protocol::ControlBlock control = initial_control(profiled);
    // A game its profile does not enable gets nothing of its memory taken:
    // no shader caches set aside, no window textures, no build later. Sifu
    // (no profile) crashed in its sound engine: the window's extra textures,
    // taken from its own heap, ran it out ("not enough memory"), and the 7 MB
    // the attempts took stayed with the plugin. Turned on from the overlay,
    // generation asks for the profile to be saved and the game restarted.
    // The rest of the plugin stays out of such a game too: no thread, no lock
    // around its queues' calls, nothing on its driver's session or channels.
    // The antialiasing and the upscaler work without generation as well: the
    // same plugin with no shader caches and fewer window textures.
    const bool wanted_generation = profiled && control.enabled != 0;
    const bool wanted_smoothing = profiled && control.antialiasing != lsfg::protocol::Antialiasing::off;
    const auto upscales = [](const lsfg::protocol::UpscaleSettings& settings) noexcept {
        return settings.mode != lsfg::protocol::UpscaleMode::off;
    };
    const bool wanted_upscaling = profiled && (upscales(control.upscale_docked) || upscales(control.upscale_handheld));
    // One whose last start went wrong with all this starts as a game with
    // everything off: nothing of its is touched.
    const bool kept_out = (wanted_generation || wanted_smoothing || wanted_upscaling)
        && lsfg::plugin::keeper::keep_out(title_id, {g_profile_text.data(), g_profile_size});
    const bool generating = wanted_generation && !kept_out;
    const bool smoothing = wanted_smoothing && !kept_out;
    const bool upscaling = wanted_upscaling && !kept_out;
    const bool working = generating || smoothing || upscaling;
    g_working = working;
    lsfg::plugin::framegen::seed(control);
    lsfg::plugin::framegen::seed_start(generating, smoothing || upscaling);
    lsfg::plugin::framegen::seed_window_textures(working ? g_profile.presentation.window_textures
                                                         : lsfg::profile::Presentation::window_textures_off);
    if (lsfg::plugin::link::prepare()) {
        lsfg::plugin::link::seed_control(control);
    } else {
        lsfg::plugin::start_log::line("leaven_nx: no room in SaltyNX's shared memory for the overlay's block\n");
    }
    // The overlay offers to take memory from the running game (reserve_when =
    // running) unless it is told that this one has none to map then.
    if (!lsfg::plugin::game_heap::can_map_while_running() && !lsfg::plugin::startup_heap::possible()) {
        lsfg::plugin::link::set(lsfg::protocol::diag_mapped_refused, lsfg::protocol::mapped_unavailable);
    }
    if (working) {
        register_exit();
    }
    // The shader caches, while SaltyNX's core can still read the SD card:
    // once the game runs, it may leave the plugin no session to do so.
    {
        // The memory set aside only for a game the profile enables: one where
        // nothing of the plugin's runs keeps all of its own (Animal Crossing
        // did not start with 60 MB taken; tester's report).
        const bool reserving = working;
        if (profiled && !reserving
            && (g_profile.presentation.reserve_mb != 0 || g_profile.presentation.nv_memory_mb != 0)) {
            lsfg::plugin::start_log::line("leaven_nx: %u MB not set aside: nothing is on in the profile\n",
                static_cast<unsigned>(g_profile.presentation.reserve_mb + g_profile.presentation.nv_memory_mb));
        }
        const std::size_t nv_bytes
            = reserving ? static_cast<std::size_t>(g_profile.presentation.nv_memory_mb) << 20U : 0U;
        const std::size_t amount
            = reserving ? static_cast<std::size_t>(g_profile.presentation.reserve_mb) << 20U : 0U;
        // The profile's reserve_when: a game that needs all of its memory to
        // start gets it, and gives the plugin its part once it runs. Never
        // before instead when it cannot: it would end in its start again.
        const bool running = reserving && g_profile.presentation.reserve_running;
        if (running) {
            if (g_profile.presentation.ask_game) {
                lsfg::plugin::game_heap::ask_game();
            }
            const bool can = lsfg::plugin::game_heap::map_while_running(amount);
            lsfg::plugin::start_log::line(!can ? "leaven_nx: this game maps no memory while it runs, the %u MB are not taken\n"
                    : lsfg::plugin::game_heap::maps_while_running()
                    ? "leaven_nx: up to %u MB mapped once the game runs, none set aside before\n"
                    : "leaven_nx: up to %u MB of the heap the game sets up, what it leaves of it\n",
                static_cast<unsigned>(amount >> 20U));
        }
        const std::size_t asked = running ? 0U : amount;
        // What is known so far, before the game's memory is touched.
        lsfg::plugin::start_log::write();
        lsfg::plugin::preload::set_extra(asked + nv_bytes);
        // Nor the caches' room: only a generator's build reads them.
        const unsigned files = generating
            ? lsfg::plugin::preload::load(
                  running ? lsfg::plugin::preload::least_room : lsfg::plugin::preload::usual_room)
            : 0U;
        if (!generating && asked + nv_bytes != 0) {
            lsfg::plugin::preload::reserve_extra();
        }
        std::size_t extra = 0;
        auto* reserved = static_cast<std::uint8_t*>(lsfg::plugin::preload::take_extra(extra));
        // The nvdrv session's part first (page aligned, as the reservation's
        // end of the caches is), the rest to the pool.
        if (nv_bytes != 0 && reserved != nullptr && extra > nv_bytes) {
            lsfg::plugin::nv_memory::set_region(reserved, nv_bytes);
            lsfg::plugin::start_log::line("leaven_nx: %u KiB set aside for the game's nvdrv session\n",
                static_cast<unsigned>(nv_bytes >> 10));
            reserved += nv_bytes;
            extra -= nv_bytes;
        }
        // The profile's ask_game: the rest from the game's own allocator.
        if (asked != 0 && g_profile.presentation.ask_game) {
            lsfg::plugin::game_heap::ask_game();
            lsfg::plugin::start_log::line("leaven_nx: the game is asked for what the %u MB set aside lack\n",
                static_cast<unsigned>(asked >> 20U));
        }
        lsfg::plugin::game_heap::donate(reserved, extra, asked != 0 && extra >= asked);
        g_cache_files = files;
        lsfg::plugin::link::set(lsfg::protocol::diag_preload_kib,
            static_cast<std::uint32_t>(lsfg::plugin::preload::bytes() >> 10)
                | (std::min(lsfg::plugin::preload::milliseconds(), lsfg::protocol::start_time_mask)
                    << lsfg::protocol::start_time_shift)
                | (lsfg::plugin::preload::from_pack() ? lsfg::protocol::start_from_pack : 0U));
        lsfg::plugin::start_log::line("leaven_nx: %u shader cache files read into memory (%u KiB) in %u ms, %s\n", files,
            static_cast<unsigned>(lsfg::plugin::preload::bytes() >> 10),
            static_cast<unsigned>(lsfg::plugin::preload::milliseconds()),
            lsfg::plugin::preload::from_pack() ? "from the single file" : "one by one");
    }
    // The runtime's own log while the game runs, with SaltyNX's log.flag. Its
    // thread asks for a session of the process, which has one to itself (the
    // game's to sm:): not in a game with nothing to log.
    lsfg::plugin::runtime_log::enable(working && lsfg::plugin::start_log::on());
    lsfg::plugin::runtime_log::line("leaven_nx: runtime log for %016llX", static_cast<unsigned long long>(title_id));

    // NX-FPS starts after the plugins: map the shared memory now, while the
    // core's session is ours, and look for its block when it is needed.
    lsfg::plugin::start_log::line("leaven_nx: SaltyNX's shared memory %s\n",
        lsfg::plugin::limiter::map() ? "mapped" : "unavailable, the runtime sets the refresh itself");

    g_reporting_enabled = flag_present(log_flag);
    g_verbose_trace = g_reporting_enabled && flag_present(trace_flag);

    if (g_reporting_enabled && !lsfg::plugin::report::prepare_shared_transport()) {
        lsfg::plugin::start_log::line("lsfg-nx: shared report transport unavailable\n");
        g_reporting_enabled = false;
    } else if (g_reporting_enabled) {
        lsfg::plugin::start_log::line("lsfg-nx: shared report transport ready\n");
    }

    // The runtime's deko3d device shares the game's nvdrv session.
    if (working || g_reporting_enabled) {
        const lsfg::plugin::nv_session::ArmResult capture = lsfg::plugin::nv_session::arm();
        lsfg::plugin::start_log::line("leaven_nx: nvdrv capture %s value=0x%08x\n",
            capture.armed ? "armed" : "unavailable",
            static_cast<unsigned>(capture.value));
    } else {
        lsfg::plugin::start_log::line("leaven_nx: nothing is on for this run, the game's window is only watched\n");
    }
    g_run_coexistence_probe = g_reporting_enabled && flag_present(coexistence_flag);

    if (g_reporting_enabled) {
        report_import_survey();
    }

    if (!lsfg::plugin::deferred::arm(&install_hooks)) {
        lsfg::plugin::start_log::line("lsfg-nx: no deferred install point in this title\n");
    }

    const auto waited = static_cast<std::uint32_t>(armTicksToNs(armGetSystemTick() - start) / 1'000'000U);
    lsfg::plugin::link::set(lsfg::protocol::diag_preload_files,
        g_cache_files | (std::min(waited, lsfg::protocol::start_time_mask) << lsfg::protocol::start_time_shift));
    lsfg::plugin::start_log::line("leaven_nx: the game waited %u ms for the plugin's start\n", static_cast<unsigned>(waited));
    return 0;
}
