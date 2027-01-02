// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// leaven_nx's pages in the overlay: the upscaler, one page for dock and
// handheld, and "Advanced" with the rest, a page for each subject (image
// quality, pacing, memory, optimizations, troubleshooting), and saving it
// all as the game's profile.
// main.cpp has the main page, and maps SaltyNX's shared memory as
// _sharedmemory before including this.

#include "clocks.hpp"
#include "memory_bar.hpp"
#include "status_panel.hpp"
#include "thread_check.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/common/profile.hpp>
#include <lsfg/common/protocol.hpp>
#include <lsfg/common/start_guard.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

#include "gpu_services.hpp"

namespace leaven_nx {

namespace protocol = lsfg::protocol;
using lsfg::language::format;
using lsfg::language::said;
using lsfg::language::tr;

inline protocol::ControlBlock g_control{};
// The process of the game g_control was read from: each start has its own.
inline std::uint64_t g_control_process = 0;

// A setting of "Advanced" changed and not saved to the game's profile yet:
// looked at again with the profile itself each time a page reads the settings.
inline bool g_unsaved = false;

// The process of the game that is open, 0 with none.
inline std::uint64_t game_process() {
    std::uint64_t process = 0;
    return R_SUCCEEDED(pmdmntGetApplicationProcessId(&process)) ? process : 0;
}

// The runtime reserves the block in SaltyNX's shared memory; find it by magic.
inline protocol::LinkBlock* link() {
    const auto base = reinterpret_cast<std::uintptr_t>(shmemGetAddr(&_sharedmemory));
    if (base == 0) {
        return nullptr;
    }
    for (std::size_t offset = 0; offset + sizeof(protocol::LinkBlock) <= 0x1000; offset += alignof(protocol::LinkBlock)) {
        auto* const block = reinterpret_cast<protocol::LinkBlock*>(base + offset);
        if (block->magic == protocol::link_magic && protocol::link_valid(*block)) {
            return block;
        }
    }
    return nullptr;
}

template <typename Block>
inline bool read_block(Block& source, Block& out) {
    std::atomic_ref<std::uint64_t> sequence{source.sequence};
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint64_t before = sequence.load(std::memory_order_acquire);
        if (!protocol::sequence_is_stable(before)) {
            continue;
        }
        Block copy;
        std::memcpy(&copy, &source, sizeof(copy));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sequence.load(std::memory_order_relaxed) == before) {
            out = copy;
            return true;
        }
    }
    return false;
}

inline bool read_status(protocol::StatusBlock& out) {
    protocol::LinkBlock* const block = link();
    return block != nullptr && read_block(block->status, out);
}

inline void load_control() {
    protocol::LinkBlock* const block = link();
    if (block != nullptr && read_block(block->control, g_control)) {
        g_control_process = game_process();
    }
}

// Frames until a setting still being chosen is published (0: none waits).
inline std::uint32_t g_push_in = 0;

// Publishes g_control with the seqlock the runtime reads. All of it goes, so
// never what was read from another start of a game: those settings would
// replace every one of this game's profile.
inline void push_control() {
    g_push_in = 0;
    protocol::LinkBlock* const block = link();
    if (block == nullptr || game_process() != g_control_process || !lsfg::succeeded(protocol::validate(g_control))) {
        return;
    }
    std::atomic_ref<std::uint64_t> sequence{block->control.sequence};
    const std::uint64_t at = sequence.load(std::memory_order_relaxed) | 1U;
    sequence.store(at, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    protocol::ControlBlock copy = g_control;
    copy.sequence = at;
    std::memcpy(&block->control, &copy, sizeof(copy));
    std::atomic_thread_fence(std::memory_order_release);
    sequence.store(at + 1U, std::memory_order_release);
}

inline constexpr const char* profiles_root = "sdmc:/SaltySD/plugins/leaven_nx/profiles";

// A title's profile file, its folder made when make is set.
inline void profile_path(const std::uint64_t title_id, char (&path)[160], const bool make) {
    char directory[128];
    std::snprintf(directory, sizeof(directory), "%s/%016lX", profiles_root, title_id);
    if (make) {
        mkdir("sdmc:/SaltySD/plugins/leaven_nx", 0777);
        mkdir(profiles_root, 0777);
        mkdir(directory, 0777);
    }
    std::snprintf(path, sizeof(path), "%s/profile.ini", directory);
}

// The profile's text into existing: its size, 0 without a file, false when
// it does not fit.
inline char g_profile_text[4096];
inline bool read_profile(const char* const path, std::size_t& size) {
    size = 0;
    FILE* const in = std::fopen(path, "rb");
    if (in == nullptr) {
        return true;
    }
    size = std::fread(g_profile_text, 1, sizeof(g_profile_text), in);
    std::fclose(in);
    return size < sizeof(g_profile_text);
}

inline bool write_file(const char* const path, const char* const text, const std::size_t size) {
    FILE* const file = std::fopen(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(text, 1, size, file) == size;
    std::fclose(file);
    return written;
}

// Writes the game's profile: leaven_nx's settings for this title.
inline bool save_profile(const std::uint64_t title_id) {
    char path[160];
    profile_path(title_id, path, true);
    // The shipped profile's [title], [builds] and [presentation] stay.
    std::size_t existing_size = 0;
    if (!read_profile(path, existing_size)) {
        return false;
    }
    static char text[8192];
    const std::size_t size = lsfg::profile::merge_settings(
        std::string_view{g_profile_text, existing_size}, title_id, g_control, text, sizeof(text));
    if (size >= sizeof(text) || !write_file(path, text, size)) {
        return false;
    }
    g_unsaved = false;
    return true;
}

// Some of the settings changed in the game's profile, the rest of it as it
// was: what the main page and the upscaler's save, and not what is being
// tried in "Advanced", which has its own "Save to this game's profile".
template <typename Change>
inline bool change_profile(const std::uint64_t title_id, const Change change) {
    char path[160];
    profile_path(title_id, path, true);
    std::size_t existing_size = 0;
    if (!read_profile(path, existing_size)) {
        return false;
    }
    const std::string_view existing{g_profile_text, existing_size};
    static lsfg::profile::Profile parsed;
    parsed = lsfg::profile::Profile{};
    // One it cannot read is left as it is, not written over.
    if (existing_size != 0 && !lsfg::succeeded(lsfg::profile::parse(existing, parsed))) {
        return false;
    }
    // Without settings of its own (a game never turned on): the defaults.
    protocol::ControlBlock settings = parsed.has_settings ? parsed.settings : protocol::ControlBlock{};
    settings.mode = protocol::GenerationMode::x2_base60;
    change(settings);
    static char text[8192];
    const std::size_t size = lsfg::profile::merge_settings(existing, title_id, settings, text, sizeof(text));
    return size < sizeof(text) && write_file(path, text, size);
}

// What a game's profile gives it, as its next start would read it.
inline bool saved_settings(const std::uint64_t title_id, protocol::ControlBlock& out) {
    char path[160];
    profile_path(title_id, path, false);
    std::size_t size = 0;
    if (!read_profile(path, size)) {
        return false;
    }
    static lsfg::profile::Profile parsed;
    parsed = lsfg::profile::Profile{};
    if (size != 0 && !lsfg::succeeded(lsfg::profile::parse(std::string_view{g_profile_text, size}, parsed))) {
        return false;
    }
    out = parsed.has_settings ? parsed.settings : protocol::ControlBlock{};
    return true;
}

// Whether what the game runs with is not what its profile has, in what a
// profile keeps: the two are compared as they would be written. Also true in
// an overlay opened again after the one that changed it was closed.
inline void look_for_unsaved(const std::uint64_t title_id) {
    protocol::ControlBlock saved;
    if (!saved_settings(title_id, saved)) {
        return;
    }
    static char now[4096];
    static char then[4096];
    protocol::ControlBlock running = g_control;
    running.mode = saved.mode = protocol::GenerationMode::x2_base60;
    const std::size_t size = lsfg::profile::write_settings(running, now, sizeof(now));
    g_unsaved = size != lsfg::profile::write_settings(saved, then, sizeof(then)) || size >= sizeof(now)
        || std::memcmp(now, then, size) != 0;
}

// The open game's settings as its profile has them, from now on.
inline bool back_to_saved(const std::uint64_t title_id) {
    protocol::ControlBlock saved;
    if (!saved_settings(title_id, saved)) {
        return false;
    }
    // Not the profile's: what each run has of its own.
    saved.abi_version = g_control.abi_version;
    saved.struct_size = g_control.struct_size;
    saved.reset_history_counter = g_control.reset_history_counter;
    saved.mode = protocol::GenerationMode::x2_base60;
    g_control = saved;
    push_control();
    g_unsaved = false;
    return true;
}

// The game's file of its last start (lsfg/common/start_guard.hpp): why the
// plugin stays out of it, if it does.
inline void start_path(const std::uint64_t title_id, char (&path)[160]) {
    std::snprintf(path, sizeof(path), "%s/%016lX/%s", profiles_root, title_id, lsfg::start_guard::file_name.data());
}
inline lsfg::start_guard::Kept kept_out(const std::uint64_t title_id) {
    char path[160];
    start_path(title_id, path);
    FILE* const file = std::fopen(path, "rb");
    if (file == nullptr) {
        return lsfg::start_guard::Kept::no;
    }
    char text[256];
    const std::size_t size = std::fread(text, 1, sizeof(text), file);
    std::fclose(file);
    return lsfg::start_guard::parse({text, size}).kept;
}
// From its next start the plugin is in the game again.
inline bool let_in(const std::uint64_t title_id) {
    char path[160];
    start_path(title_id, path);
    return std::remove(path) == 0;
}

// Generation on or off in the open game, now and from its next start.
inline bool turn_generation(const std::uint64_t title_id, const bool on) {
    g_control.enabled = on ? 1 : 0;
    g_control.mode = protocol::GenerationMode::x2_base60;
    push_control();
    return change_profile(title_id, [on](protocol::ControlBlock& settings) { settings.enabled = on ? 1 : 0; });
}

// ---- small helpers for cycling values ---------------------------------

template <typename T, std::size_t N>
inline T next_of(const T value, const T (&values)[N]) {
    for (std::size_t index = 0; index < N; ++index) {
        if (values[index] == value) {
            return values[(index + 1) % N];
        }
    }
    return values[0];
}

template <typename T, std::size_t N>
inline T previous_of(const T value, const T (&values)[N]) {
    for (std::size_t index = 0; index < N; ++index) {
        if (values[index] == value) {
            return values[(index + N - 1) % N];
        }
    }
    return values[0];
}

// ---- the memory set aside per game (the profile's reserve_mb) ------------

// The values the overlay cycles through, in MB (0: none).
inline constexpr std::uint32_t reserve_steps[] = {0, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 112, 128};
// The most to take from the running game when nothing says how much: the
// plugin takes what it needs of it, and always leaves the game some.
inline constexpr std::uint32_t running_reserve = 64;

// Whether the upscaler is on, docked or handheld.
inline bool upscales(const protocol::ControlBlock& settings) {
    return settings.upscale_docked.mode != protocol::UpscaleMode::off
        || settings.upscale_handheld.mode != protocol::UpscaleMode::off;
}

// What a title's profile sets aside, and its name when it has one.
struct ProfileReserve {
    std::uint32_t mb{};
    // Taken from the running game, mb at the most, not set aside before it
    // starts (reserve_when = running).
    bool running{};
    bool enabled{};  // generation, the antialiasing or the upscaler: the plugin does something in it
    bool readable{};
    char name[64]{};
};

inline ProfileReserve profile_reserve(const std::uint64_t title_id) {
    ProfileReserve out;
    char path[160];
    profile_path(title_id, path, false);
    std::size_t size = 0;
    if (!read_profile(path, size) || size == 0) {
        return out;
    }
    static lsfg::profile::Profile parsed;
    parsed = lsfg::profile::Profile{};
    if (!lsfg::succeeded(lsfg::profile::parse(std::string_view{g_profile_text, size}, parsed))) {
        return out;
    }
    out.readable = true;
    out.mb = parsed.presentation.reserve_mb;
    out.running = out.mb != 0 && parsed.presentation.reserve_running;
    out.enabled = parsed.has_settings
        && (parsed.settings.enabled != 0 || parsed.settings.antialiasing != protocol::Antialiasing::off
            || upscales(parsed.settings));
    const std::string_view name = parsed.name_view();
    std::snprintf(out.name, sizeof(out.name), "%.*s", static_cast<int>(name.size()), name.data());
    return out;
}

// The title's reserve set to mb, taken from the running game or before it
// starts, the rest of its profile as it was.
inline bool set_profile_reserve(const std::uint64_t title_id, const std::uint32_t mb, const bool running) {
    char path[160];
    profile_path(title_id, path, true);
    std::size_t existing_size = 0;
    if (!read_profile(path, existing_size)) {
        return false;
    }
    static char text[8192];
    const std::size_t size = lsfg::profile::with_reserve(
        std::string_view{g_profile_text, existing_size}, title_id, mb, running, text, sizeof(text));
    return size < sizeof(text) && write_file(path, text, size);
}

// The step after mb (to Off past the last), or before it (none below Off).
// From the running game the steps have no Off: the toggle is that, and the
// step after it would be set aside before the start.
inline std::uint32_t reserve_step(const std::uint32_t mb, const bool up, const bool running) {
    const std::uint32_t first = reserve_steps[running ? 1 : 0];
    if (up) {
        for (const std::uint32_t step : reserve_steps) {
            if (step > mb) {
                return step;
            }
        }
        return first;
    }
    std::uint32_t below = first;
    for (const std::uint32_t step : reserve_steps) {
        if (step > first && step < mb) {
            below = step;
        }
    }
    return below;
}

inline std::string reserve_text(const std::uint32_t mb, const bool running = false) {
    return mb == 0 ? std::string(tr("Off")) : format(running ? tr("up to %u MB") : tr("%u MB"), static_cast<unsigned>(mb));
}

// What came of it in the game that is open, from its plugin.
inline std::string running_result(const protocol::LinkBlock* const plugin) {
    if (plugin == nullptr) {
        return {};
    }
    const std::uint32_t taken = plugin->diag.counters[protocol::diag_mapped_kib] >> 10U;
    if (taken != 0) {
        return format(tr(", %u taken"), static_cast<unsigned>(taken));
    }
    switch (plugin->diag.counters[protocol::diag_mapped_refused]) {
    case protocol::mapped_unavailable:
        return tr(", not in this game");
    case protocol::mapped_game_keeps:
        return tr(", the game has none left");
    default:
        return {};
    }
}

// A title's memory in two list items: how much, A up and Y down through
// reserve_steps, and whether it comes from the running game instead of being
// set aside before it starts. Each press is written to the title's profile;
// with save, the game's settings are saved too (the memory is taken only for
// a game whose profile enables generation).
struct ReserveItems {
    std::uint64_t title_id{};
    bool save{};
    tsl::elm::ListItem* amount{};
    tsl::elm::ToggleListItem* toggle{};  // null where the game cannot
    // What the plugin says it lacks; and what each way had when the other was
    // chosen here, to go back to.
    std::uint32_t asked{};
    std::uint32_t at_start{};
    std::uint32_t while_running{};

    bool set(const std::uint32_t mb, const bool running) {
        const bool done = (!save || save_profile(title_id)) && set_profile_reserve(title_id, mb, running);
        amount->setValue(done ? format(tr("%s, restart the game"), reserve_text(mb, running).c_str()) : std::string(tr("Failed")));
        if (toggle != nullptr) {
            toggle->setState(profile_reserve(title_id).running);
        }
        return done;
    }

    void turn(const bool on) {
        const ProfileReserve now = profile_reserve(title_id);
        if (on) {
            at_start = now.running ? at_start : now.mb;
            set(while_running != 0 ? while_running : now.mb != 0 ? now.mb : asked != 0 ? asked : running_reserve, true);
        } else {
            // Not the same amount set aside before the start, unless it was
            // so: Tears of the Kingdom does not start with it.
            while_running = now.running ? now.mb : while_running;
            set(at_start, false);
        }
    }
};

// plugin: the open game's, when the title is that game.
inline std::shared_ptr<ReserveItems> add_reserve_items(tsl::elm::List* const list, const std::uint64_t title_id,
    const bool save, const protocol::LinkBlock* const plugin) {
    const ProfileReserve now = profile_reserve(title_id);
    const auto items = std::make_shared<ReserveItems>();
    items->title_id = title_id;
    items->save = save;
    items->amount = new tsl::elm::ListItem(tr("Set aside for this game"),
        reserve_text(now.mb, now.running) + (now.running ? running_result(plugin) : std::string{}));
    items->amount->setClickListener([items](const u64 keys) {
        const bool up = (keys & HidNpadButton_A) != 0;
        if (!up && (keys & HidNpadButton_Y) == 0) {
            return false;
        }
        const ProfileReserve before = profile_reserve(items->title_id);
        items->set(reserve_step(before.mb, up, before.running), before.running);
        return true;
    });
    list->addItem(items->amount);

    const char* const label = tr("Take it from the running game");
    if (!now.running && plugin != nullptr
        && plugin->diag.counters[protocol::diag_mapped_refused] == protocol::mapped_unavailable) {
        auto* const cannot = new tsl::elm::ListItem(label);
        cannot->setValue(tr("Not in this game"), true);
        list->addItem(cannot);
        return items;
    }
    items->toggle = new tsl::elm::ToggleListItem(label, now.running);
    items->toggle->setStateChangedListener([items](const bool on) { items->turn(on); });
    list->addItem(items->toggle);
    return items;
}

inline std::string number_or(const unsigned value, const char* const zero) {
    return value == 0 ? std::string(zero) : std::to_string(value);
}

inline const char* preset_name(const protocol::QualityPreset preset) {
    switch (preset) {
    case protocol::QualityPreset::performance:
        return tr("Performance");
    case protocol::QualityPreset::balanced:
        return tr("Balanced");
    case protocol::QualityPreset::conservative:
        return tr("Conservative");
    }
    return "?";
}

inline const char* upscale_mode_name(const protocol::UpscaleMode mode) {
    switch (mode) {
    case protocol::UpscaleMode::off:
        return tr("Off");
    case protocol::UpscaleMode::automatic:
        return tr("Auto");
    case protocol::UpscaleMode::always:
        return tr("Always");
    }
    return "?";
}

// The upscaler's mode, and why it does not run without generation when it
// cannot.
inline const char* upscale_left_out(const std::uint32_t flags) {
    return (flags & protocol::status_upscale_off_at_start) != 0 ? tr(" (restart the game)")
        : (flags & protocol::status_upscale_no_memory) != 0     ? tr(" (no memory)")
        : (flags & protocol::status_upscale_no_format) != 0     ? tr(" (not in this game)")
                                                                 : "";
}
inline std::string upscale_text(const protocol::UpscaleMode mode) {
    std::string text(upscale_mode_name(mode));
    protocol::StatusBlock status;
    if (mode != protocol::UpscaleMode::off && read_status(status)) {
        text += upscale_left_out(status.flags);
    }
    return text;
}

// The antialiasing asked for, and why it does not run when it cannot.
inline std::string antialiasing_text() {
    if (g_control.antialiasing == protocol::Antialiasing::off) {
        return tr("Off");
    }
    std::string text(protocol::antialiasing_name(g_control.antialiasing));
    protocol::StatusBlock status;
    if (read_status(status)) {
        if ((status.flags & protocol::status_antialiasing_off_at_start) != 0) {
            text += tr(" (restart the game)");
        } else if ((status.flags & protocol::status_antialiasing_no_memory) != 0) {
            text += tr(" (no memory)");
        } else if ((status.flags & protocol::status_antialiasing_no_format) != 0) {
            text += tr(" (not in this game)");
        }
    }
    return text;
}

inline const char* state_text(const protocol::RuntimeState state) {
    switch (state) {
    case protocol::RuntimeState::unavailable:
        return tr("unavailable");
    case protocol::RuntimeState::bypass:
        return tr("off");
    case protocol::RuntimeState::warming:
        return tr("warming up");
    case protocol::RuntimeState::active:
        return tr("generating");
    case protocol::RuntimeState::degraded:
        return tr("degraded");
    case protocol::RuntimeState::error:
        return tr("error");
    }
    return "?";
}

// A list item that cycles a value with A.
inline tsl::elm::ListItem* cycle_item(const char* const label, std::function<std::string()> value,
    std::function<void()> next) {
    auto* const item = new tsl::elm::ListItem(label, value());
    item->setClickListener([item, value, next](const u64 keys) {
        if ((keys & HidNpadButton_A) == 0) {
            return false;
        }
        next();
        push_control();
        g_unsaved = true;
        item->setValue(value());
        return true;
    });
    return item;
}

// A list item that opens a page with A.
template <typename Page, typename... Args>
inline tsl::elm::ListItem* page_item(const char* const label, const Args... args) {
    auto* const item = new tsl::elm::ListItem(label, ult::DROPDOWN_SYMBOL);
    item->setClickListener([args...](const u64 keys) {
        if ((keys & HidNpadButton_A) == 0) {
            return false;
        }
        tsl::changeTo<Page>(args...);
        return true;
    });
    return item;
}

// Published now if a setting waits: the overlay goes out of sight.
inline void push_waiting() {
    if (g_push_in != 0) {
        push_control();
    }
}

// The generator's height, A for the next and Y for the one before, published
// a second after the last press: each one published makes the generator
// again, and going past 900 to reach 540 made it at 900 too. None chosen
// shows the default's.
inline tsl::elm::ListItem* height_item(const char* const label, std::uint16_t& height, const bool docked) {
    const auto lines = [&height, docked] {
        return static_cast<std::uint16_t>(lsfg::policy::generator_max_height(
            docked, docked ? height : 0U, docked ? 0U : height, g_control.max_height));
    };
    const auto text = [lines] { return std::to_string(lines()); };
    auto* const item = new tsl::elm::ListItem(label, text());
    item->setClickListener([item, lines, text, &height, docked](const u64 keys) {
        if ((keys & (HidNpadButton_A | HidNpadButton_Y)) == 0) {
            return false;
        }
        static constexpr std::uint16_t in_dock[] = {360, 480, 512, 540, 720, 900, 1080};
        static constexpr std::uint16_t in_hand[] = {360, 480, 512, 540, 720};
        const auto step = [&](const auto& heights) {
            height = (keys & HidNpadButton_A) != 0 ? next_of(lines(), heights) : previous_of(lines(), heights);
        };
        if (docked) {
            step(in_dock);
        } else {
            step(in_hand);
        }
        g_push_in = 60;
        g_unsaved = true;
        item->setValue(text());
        return true;
    });
    return item;
}

// The memory bar (left less, right more), published a second after it stops
// moving: every value on the way would make the generator again.
inline tsl::elm::Element* memory_bar_item() {
    const std::vector<std::uint16_t> stops = memory_bar::stops(g_control.memory_mb);
    std::vector<std::string> names;
    for (const std::uint16_t mb : stops) {
        names.push_back(memory_bar::name(mb));
    }
    auto* const bar = new tsl::elm::NamedStepTrackBarV2(
        tr("Memory for the generator"), "", names, nullptr, nullptr, {}, "", true);
    bar->setSimpleCallback([stops](s16, const s16 index) {
        if (index < 0 || static_cast<std::size_t>(index) >= stops.size()) {
            return;
        }
        const std::uint16_t mb = stops[static_cast<std::size_t>(index)];
        if (mb != g_control.memory_mb) {
            g_control.memory_mb = mb;
            g_push_in = 60;
            g_unsaved = true;
        }
    });
    const auto at = std::find(stops.begin(), stops.end(), g_control.memory_mb);
    bar->setProgress(static_cast<u8>(at - stops.begin()));
    return bar;
}

inline tsl::elm::ToggleListItem* toggle_item(const char* const label, std::uint8_t& flag) {
    auto* const item = new tsl::elm::ToggleListItem(label, flag != 0);
    item->setStateChangedListener([&flag](const bool state) {
        flag = state ? 1 : 0;
        push_control();
        g_unsaved = true;
    });
    return item;
}

inline tsl::elm::ToggleListItem* optimization_item(const char* const label, const protocol::Optimization optimization) {
    const auto bit = static_cast<std::uint32_t>(optimization);
    auto* const item = new tsl::elm::ToggleListItem(label, (g_control.optimizations & bit) != 0);
    item->setStateChangedListener([bit](const bool state) {
        g_control.optimizations = state ? (g_control.optimizations | bit) : (g_control.optimizations & ~bit);
        push_control();
        g_unsaved = true;
    });
    return item;
}

// ---- pages ----------------------------------------------------------------

inline bool write_dump(bool game_running, std::uint64_t title_id,
    const char* path = "sdmc:/switch/leaven_nx/overlay-dump.txt");

// The pages of "Advanced" share this: a setting still being chosen when the
// page closes is published then, and one that waits, on its time; and the
// dump on the card stays fresh while any of them is open.
class SettingsGui : public tsl::Gui {
public:
    explicit SettingsGui(const std::uint64_t title_id) : title_id_(title_id) {}

    ~SettingsGui() override {
        push_waiting();
    }

    void update() override {
        if (g_push_in != 0 && --g_push_in == 0) {
            push_control();
        }
        ++tick_;
        clocks::sample();
        // Not once the game is gone: the last dump is what tells why.
        if (protocol::StatusBlock status; tick_ % 120 == 0 && read_status(status)) {
            write_dump(true, title_id_);
        }
    }

protected:
    std::uint64_t title_id_;
    std::uint32_t tick_{};
};

class QualityGui : public SettingsGui {
public:
    using SettingsGui::SettingsGui;

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Image quality"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("Generated frame's height (A more, Y less)")));
        list->addItem(height_item(tr("Docked"), g_control.height_docked, true));
        list->addItem(height_item(tr("Handheld"), g_control.height_handheld, false));
        list->addItem(new tsl::elm::CategoryHeader(tr("Motion estimation")));
        list->addItem(cycle_item(tr("Preset"), [] { return std::string(preset_name(g_control.preset)); }, [] {
            static constexpr protocol::QualityPreset presets[] = {protocol::QualityPreset::performance,
                protocol::QualityPreset::balanced, protocol::QualityPreset::conservative};
            g_control.preset = next_of(g_control.preset, presets);
        }));
        list->addItem(cycle_item(tr("Flow scale"), [] { return "1/" + std::to_string(g_control.flow_denominator); }, [] {
            static constexpr std::uint8_t flows[] = {1, 2, 4};
            g_control.flow_denominator = next_of(g_control.flow_denominator, flows);
        }));
        // The game's own picture, smoothed before it is upscaled, generated
        // from and shown: FXAA or SMAA 1x. With generation off too, and saved
        // at once as that is: what is on when a game starts decides whether
        // it can run in it.
        list->addItem(new tsl::elm::CategoryHeader(tr("Jagged edges (more GPU)")));
        smoothing_ = new tsl::elm::ListItem(tr("Antialiasing"), antialiasing_text());
        smoothing_->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            static constexpr protocol::Antialiasing kinds[] = {
                protocol::Antialiasing::off, protocol::Antialiasing::fxaa, protocol::Antialiasing::smaa};
            g_control.antialiasing = next_of(g_control.antialiasing, kinds);
            push_control();
            if (!change_profile(title_id_, [](protocol::ControlBlock& settings) {
                    settings.antialiasing = g_control.antialiasing;
                })) {
                g_unsaved = true;
            }
            smoothing_->setValue(antialiasing_text());
            return true;
        });
        list->addItem(smoothing_);
        // LSFG's light form: the chain ends at the motion field, and the
        // generated frame is one draw of the two real ones along it. Off,
        // LSFG's whole chain.
        list->addItem(new tsl::elm::CategoryHeader(tr("Less GPU, slightly different image")));
        list->addItem(optimization_item(tr("Light form"), protocol::opt_light));
        // With it: a small draw first, for the motion the real frames agree
        // on where they would leave a double image.
        list->addItem(optimization_item(tr("Less ghosting"), protocol::opt_agree));
        // The generator smaller than the window: its frame scaled once, by
        // NVN's copy into the window, with no draw before it, and less
        // memory. The filter is NVN's, not the draw's: not the same bit for
        // bit.
        list->addItem(optimization_item(tr("Scale generated frame once"), protocol::opt_scale_once));
        // With it: no copy of the game's frame at the window's size, as what
        // it is for is taken from the texture the game drew it in.
        list->addItem(optimization_item(tr("Fewer copies"), protocol::opt_few_copies));
        frame->setContent(list);
        return frame;
    }

    void update() override {
        SettingsGui::update();
        // A moment after a press the plugin says whether it had room for it.
        if (tick_ % 15 == 1 && smoothing_ != nullptr) {
            if (const std::string text = antialiasing_text(); text != shown_) {
                smoothing_->setValue(text);
                shown_ = text;
            }
        }
    }

private:
    tsl::elm::ListItem* smoothing_{};
    std::string shown_;
};

class PacingGui : public SettingsGui {
public:
    using SettingsGui::SettingsGui;

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Pacing and latency"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("Pace")));
        // x2's steady pace: each real frame stays until the next pair is due,
        // the generated frame's timestamp from how long each one stays.
        auto* const steady = new tsl::elm::ToggleListItem(tr("Steady pace"), g_control.pace_as_ready == 0);
        steady->setStateChangedListener([](const bool state) {
            g_control.pace_as_ready = state ? 0 : 1;
            push_control();
            g_unsaved = true;
        });
        list->addItem(steady);
        // Under 30 real fps with the window's queue holding the pairs, the
        // game's present comes back when its pair goes on screen
        // (policy::SteadyRelease): steadier real frames, less latency.
        list->addItem(toggle_item(tr("Low latency under 30 fps"), g_control.low_latency));
        list->addItem(cycle_item(tr("Max generation time"), [] {
            const unsigned limit = g_control.max_generation_time_us / 1000U;
            return limit == 0 ? std::string(tr("Off")) : format(tr("%u ms"), limit);
        }, [] {
            static constexpr std::uint32_t limits[] = {0, 6000, 8000, 10000, 12000, 16000};
            g_control.max_generation_time_us = next_of(g_control.max_generation_time_us, limits);
        }));
        // One slot in the bridge instead of two: a steadier pace and less
        // delay; without GPU time to spare the game's present waits more.
        list->addItem(new tsl::elm::CategoryHeader(tr("Less delay (needs spare GPU)")));
        list->addItem(optimization_item(tr("One frame at a time"), protocol::opt_one_frame));
        // The second slot also from the game's memory: a game whose pool had
        // no room for it waited in its present for each generation, the GPU
        // with time to spare. One frame at a time wins over it.
        list->addItem(new tsl::elm::CategoryHeader(tr("More fps, more delay (takes game memory)")));
        list->addItem(optimization_item(tr("Room for two frames"), protocol::opt_two_frames));
        // The first, the profile's window_textures = shared only: short of
        // time, the game prepares its next frame while the last one's is
        // generated, and the GPU does not wait for it to. The second, any
        // window: the generation goes to the GPU as soon as the frame is
        // drawn, from the plugin's thread, not when the game next calls NVN.
        list->addItem(new tsl::elm::CategoryHeader(tr("Less waiting (some games only)")));
        list->addItem(optimization_item(tr("Start next frame early"), protocol::opt_early_start));
        list->addItem(optimization_item(tr("Generate at once"), protocol::opt_start_at_once));
        frame->setContent(list);
        return frame;
    }
};

// Only those that still change something: under the NVN bridge the rest of
// renut's (642-646, 648-650 and 652) are always so, or have no use.
class OptimizationsGui : public SettingsGui {
public:
    using SettingsGui::SettingsGui;

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Optimizations"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("Frame Generation (same image)")));
        // The chain's commands recorded once and called each frame.
        list->addItem(optimization_item(tr("Recorded lists"), protocol::opt_recorded));
        list->addItem(optimization_item(tr("Waves"), protocol::opt_waves));
        list->addItem(optimization_item(tr("Compute-engine waits"), protocol::opt_compute_wait));
        list->addItem(optimization_item(tr("2D blit copies"), protocol::opt_blit_copies));
        // renut's direct out under the bridge: LSFG's last pass writes the
        // generated frame's output itself, with no draw after the chain,
        // when the generator is at the window's size and the game draws all
        // of it. Checked once a game against the draw, kept if they differ
        // (the dump's "generated frame's output:" line). Off: always the draw.
        list->addItem(optimization_item(tr("Direct output"), protocol::opt_direct_out));
        list->addItem(optimization_item(tr("Base-level samplers"), protocol::opt_sampler_base_level));
        // Mako writes the real frame's output itself, with no copy of its
        // image: checked once a game against the copy, which stays if they
        // differ (the dump's "upscaler:" line). Off: always the copy.
        list->addItem(new tsl::elm::CategoryHeader(tr("Mako upscaler (same image)")));
        list->addItem(optimization_item(tr("Direct output, RGBA games"), protocol::opt_mako_direct));
        list->addItem(optimization_item(tr("Direct output, BGRA games"), protocol::opt_mako_direct_bgr));
        frame->setContent(list);
        return frame;
    }
};

// "Upscaler": one page for dock and handheld. It shows what the mode the
// console is in has, and each press sets both to it and saves it to the
// game's profile.
class UpscaleGui : public tsl::Gui {
public:
    explicit UpscaleGui(const std::uint64_t title_id) : title_id_(title_id) {
        load_control();
        protocol::StatusBlock status;
        const bool docked = read_status(status) && (status.flags & protocol::status_docked) != 0;
        settings_ = docked ? g_control.upscale_docked : g_control.upscale_handheld;
    }

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Upscaler"));
        auto* const list = new tsl::elm::List();
        list->addItem(saved_ = new tsl::elm::CategoryHeader(saved_text()));
        mode_ = add_cycle(list, tr("Mode"), [this] { return upscale_text(settings_.mode); }, [this] {
            static constexpr protocol::UpscaleMode modes[] = {
                protocol::UpscaleMode::automatic, protocol::UpscaleMode::always, protocol::UpscaleMode::off};
            settings_.mode = next_of(settings_.mode, modes);
        });
        add_cycle(list, tr("Filter"), [this] { return said(protocol::filter_name(settings_.filter)); }, [this] {
            static constexpr protocol::UpscaleFilter filters[] = {
                protocol::UpscaleFilter::mako, protocol::UpscaleFilter::fsr1, protocol::UpscaleFilter::bilinear};
            settings_.filter = next_of(settings_.filter, filters);
        });
        add_cycle(list, tr("Sharpness"), [this] { return std::to_string(settings_.sharpness_milli / 10U) + "%"; }, [this] {
            settings_.sharpness_milli = static_cast<std::uint16_t>((settings_.sharpness_milli + 100U) % 1100U);
        });
        // The areas with less contrast than this are left to a plain filter.
        add_cycle(list, tr("Skip flat areas"), [this] { return number_or(settings_.flat_milli, tr("Off")); }, [this] {
            static constexpr std::uint16_t flats[] = {0, 10, 20, 40, 60, 100};
            settings_.flat_milli = next_of(settings_.flat_milli, flats);
        });
        // For games without antialiasing: straightened before either filter.
        add_toggle(list, tr("Smooth edges (Mako, FSR 1)"), settings_.smooth_edges);
        add_toggle(list, "FP16", settings_.fp16);
        frame->setContent(list);
        return frame;
    }

    void update() override {
        // A moment after a press the plugin says whether it had room for it.
        if (++tick_ % 15 == 1 && mode_ != nullptr) {
            if (const std::string text = upscale_text(settings_.mode); text != shown_) {
                mode_->setValue(text);
                shown_ = text;
            }
        }
    }

private:
    static const char* saved_text() {
        return tr("Docked and handheld (saved by itself)");
    }

    void apply() {
        g_control.upscale_docked = g_control.upscale_handheld = settings_;
        push_control();
        const bool done = change_profile(title_id_, [this](protocol::ControlBlock& settings) {
            settings.upscale_docked = settings.upscale_handheld = settings_;
        });
        saved_->setText(done ? saved_text() : tr("Applied, but it could not be saved"));
    }

    tsl::elm::ListItem* add_cycle(tsl::elm::List* const list, const char* const label,
        std::function<std::string()> value, std::function<void()> next) {
        auto* const item = new tsl::elm::ListItem(label, value());
        item->setClickListener([this, item, value, next](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            next();
            apply();
            item->setValue(value());
            return true;
        });
        list->addItem(item);
        return item;
    }

    void add_toggle(tsl::elm::List* const list, const char* const label, std::uint8_t& flag) {
        auto* const item = new tsl::elm::ToggleListItem(label, flag != 0);
        item->setStateChangedListener([this, &flag](const bool state) {
            flag = state ? 1 : 0;
            apply();
        });
        list->addItem(item);
    }

    std::uint64_t title_id_;
    protocol::UpscaleSettings settings_{};
    tsl::elm::CategoryHeader* saved_{};
    tsl::elm::ListItem* mode_{};
    std::string shown_;
    std::uint32_t tick_{};
};

// A dump kept apart, dump-01.txt to dump-99.txt, the first name free: its
// number, 0 when none was written.
inline unsigned save_numbered_dump(const std::uint64_t title_id) {
    char path[64];
    for (unsigned number = 1; number <= 99; ++number) {
        std::snprintf(path, sizeof(path), "sdmc:/switch/leaven_nx/dump-%02u.txt", number);
        if (FILE* const taken = std::fopen(path, "rb"); taken != nullptr) {
            std::fclose(taken);
            continue;
        }
        if (!write_dump(true, title_id, path)) {
            return 0;
        }
        if (FILE* const file = std::fopen(path, "ab"); file != nullptr) {
            thread_check::write(file);
            std::fclose(file);
        }
        return number;
    }
    return 0;
}

// The docked refresh and the memory of every game, which need no game open:
// at the end of "Advanced" (main.cpp).
inline void add_console_items(tsl::elm::List* list);

class MemoryGui : public SettingsGui {
public:
    using SettingsGui::SettingsGui;

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Memory"));
        auto* const list = new tsl::elm::List();
        // Changed while the game runs: the generator is made as tall as
        // fits, and what it does not use goes back to the game.
        list->addItem(new tsl::elm::CategoryHeader(tr("While the game runs (left less, right more)")));
        list->addItem(memory_bar_item());
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            s32 at = y + 20;
            for (const auto& line : memory_) {
                renderer->drawString(line, false, x, at, 16, renderer->a(0xFFFF));
                at += 20;
            }
            renderer->drawString(tr("Too much can close the game: go up slowly"), false, x, at, 16,
                renderer->a(0xF88F));
        }), 90);
        // The memory set aside for this game at its start (reserve_mb): a
        // game whose allocator has none to spare needs it, and the plugin
        // says how much it lacked. Or taken from the game once it runs, for
        // one that does not start with less.
        list->addItem(new tsl::elm::CategoryHeader(tr("From the next start (A more, Y less)")));
        reserve_ = add_reserve_items(list, title_id_, true, link());
        suggested_ = new tsl::elm::ListItem(tr("Plugin asks for"), tr("none"));
        suggested_->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0 || needed_mb_ == 0) {
                return false;
            }
            // Before the start where nothing can be taken later (Breath of the
            // Wild), whatever was chosen: kept, it would bring nothing again.
            const protocol::LinkBlock* const plugin = link();
            const bool never_later = plugin != nullptr
                && plugin->diag.counters[protocol::diag_mapped_refused] == protocol::mapped_unavailable;
            const bool done = reserve_->set(needed_mb_, !never_later && profile_reserve(title_id_).running);
            suggested_->setValue(done ? format(tr("%s set, restart the game"), reserve_text(needed_mb_).c_str()) : std::string(tr("Failed")));
            asked_ = done;
            return true;
        });
        list->addItem(suggested_);
        frame->setContent(list);
        return frame;
    }

    void update() override {
        SettingsGui::update();
        if (tick_ % 15 != 1) {
            return;
        }
        if (const protocol::LinkBlock* const plugin = link(); plugin != nullptr) {
            memory_bar::describe(memory_, plugin->diag, g_control.memory_mb, g_control.enabled != 0);
        }
        protocol::StatusBlock status;
        if (!read_status(status)) {
            return;
        }
        // The plugin's ask, while something is on here and none was set.
        const bool on = g_control.enabled != 0 || g_control.antialiasing != protocol::Antialiasing::off
            || upscales(g_control);
        const std::uint32_t needed = on ? status.reserve_needed_mb : 0U;
        reserve_->asked = needed;
        if (!asked_ && needed != needed_mb_) {
            needed_mb_ = needed;
            suggested_->setValue(needed_mb_ == 0 ? std::string(tr("none")) : format(tr("%s (A: set)"), reserve_text(needed_mb_).c_str()));
        }
    }

private:
    memory_bar::Lines memory_{};
    std::shared_ptr<ReserveItems> reserve_;
    tsl::elm::ListItem* suggested_{};
    std::uint32_t needed_mb_{};
    bool asked_{};
};

class TroubleshootingGui : public SettingsGui {
public:
    using SettingsGui::SettingsGui;

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Troubleshooting"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            s32 at = y + 20;
            for (const auto& line : status_) {
                renderer->drawString(line, false, x, at, 16, renderer->a(0xFFFF));
                at += 20;
            }
        }), 152);
        auto* const dump = new tsl::elm::ListItem(tr("Save a dump now"), "\uE0E0");
        dump->setClickListener([this, dump](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            const unsigned number = save_numbered_dump(title_id_);
            dump->setValue(number != 0 ? format(tr("Saved: dump %u"), number) : std::string(tr("Not saved")));
            return true;
        });
        list->addItem(dump);
        list->addItem(new tsl::elm::CategoryHeader(tr("If the picture looks wrong")));
        list->addItem(toggle_item(tr("Emergency bypass"), g_control.emergency_bypass));
        list->addItem(new tsl::elm::CategoryHeader(tr("Tests")));
        // Every image shown is a generated one, so a capture shows them.
        auto* const only = new tsl::elm::ToggleListItem(tr("Show generated frames only"),
            g_control.debug_view == protocol::DebugView::generated_only);
        only->setStateChangedListener([](const bool state) {
            g_control.debug_view = state ? protocol::DebugView::generated_only : protocol::DebugView::none;
            push_control();
            g_unsaved = true;
        });
        list->addItem(only);
        // renut_lsfg_check: one frame's chain twice, compared byte for byte.
        list->addItem(cycle_item(tr("A/B check"), [] {
            const unsigned period = g_control.check_period_s;
            return period == 0 ? std::string(tr("Off")) : format(tr("%u s"), period);
        }, [] {
            static constexpr std::uint16_t periods[] = {0, 5, 10, 30};
            g_control.check_period_s = next_of(g_control.check_period_s, periods);
        }));
        frame->setContent(list);
        return frame;
    }

    void update() override {
        SettingsGui::update();
        if (tick_ % 15 != 1) {
            return;
        }
        protocol::StatusBlock status;
        if (!read_status(status)) {
            std::snprintf(status_[0], sizeof(status_[0]), "%s", tr("Runtime: not answering"));
            for (std::size_t index = 1; index < std::size(status_); ++index) {
                status_[index][0] = '\0';
            }
            return;
        }
        std::snprintf(status_[0], sizeof(status_[0]), "%s, %s, %s", state_text(status.state),
            said(protocol::mode_name(status.active_mode)).c_str(), (status.flags & protocol::status_docked) != 0 ? tr("docked") : tr("handheld"));
        // Generated frames counted apart; presented is NX-FPS's count, which
        // takes in every frame that reaches the display, the generated too.
        std::snprintf(status_[1], sizeof(status_[1]), tr("Real %.1f + gen %.1f = %.1f fps, %u Hz"),
            static_cast<double>(status.real_fps_millis) / 1000.0,
            static_cast<double>(status.generated_fps_millis) / 1000.0,
            static_cast<double>(status.present_fps_millis) / 1000.0, static_cast<unsigned>(status.output_refresh_hz));
        // Averages of about the last 128 real frames when the plugin has them
        // (a single frame's time swings with the game's own GPU work).
        const protocol::LinkBlock* const averages = link();
        const auto average = [averages](const protocol::DiagCounter counter, const std::uint32_t last) {
            const std::uint32_t value = averages != nullptr ? averages->diag.counters[counter] : 0U;
            return value != 0 ? value : last;
        };
        const auto ms = [](const std::uint32_t us) { return static_cast<double>(us) / 1000.0; };
        std::snprintf(status_[2], sizeof(status_[2]), tr("Gen %.2f ms (max %.2f) at %ux%u"),
            ms(average(protocol::diag_gpu_chain_avg_us, status.generation_time_avg_us)),
            ms(status.generation_time_max_us), static_cast<unsigned>(status.generator_width),
            static_cast<unsigned>(status.generator_height));
        // all: the plugin's whole GPU list per real frame (Mako, LSFG and the
        // copies), what to compare an option on and off with.
        std::snprintf(status_[3], sizeof(status_[3]), tr("All %.2f ms, %u barriers"),
            ms(average(protocol::diag_gpu_list_avg_us, 0U)), static_cast<unsigned>(status.barriers_per_frame));
        if (status.checks != 0) {
            const std::size_t used = std::strlen(status_[3]);
            std::snprintf(status_[3] + used, sizeof(status_[3]) - used, tr(", A/B %u/%u same"),
                static_cast<unsigned>(status.checks - status.check_failures), static_cast<unsigned>(status.checks));
        }
        status_[5][0] = status_[6][0] = '\0';
        if ((status.flags & protocol::status_upscale_active) != 0) {
            std::snprintf(status_[4], sizeof(status_[4]), tr("%s%s from %ux%u, %.2f ms%s"),
                said(protocol::filter_name(status.upscale_filter)).c_str(),
                (status.flags & protocol::status_smooth_edges) != 0 ? tr(" edges")
                : (status.flags & protocol::status_mako_fp16) != 0  ? " FP16"
                                                                    : "",
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                ms(average(protocol::diag_gpu_mako_avg_us, status.upscale_time_us)),
                (status.flags & protocol::status_mako_output) != 0 ? tr(", no copy") : "");
        } else if (status.message_view().empty() && status.active_mode != protocol::GenerationMode::off) {
            // How the generated frame reached its output.
            std::snprintf(status_[4], sizeof(status_[4]), tr("Generated frame %s"),
                (status.flags & protocol::status_lsfg_output) != 0 ? tr("stored by LSFG (no draw)") : tr("drawn"));
        } else {
            // The plugin's message, in up to three lines.
            const std::vector<std::string> lines = lsfg::language::wrap(said(status.message_view()), 38.0F,
                [](const std::string_view letter) { return static_cast<float>(lsfg::language::columns(letter)); });
            for (std::size_t index = 0; index < 3U; ++index) {
                std::snprintf(status_[4 + index], sizeof(status_[4]), "%s", index < lines.size() ? lines[index].c_str() : "");
            }
        }
        if ((status.flags & (protocol::status_fxaa | protocol::status_smaa)) != 0 && status_[5][0] == '\0') {
            std::snprintf(status_[5], sizeof(status_[5]), "%s %.2f ms",
                (status.flags & protocol::status_smaa) != 0 ? "SMAA" : "FXAA",
                ms(average(protocol::diag_gpu_aa_avg_us, 0U)));
        }
    }

private:
    char status_[7][192]{};
};

// "Advanced": all but what the main page and the upscaler's have, a page for
// each subject. Every setting works at once; the profile keeps them once
// they are saved here.
class AdvancedGui : public SettingsGui {
public:
    explicit AdvancedGui(const std::uint64_t title_id) : SettingsGui(title_id) {
        load_control();
        // One mode: x2, every real frame and one generated after it.
        g_control.mode = protocol::GenerationMode::x2_base60;
        look_for_unsaved(title_id);
    }

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Advanced"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("This game (changes work at once)")));
        list->addItem(page_item<QualityGui>(tr("Image quality"), title_id_));
        list->addItem(page_item<PacingGui>(tr("Pacing and latency"), title_id_));
        list->addItem(page_item<MemoryGui>(tr("Memory"), title_id_));
        list->addItem(page_item<OptimizationsGui>(tr("Optimizations"), title_id_));
        list->addItem(page_item<TroubleshootingGui>(tr("Troubleshooting"), title_id_));
        save_ = new tsl::elm::ListItem(tr("Save to this game's profile"), pending());
        shown_ = g_unsaved;
        save_->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            const bool done = save_profile(title_id_);
            save_->setValue(done ? tr("Saved") : tr("Failed"));
            shown_ = g_unsaved;
            return true;
        });
        list->addItem(save_);
        add_console_items(list);
        frame->setContent(list);
        return frame;
    }

    void update() override {
        SettingsGui::update();
        if (save_ != nullptr && g_unsaved != shown_) {
            shown_ = g_unsaved;
            save_->setValue(pending());
        }
    }

private:
    static const char* pending() {
        return g_unsaved ? tr("Not saved") : "\uE0E0";
    }

    tsl::elm::ListItem* save_{};
    bool shown_{};
};

// Every game whose profile sets memory aside, to lower or remove it with no
// game running: a game that no longer starts with it can be put right here.
class ReservesGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Memory set aside per game"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("At each game's next start (A more, Y less)")));
        std::size_t shown = 0;
        if (DIR* const directory = opendir(profiles_root); directory != nullptr) {
            while (const dirent* const entry = readdir(directory)) {
                char* end = nullptr;
                const std::uint64_t title_id = std::strtoull(entry->d_name, &end, 16);
                if (title_id == 0 || end == nullptr || *end != '\0' || std::strlen(entry->d_name) != 16) {
                    continue;
                }
                const ProfileReserve reserve = profile_reserve(title_id);
                if (reserve.mb == 0) {
                    continue;
                }
                if (shown == 64) {
                    break;
                }
                list->addItem(new tsl::elm::CategoryHeader(
                    format(reserve.enabled ? "%s" : tr("%s (generation off)"), reserve.name[0] != '\0' ? reserve.name : entry->d_name)));
                static_cast<void>(add_reserve_items(list, title_id, false, nullptr));
                ++shown;
            }
            closedir(directory);
        }
        if (shown == 0) {
            list->addItem(new tsl::elm::ListItem(tr("No game sets memory aside")));
        }
        frame->setContent(list);
        return frame;
    }
};

// What the overlay sees of the runtime, written to the SD card each time
// the main page opens: so a test on the console can be read afterwards.
inline bool write_dump(const bool game_running, const std::uint64_t title_id, const char* const path) {
    mkdir("sdmc:/switch/leaven_nx", 0777);
    FILE* const file = std::fopen(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(shmemGetAddr(&_sharedmemory));
    std::fprintf(file, "game_running %d title %016lX shmem 0x%lx\n", game_running ? 1 : 0, title_id,
        static_cast<unsigned long>(base));
    if (base != 0) {
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(base);
        // The link block, then NX-FPS's after it (its refresh fields too).
        for (std::size_t row = 0; row < 0x4a0; row += 32) {
            std::fprintf(file, "%03zx:", row);
            for (std::size_t i = 0; i < 32; ++i) {
                std::fprintf(file, " %02x", bytes[row + i]);
            }
            std::fprintf(file, "\n");
        }
        for (std::size_t offset = 0; offset + 8 <= 0x1000; offset += 8) {
            std::uint64_t magic;
            std::memcpy(&magic, bytes + offset, sizeof(magic));
            if (magic == protocol::link_magic) {
                const auto* const block = reinterpret_cast<const protocol::LinkBlock*>(bytes + offset);
                std::fprintf(file, "magic at 0x%zx: abi %u (want %u) size %u (want %zu) valid %d\n", offset,
                    static_cast<unsigned>(block->abi_version), static_cast<unsigned>(protocol::abi_version),
                    static_cast<unsigned>(block->struct_size), sizeof(protocol::LinkBlock),
                    protocol::link_valid(*block) ? 1 : 0);
            }
        }
    }
    {
        char clocks[96];
        clocks::describe(clocks, sizeof(clocks));
        std::fprintf(file, "%s\n", clocks);
    }
    protocol::StatusBlock status;
    if (read_status(status)) {
        const std::string mode(protocol::mode_name(status.active_mode));
        std::fprintf(file,
            "status: state %d mode %s api %d window %ux%u fmt %u buffers %u history %u\n"
            "real %u gen %u presented %u (milli fps) refresh %u base %u\n"
            "gen time %u us max %u late %llu generator %ux%u render %ux%u flags 0x%x error %d checks %u fail %u\n"
            "message '%.*s'\n",
            static_cast<int>(status.state), mode.c_str(), static_cast<int>(status.api),
            static_cast<unsigned>(status.swapchain_width), static_cast<unsigned>(status.swapchain_height),
            static_cast<unsigned>(status.swapchain_format), static_cast<unsigned>(status.swapchain_buffers),
            static_cast<unsigned>(status.history_valid), static_cast<unsigned>(status.real_fps_millis),
            static_cast<unsigned>(status.generated_fps_millis), static_cast<unsigned>(status.present_fps_millis),
            static_cast<unsigned>(status.output_refresh_hz), static_cast<unsigned>(status.base_fps),
            static_cast<unsigned>(status.generation_time_avg_us), static_cast<unsigned>(status.generation_time_max_us),
            static_cast<unsigned long long>(status.missed_deadlines), static_cast<unsigned>(status.generator_width),
            static_cast<unsigned>(status.generator_height), static_cast<unsigned>(status.render_width),
            static_cast<unsigned>(status.render_height), static_cast<unsigned>(status.flags),
            static_cast<int>(status.last_error), static_cast<unsigned>(status.checks),
            static_cast<unsigned>(status.check_failures), static_cast<int>(status.message_view().size()),
            status.message_view().data());
        {
            const bool active = (status.flags & protocol::status_upscale_active) != 0;
            const std::string filter(protocol::filter_name(status.upscale_filter));
            std::fprintf(file,
                "upscaler: %s, %s%s%s from %ux%u to %ux%u, last pass %u us (shown while active), real frame's output %s;"
                " Mako's own store against the copy: %s\n",
                active                                                           ? "active"
                    : (status.flags & protocol::status_upscale_no_memory) != 0    ? "left out, no memory for it"
                    : (status.flags & protocol::status_upscale_no_format) != 0    ? "left out, the window's format"
                    : (status.flags & protocol::status_upscale_off_at_start) != 0 ? "from the game's next start"
                                                                                  : "not active",
                filter.c_str(),
                (status.flags & protocol::status_mako_fp16) != 0 ? " FP16" : " FP32",
                (status.flags & protocol::status_smooth_edges) != 0 ? ", smooth edges," : "",
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                static_cast<unsigned>(status_panel::upscaled(status).width),
                static_cast<unsigned>(status_panel::upscaled(status).height),
                static_cast<unsigned>(status.upscale_time_us),
                !active                                           ? "-"
                : status.active_mode == protocol::GenerationMode::off ? "stored over the game's picture"
                : (status.flags & protocol::status_mako_output) == 0 ? "copied from Mako's image"
                : (status.flags & protocol::status_mako_bgr) != 0
                    ? "stored by Mako through an RGBA8 view, B-G-R order (no copy)"
                    : "stored by Mako (no copy)",
                (status.flags & protocol::status_mako_checked) != 0       ? "same bytes, 1 row in 8 of a frame (used)"
                : (status.flags & protocol::status_mako_check_failed) != 0 ? "DIFFERENT (copy kept)"
                                                                             : "not checked yet");
        }
        {
            // renut's direct out under the bridge, and why the draw stays
            // when it does (the option itself: the control line below).
            const bool generating = status.active_mode != protocol::GenerationMode::off;
            const bool rgba8 = status.swapchain_format == 0U || status.swapchain_format == 37U;
            const bool same_size = status.generator_width == status.swapchain_width
                && status.generator_height == status.swapchain_height;
            const bool whole = (status.flags & protocol::status_upscale_active) != 0
                || (status.render_width == status.swapchain_width && status.render_height == status.swapchain_height);
            std::fprintf(file, "generated frame's output: %s; LSFG's own store against the draw: %s\n",
                !generating                                          ? "-"
                : (status.flags & protocol::status_lsfg_output) != 0 ? "stored by LSFG's last pass (no draw)"
                : !rgba8     ? "drawn (the window is not RGBA8)"
                : !same_size ? "drawn (the generator is smaller than the window: the draw scales)"
                : !whole     ? "drawn (the game draws into less than its window: the draw scales)"
                             : "drawn",
                (status.flags & protocol::status_lsfg_checked) != 0       ? "same bytes, 1 row in 8 of a frame (used)"
                : (status.flags & protocol::status_lsfg_check_failed) != 0 ? "DIFFERENT (draw kept)"
                                                                             : "not checked yet");
        }
        std::fprintf(file, "antialiasing: %s, %u us of GPU a real frame\n",
            (status.flags & protocol::status_smaa) != 0                         ? "SMAA"
            : (status.flags & protocol::status_fxaa) != 0                       ? "FXAA"
            : (status.flags & protocol::status_antialiasing_no_memory) != 0     ? "left out, no memory for it"
            : (status.flags & protocol::status_antialiasing_no_format) != 0     ? "left out, the window's format"
            : (status.flags & protocol::status_antialiasing_off_at_start) != 0  ? "from the game's next start"
                                                                                : "not running",
            static_cast<unsigned>(link()->diag.counters[protocol::diag_gpu_aa_avg_us]));
        std::fprintf(file, "status sequence %llu\n", static_cast<unsigned long long>(link()->status.sequence));
    } else {
        std::fprintf(file, "status: not readable (block %s)\n", link() != nullptr ? "found" : "missing");
    }
    if (protocol::LinkBlock* const block = link(); block != nullptr) {
        static constexpr const char* names[] = {"install_trigger (1 vi, 2 rom cache, 3 mount rom, 4 nnMain, 5 nninitStartup)",
            "install_result (1 ok)", "bootstrap_calls", "proc_address_hooked", "proc_lookups", "functions_hooked",
            "null_device_lookups", "device_initialized", "present_path_set", "configured (1 yes, 2 no)",
            "missing_procs (bits)", "window_inits", "swapchain_maps", "map_valid (1 yes, 2 no)", "present_calls",
            "planned_calls", "planned_unconfigured", "planned_no_map", "planned_other_window", "frames_submitted",
            "builds_ok", "builds_failed", "generated_presents", "publishes"};
        std::fprintf(file,
            "GPU per real frame, average of about the last 128: Mako %u us, LSFG chain %u us, the plugin's whole list %u us"
            " (Mako, LSFG and the copies; wall time: what the GPU ran for the game in between counts too)\n",
            static_cast<unsigned>(block->diag.counters[protocol::diag_gpu_mako_avg_us]),
            static_cast<unsigned>(block->diag.counters[protocol::diag_gpu_chain_avg_us]),
            static_cast<unsigned>(block->diag.counters[protocol::diag_gpu_list_avg_us]));
        std::fprintf(file,
            "heap: pool %u KiB, free after build %u KiB, free now %u KiB, short %u; worker %u (1 SDK thread, 2 libnx)\n",
            static_cast<unsigned>(block->diag.counters[protocol::diag_heap_bytes]),
            static_cast<unsigned>((block->diag.counters[protocol::diag_heap_free] >> 16U) * 64U),
            static_cast<unsigned>((block->diag.counters[protocol::diag_heap_free] & 0xFFFFU) * 64U),
            static_cast<unsigned>(block->diag.counters[protocol::diag_heap_short]),
            static_cast<unsigned>(block->diag.counters[protocol::diag_worker_kind]));
        {
            const std::uint32_t channel = block->diag.counters[protocol::diag_nv_channel];
            std::fprintf(file, "game channel opens: %u, failed %u, last error 0x%x\n",
                static_cast<unsigned>(channel & 0xFFU), static_cast<unsigned>((channel >> 8U) & 0xFFU),
                static_cast<unsigned>(channel >> 16U));
        }
        const auto& counters = block->diag.counters;
        // The profile's reserve_when = running: what the game has left tells
        // how near it is to going without for the plugin's part. Where it
        // cannot be, the plugin says so with the option off too.
        if (counters[protocol::diag_left_kib] == 0 && counters[protocol::diag_mapped_refused] == protocol::mapped_unavailable) {
            std::fprintf(file, "heap taken while the game runs: none, this game keeps no memory to map then\n");
        } else if (counters[protocol::diag_left_kib] != 0 || counters[protocol::diag_mapped_refused] != 0) {
            std::fprintf(file,
                "heap taken while the game runs: %u KiB, last refusal 0x%x (1 over reserve_mb, 2 the game keeps it,"
                " 3 no such memory); the game has %u KiB left to map, the least seen %u KiB\n",
                static_cast<unsigned>(counters[protocol::diag_mapped_kib]),
                static_cast<unsigned>(counters[protocol::diag_mapped_refused]),
                static_cast<unsigned>(counters[protocol::diag_left_kib]),
                static_cast<unsigned>(counters[protocol::diag_left_least_kib]));
        }
        std::fprintf(file,
            "memory bar: %u MB (0 Auto), pool %u KiB, in use %u KiB; lines %u of %u, refusal %u (1 over the bar, 2 the"
            " game keeps it, 3 not asked), window %s; needs %u KiB at least, %u KiB for all, %u KiB at least after a"
            " restart\n",
            static_cast<unsigned>(block->control.memory_mb),
            static_cast<unsigned>(counters[protocol::diag_heap_bytes]),
            static_cast<unsigned>(counters[protocol::diag_memory_used_kib]),
            static_cast<unsigned>(counters[protocol::diag_memory_lines] & 0xFFFFU),
            static_cast<unsigned>(counters[protocol::diag_memory_lines] >> 16U),
            static_cast<unsigned>(counters[protocol::diag_memory_state] & protocol::memory_refusal_mask),
            (counters[protocol::diag_memory_state] & protocol::memory_window_shared) != 0 ? "shared" : "own",
            static_cast<unsigned>(counters[protocol::diag_memory_least_kib]),
            static_cast<unsigned>(counters[protocol::diag_memory_full_kib]),
            static_cast<unsigned>(counters[protocol::diag_memory_restart_kib]));
        std::fprintf(file,
            "sd: connects %u, refused %u (last 0x%x), device failures %u, opens %u, refused %u (last 0x%x), spare %u (0x%x)\n",
            static_cast<unsigned>(counters[protocol::diag_sd_connects]),
            static_cast<unsigned>(counters[protocol::diag_sd_connect_failures]),
            static_cast<unsigned>(counters[protocol::diag_sd_last_result]),
            static_cast<unsigned>(counters[protocol::diag_sd_device_failures]),
            static_cast<unsigned>(counters[protocol::diag_sd_opens]),
            static_cast<unsigned>(counters[protocol::diag_sd_open_failures]),
            static_cast<unsigned>(counters[protocol::diag_sd_last_open_result]),
            static_cast<unsigned>(counters[protocol::diag_spare_state]),
            static_cast<unsigned>(counters[protocol::diag_spare_result]));
        {
            const std::uint32_t files = counters[protocol::diag_preload_files];
            const std::uint32_t caches = counters[protocol::diag_preload_kib];
            constexpr std::uint32_t low = (1U << protocol::start_time_shift) - 1U;
            std::fprintf(file, "start: the game waited %u ms; %u shader files, %u KiB, in %u ms, %s\n",
                static_cast<unsigned>((files >> protocol::start_time_shift) & protocol::start_time_mask),
                static_cast<unsigned>(files & low), static_cast<unsigned>(caches & low),
                static_cast<unsigned>((caches >> protocol::start_time_shift) & protocol::start_time_mask),
                (caches & protocol::start_from_pack) != 0 ? "from one file" : "one by one");
        }
        {
            // Bits 0-7 waits given up, 8-15 returns, 16-19 the last one's
            // wait (1 GPU, 2 capture sync, 3 frame, 4 black screen), 20 docked.
            const std::uint32_t timeouts = counters[protocol::diag_timeouts];
            static constexpr const char* stalls[] = {"-", "gpu", "capture sync", "frame", "black screen"};
            const std::uint32_t stall = (timeouts >> 16U) & 0xFU;
            std::fprintf(file, "timeouts %u (came back %u, last %s%s), worker stage %u\n",
                static_cast<unsigned>(timeouts & 0xFFU), static_cast<unsigned>((timeouts >> 8U) & 0xFFU),
                stall < 5 ? stalls[stall] : "?", (timeouts & (1U << 20U)) != 0 ? " docked" : "",
                static_cast<unsigned>(counters[protocol::diag_worker_stage]));
        }
        std::fprintf(file, "texels: capture 0x%08x real 0x%08x generated 0x%08x, window format %u\n",
            static_cast<unsigned>(counters[protocol::diag_texel_capture]),
            static_cast<unsigned>(counters[protocol::diag_texel_real]),
            static_cast<unsigned>(counters[protocol::diag_texel_generated]),
            static_cast<unsigned>(counters[protocol::diag_window_format]));
        std::fprintf(file, "capture row: left 0x%08x right 0x%08x, generated left 0x%08x; crop %ux%u\n",
            static_cast<unsigned>(counters[protocol::diag_texel_capture_left]),
            static_cast<unsigned>(counters[protocol::diag_texel_capture_right]),
            static_cast<unsigned>(counters[protocol::diag_texel_capture_up]),
            static_cast<unsigned>(counters[protocol::diag_crop_size] >> 16U),
            static_cast<unsigned>(counters[protocol::diag_crop_size] & 0xFFFFU));
        static constexpr const char* extend_failures[] = {"-", "NVN functions missing", "game textures",
            "texture layout", "not enough memory", "memory pool", "texture init", "command buffer"};
        const std::uint32_t extend_failure = (counters[protocol::diag_window_extend] >> 16U) & 0xFFU;
        std::fprintf(file, "window extend %u (count %u, failure %s), real acquire wait max %u us\n",
            static_cast<unsigned>(counters[protocol::diag_window_extend] & 0xFFU),
            static_cast<unsigned>((counters[protocol::diag_window_extend] >> 8U) & 0xFFU),
            extend_failure < std::size(extend_failures) ? extend_failures[extend_failure] : "?",
            static_cast<unsigned>(counters[protocol::diag_present_wait_max_us]));
        std::fprintf(file, "generated vs previous real %.2f, vs current real %.2f, real vs real %.2f; present call max %u us\n",
            static_cast<double>(counters[protocol::diag_gen_vs_prev]) / 100.0,
            static_cast<double>(counters[protocol::diag_gen_vs_cur]) / 100.0,
            static_cast<double>(counters[protocol::diag_prev_vs_cur]) / 100.0,
            static_cast<unsigned>(counters[protocol::diag_present_call_max_us]));
        std::fprintf(file, "game acquire wait max %u us\n", static_cast<unsigned>(counters[protocol::diag_game_acquire_max_us]));
        std::fprintf(file, "game sync waits %u (before its last frame's fence %u), longest %u us\n",
            static_cast<unsigned>(status.game_sync_waits), static_cast<unsigned>(status.game_sync_detail >> 16U),
            static_cast<unsigned>(status.game_sync_detail & 0xFFFFU));
        std::fprintf(file, "generated vs real by thirds: left %.2f, middle %.2f, right %.2f\n",
            static_cast<double>(counters[protocol::diag_third_left]) / 100.0,
            static_cast<double>(counters[protocol::diag_third_middle]) / 100.0,
            static_cast<double>(counters[protocol::diag_third_right]) / 100.0);
        std::fprintf(file, "real frames over 40 ms %u (plugin held over 8 ms in %u); gpu wait max %u us, plugin per frame max %u us\n",
            static_cast<unsigned>(counters[protocol::diag_long_reals]),
            static_cast<unsigned>(counters[protocol::diag_long_reals_ours]),
            static_cast<unsigned>(counters[protocol::diag_gpu_wait_max_us]),
            static_cast<unsigned>(counters[protocol::diag_hook_max_us]));
        {
            // Per real frame over the last two seconds of generation (us).
            const auto low = [](const std::uint32_t value) { return static_cast<unsigned>(value & 0xFFFFU); };
            const auto high = [](const std::uint32_t value) { return static_cast<unsigned>(value >> 16U); };
            const auto ten = [](const std::uint32_t value, const unsigned shift) {
                return static_cast<unsigned>((value >> shift) & 0x3FFU);
            };
            const std::uint32_t frames = counters[protocol::diag_t_frames];
            const std::uint32_t period = counters[protocol::diag_t_period];
            const std::uint32_t held = counters[protocol::diag_t_held];
            const std::uint32_t waits = counters[protocol::diag_t_waits];
            const std::uint32_t presents = counters[protocol::diag_t_presents];
            const std::uint32_t game = counters[protocol::diag_t_game_waits];
            const std::uint32_t calls = counters[protocol::diag_t_game_wait_calls];
            const std::uint32_t finish = counters[protocol::diag_t_finish];
            const std::uint32_t hooks = counters[protocol::diag_t_hooks];
            const std::uint32_t latency = counters[protocol::diag_t_latency];
            const std::uint32_t heads = counters[protocol::diag_t_heads];
            const std::uint32_t captures = counters[protocol::diag_t_captures];
            const std::uint32_t polls = counters[protocol::diag_t_polls];
            const std::uint32_t layout = counters[protocol::diag_t_layout];
            std::fprintf(file, "timing, per real frame over %u ms (%u frames): interval %u us (longest %u), plugin %u us (longest %u)\n",
                high(frames), low(frames), low(period), high(period), low(held), high(held));
            std::fprintf(file, "  plugin waits: capture %u us, generation %u us; presents %u us, window acquires %u us; queue lock %u us\n",
                low(waits), high(waits), low(presents), high(presents), high(finish));
            std::fprintf(file, "  game waits: present thread %u us (%.1f calls), other threads %u us (%.1f calls); queue finish %u us\n",
                low(game), static_cast<double>(low(calls)) / 10.0, high(game), static_cast<double>(high(calls)) / 10.0,
                low(finish));
            std::fprintf(file, "  hooks: submits %u us, acquires %u us; polls %.1f, moved a frame %.1f\n", low(hooks),
                high(hooks), static_cast<double>(low(polls)) / 10.0, static_cast<double>(high(polls)) / 10.0);
            std::fprintf(file, "  latency: capture %u us, generation %u us; the last generation started by %s\n",
                low(latency), high(latency),
                (layout & protocol::layout_started_apart) != 0 ? "the plugin's thread, its capture done"
                                                               : "the game's thread, from an NVN call of its own");
            std::fprintf(file, "  the frame before, at the present: shown %u, generating %u, generated %u, captured %u, copy pending %u; two in flight after %u\n",
                ten(heads, 0), ten(heads, 10), ten(heads, 20), ten(captures, 0), ten(captures, 10), ten(captures, 20));
            std::fprintf(file, "  game textures %u, window textures %u, bridge slots %u\n",
                static_cast<unsigned>(layout & 0xFFU), static_cast<unsigned>((layout >> 8U) & 0xFFU),
                static_cast<unsigned>((layout >> 16U) & 0xFFU));
            if ((layout & protocol::layout_shared) != 0) {
                std::fprintf(file, "  shared window: the game draws into one texture of its own, the rest are the window's; %s; its frames start %s%s\n",
                    (layout & protocol::layout_from_drawn) != 0 ? "real frames straight from it, no full-size capture"
                                                                : "with a full-size capture",
                    (layout & protocol::layout_early) != 0  ? "while the pair before is generated"
                        : (layout & protocol::layout_held) != 0 ? "a refresh later, having the time"
                                                                : "at once",
                    (layout & protocol::layout_sends_first) != 0
                        ? "; it sends them before asking for its texture, the last pair out ahead of them" : "");
            }
            const std::uint32_t steady = counters[protocol::diag_t_steady];
            const std::uint32_t steady_pairs = counters[protocol::diag_t_steady_pairs];
            std::fprintf(file, "  steady pace: %s; steps on screen off the game's %u us (RMS); delay held for %.1f ms; pairs in time %u, late %u\n",
                (steady >> 31U) != 0 ? "holding real frames" : "not holding", low(steady),
                static_cast<double>((steady >> 16U) & 0x7FFFU) / 10.0, low(steady_pairs), high(steady_pairs));
            const std::uint32_t release = counters[protocol::diag_t_release];
            const std::uint32_t intervals = counters[protocol::diag_t_intervals];
            const std::uint32_t screen = counters[protocol::diag_t_screen];
            const std::uint32_t finishing = counters[protocol::diag_t_finishing];
            const auto byte = [](const std::uint32_t value, const unsigned shift) {
                return static_cast<unsigned>((value >> shift) & 0xFFU);
            };
            std::fprintf(file, "  low latency: %s%s; pairs presented %.1f ms before their refresh; game's present held %.1f ms a frame\n",
                (release >> 31U) != 0 ? "holding" : "not holding",
                ((release >> 30U) & 1U) != 0 ? ", finishing frames in their own present" : "",
                static_cast<double>(low(release)) / 10.0, static_cast<double>((release >> 16U) & 0x3FFFU) / 10.0);
            std::fprintf(file, "  game's frames, its present back to back, in refreshes: under 1.5 %u, 2 %u, 3 %u, 4 and more %u\n",
                byte(intervals, 0), byte(intervals, 8), byte(intervals, 16), byte(intervals, 24));
            std::fprintf(file, "  game's present to its real frame on screen: %.1f ms (longest %.1f)\n",
                static_cast<double>(low(screen)) / 10.0, static_cast<double>(high(screen)) / 10.0);
            std::fprintf(file, "  frames in flight: present back to the next capture done %.1f ms; finishing it in its own present would leave %.1f ms\n",
                static_cast<double>(low(finishing)) / 10.0,
                static_cast<double>(static_cast<std::int16_t>(static_cast<std::uint16_t>(finishing >> 16U))) / 10.0);
        }
        {
            const std::uint32_t seconds = counters[protocol::diag_history_seconds];
            const std::uint32_t kept = std::min(seconds, protocol::history_length);
            std::fprintf(file, "last %u seconds of generation, oldest first:\n", static_cast<unsigned>(kept));
            for (std::uint32_t back = kept; back > 0; --back) {
                const protocol::Second second = protocol::unpack_second(
                    counters[protocol::diag_history + (seconds - back) % protocol::history_length]);
                std::fprintf(file, "  -%02u: real %u, generated %u, late %u, longest %u ms, delay %u ms\n",
                    static_cast<unsigned>(back), static_cast<unsigned>(second.reals),
                    static_cast<unsigned>(second.generated), static_cast<unsigned>(second.late),
                    static_cast<unsigned>(second.longest_ms), static_cast<unsigned>(second.delay_ms));
            }
        }
        char bootstrap_name[17] = {};
        for (std::uint32_t word = 0; word < 4; ++word) {
            const std::uint32_t value = std::atomic_ref<std::uint32_t>{
                block->diag.counters[protocol::diag_bootstrap_name + word]}.load(std::memory_order_relaxed);
            std::memcpy(bootstrap_name + word * 4U, &value, sizeof(value));
        }
        std::fprintf(file, "first bootstrap name: '%s'\n", bootstrap_name);
        std::fprintf(file, "diagnostics:\n");
        for (std::size_t index = 0; index < std::size(names); ++index) {
            const std::uint32_t value
                = std::atomic_ref<std::uint32_t>{block->diag.counters[index]}.load(std::memory_order_relaxed);
            if (index == protocol::diag_missing_procs) {
                std::fprintf(file, "  %-28s 0x%08x\n", names[index], static_cast<unsigned>(value));
            } else {
                std::fprintf(file, "  %-28s %u\n", names[index], static_cast<unsigned>(value));
            }
        }
    }
    protocol::ControlBlock control;
    if (link() != nullptr && read_block(link()->control, control)) {
        const std::string mode(protocol::mode_name(control.mode));
        std::fprintf(file, "control: enabled %u mode %s steady pace %s low latency %s sequence %llu\n",
            static_cast<unsigned>(control.enabled), mode.c_str(), control.pace_as_ready == 0 ? "on" : "off",
            control.low_latency != 0 ? "on" : "off", static_cast<unsigned long long>(control.sequence));
        const auto upscaler = [file](const char* const where, const protocol::UpscaleSettings& settings) {
            const std::string filter(protocol::filter_name(settings.filter));
            std::fprintf(file, "upscaler %s: %s, %s, FP16 %s, smooth edges %s, sharpness %u, flat %u\n", where,
                upscale_mode_name(settings.mode), filter.c_str(), settings.fp16 != 0 ? "asked" : "off",
                settings.smooth_edges != 0 ? "on" : "off", static_cast<unsigned>(settings.sharpness_milli),
                static_cast<unsigned>(settings.flat_milli));
        };
        const std::string smoothing(protocol::antialiasing_name(control.antialiasing));
        std::fprintf(file, "antialiasing asked for: %s\n", smoothing.c_str());
        upscaler("docked", control.upscale_docked);
        upscaler("handheld", control.upscale_handheld);
        std::fprintf(file, "Mako writes the real frame itself (Optimizations): RGBA8 games %s, BGRX/BGRA games %s\n",
            (control.optimizations & protocol::opt_mako_direct) != 0 ? "on" : "off",
            (control.optimizations & protocol::opt_mako_direct_bgr) != 0 ? "on" : "off");
        std::fprintf(file, "LSFG writes its frame itself (Optimizations, Direct out 641): %s\n",
            (control.optimizations & protocol::opt_direct_out) != 0 ? "on" : "off");
        std::fprintf(file, "LSFG one frame at a time (Optimizations): %s\n",
            (control.optimizations & protocol::opt_one_frame) != 0 ? "on" : "off");
        std::fprintf(file, "LSFG room for two frames (Optimizations): %s\n",
            (control.optimizations & protocol::opt_two_frames) == 0  ? "off"
            : (control.optimizations & protocol::opt_one_frame) != 0 ? "on, but one frame at a time is on too"
            : (control.optimizations & protocol::opt_start_at_once) != 0
                ? "on (with bridge slots 1 above: the game had no memory for it, or it waits for its own drawing with "
                  "generate at once on)"
                                                                     : "on (with bridge slots 1 above: the game had no memory for it)");
        std::fprintf(file, "LSFG start next frame early (Optimizations): %s\n",
            (control.optimizations & protocol::opt_early_start) == 0 ? "off" : "on (a shared window only)");
        std::fprintf(file, "LSFG generate at once (Optimizations): %s\n",
            (control.optimizations & protocol::opt_start_at_once) != 0 ? "on" : "off");
        std::fprintf(file, "LSFG light form (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_light) != 0 ? "on" : "off",
            (status.active_optimizations & protocol::opt_light) != 0 ? "in use" : "not in use");
        std::fprintf(file, "LSFG less ghosting (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_agree) != 0 ? "on" : "off",
            (status.active_optimizations & protocol::opt_agree) != 0 ? "in use" : "not in use");
        std::fprintf(file, "LSFG compute-engine waits (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_compute_wait) != 0 ? "on" : "off",
            (status.active_optimizations & protocol::opt_compute_wait) != 0 ? "in use" : "not in use");
        std::fprintf(file, "LSFG recorded lists (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_recorded) != 0 ? "on" : "off",
            (status.active_optimizations & protocol::opt_recorded) != 0 ? "in use" : "not in use");
        std::fprintf(file, "generated frame scaled once (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_scale_once) != 0 ? "on" : "off",
            (status.flags & protocol::status_scaled_output) != 0 ? "in use"
            : (status.flags & protocol::status_scaled_refused) != 0 ? "refused: NVN's layout is another"
                                                                    : "not in use");
        std::fprintf(file, "fewer copies (Optimizations): %s, %s\n",
            (control.optimizations & protocol::opt_few_copies) != 0 ? "on" : "off",
            (status.active_optimizations & protocol::opt_few_copies) != 0
                ? "in use: no full-size capture"
                : "not in use (only a window of the plugin's own, with no upscaler nor antialiasing and a generator "
                  "smaller than it)");
    }
    // The console's, with or without a game.
    gpu_services::write(file);
    const bool written = std::ferror(file) == 0;
    return std::fclose(file) == 0 && written;
}

} // namespace leaven_nx
