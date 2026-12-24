// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// lsfg switch's pages in the overlay: the runtime's status, generation, the
// optimisations, Mako for dock and handheld, and saving it all as the game's
// profile. main.cpp maps SaltyNX's shared memory as _sharedmemory before
// including this.

#include <lsfg/common/profile.hpp>
#include <lsfg/common/protocol.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <functional>
#include <string>
#include <sys/stat.h>

namespace lsfg_switch {

namespace protocol = lsfg::protocol;

inline protocol::ControlBlock g_control{};
inline bool g_control_loaded = false;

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
        g_control_loaded = true;
    }
}

// Publishes g_control with the seqlock the runtime reads.
inline void push_control() {
    protocol::LinkBlock* const block = link();
    if (block == nullptr || !lsfg::succeeded(protocol::validate(g_control))) {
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

inline constexpr const char* profiles_root = "sdmc:/SaltySD/plugins/lsfg-switch/profiles";

// A title's profile file, its folder made when make is set.
inline void profile_path(const std::uint64_t title_id, char (&path)[160], const bool make) {
    char directory[128];
    std::snprintf(directory, sizeof(directory), "%s/%016lX", profiles_root, title_id);
    if (make) {
        mkdir("sdmc:/SaltySD/plugins/lsfg-switch", 0777);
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

// Writes the game's profile: lsfg switch's settings for this title.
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
    return size < sizeof(text) && write_file(path, text, size);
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

// ---- the memory set aside per game (the profile's reserve_mb) ------------

// The values the overlay cycles through, in MB (0: none).
inline constexpr std::uint32_t reserve_steps[] = {0, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 112, 128};

// What a title's profile sets aside, and its name when it has one.
struct ProfileReserve {
    std::uint32_t mb{};
    bool enabled{};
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
    out.enabled = parsed.has_settings && parsed.settings.enabled != 0;
    const std::string_view name = parsed.name_view();
    std::snprintf(out.name, sizeof(out.name), "%.*s", static_cast<int>(name.size()), name.data());
    return out;
}

// The title's reserve_mb set to mb, the rest of its profile as it was.
inline bool set_profile_reserve(const std::uint64_t title_id, const std::uint32_t mb) {
    char path[160];
    profile_path(title_id, path, true);
    std::size_t existing_size = 0;
    if (!read_profile(path, existing_size)) {
        return false;
    }
    static char text[8192];
    const std::size_t size = lsfg::profile::with_reserve(
        std::string_view{g_profile_text, existing_size}, title_id, mb, text, sizeof(text));
    return size < sizeof(text) && write_file(path, text, size);
}

// The step after mb (to Off past the last), or before it (none below Off).
inline std::uint32_t reserve_step(const std::uint32_t mb, const bool up) {
    if (up) {
        for (const std::uint32_t step : reserve_steps) {
            if (step > mb) {
                return step;
            }
        }
        return 0;
    }
    std::uint32_t below = 0;
    for (const std::uint32_t step : reserve_steps) {
        if (step < mb) {
            below = step;
        }
    }
    return below;
}

inline std::string reserve_text(const std::uint32_t mb) {
    return mb == 0 ? std::string("Off") : std::to_string(mb) + " MB";
}

// A list item stepping a title's reserve through reserve_steps, A up and Y
// down, written to its profile at each press; with save, the game's settings
// are saved too (the reserve is taken only for a game whose profile enables
// generation).
inline tsl::elm::ListItem* reserve_item(const char* const label, const std::uint64_t title_id, const bool save) {
    const ProfileReserve now = profile_reserve(title_id);
    auto* const item = new tsl::elm::ListItem(label, reserve_text(now.mb));
    item->setClickListener([item, title_id, save](const u64 keys) {
        const bool up = (keys & HidNpadButton_A) != 0;
        if (!up && (keys & HidNpadButton_Y) == 0) {
            return false;
        }
        const std::uint32_t next = reserve_step(profile_reserve(title_id).mb, up);
        const bool done = (!save || save_profile(title_id)) && set_profile_reserve(title_id, next);
        item->setValue(done ? reserve_text(next) + ", restart the game" : "Failed");
        return true;
    });
    return item;
}

inline std::string number_or(const unsigned value, const char* const zero) {
    return value == 0 ? std::string(zero) : std::to_string(value);
}

inline const char* preset_name(const protocol::QualityPreset preset) {
    switch (preset) {
    case protocol::QualityPreset::performance:
        return "Performance";
    case protocol::QualityPreset::balanced:
        return "Balanced";
    case protocol::QualityPreset::conservative:
        return "Conservative";
    }
    return "?";
}

inline const char* upscale_mode_name(const protocol::UpscaleMode mode) {
    switch (mode) {
    case protocol::UpscaleMode::off:
        return "Off";
    case protocol::UpscaleMode::automatic:
        return "Auto";
    case protocol::UpscaleMode::always:
        return "Always";
    }
    return "?";
}

inline const char* state_text(const protocol::RuntimeState state) {
    switch (state) {
    case protocol::RuntimeState::unavailable:
        return "unavailable";
    case protocol::RuntimeState::bypass:
        return "off";
    case protocol::RuntimeState::warming:
        return "warming up";
    case protocol::RuntimeState::active:
        return "generating";
    case protocol::RuntimeState::degraded:
        return "degraded";
    case protocol::RuntimeState::error:
        return "error";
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
        item->setValue(value());
        return true;
    });
    return item;
}

inline tsl::elm::ToggleListItem* toggle_item(const char* const label, std::uint8_t& flag) {
    auto* const item = new tsl::elm::ToggleListItem(label, flag != 0);
    item->setStateChangedListener([&flag](const bool state) {
        flag = state ? 1 : 0;
        push_control();
    });
    return item;
}

// ---- the optimisations and their A/B --------------------------------------

struct OptionEntry {
    const char* name;
    protocol::Optimization bit;
};
inline constexpr OptionEntry renut_options[] = {
    {"Waves (640)", protocol::opt_waves},
    {"Real from history (642)", protocol::opt_real_from_history},
    {"Scale at present (649)", protocol::opt_scale_at_present},
    {"Draw into history (650)", protocol::opt_draw_into_history},
    {"Draw into slot (652)", protocol::opt_draw_into_slot},
    {"2D blit copies (653)", protocol::opt_blit_copies},
    {"Skip L2 flush (643)", protocol::opt_skip_l2_flush},
    {"One closing barrier (644)", protocol::opt_one_closing_barrier},
    {"One flush (645)", protocol::opt_one_flush},
    {"Light present barrier (646)", protocol::opt_present_light_barrier},
    {"Base-level samplers (647)", protocol::opt_sampler_base_level},
    {"Skip unshown work (648)", protocol::opt_skip_unshown},
    {"Per-pass profile", protocol::opt_profile_passes},
};
// Mako writes the real frame's output itself, with no copy of its image:
// checked once a game against the copy, which stays if they differ (the
// dump's "upscaler:" line). Off: always the copy.
inline constexpr OptionEntry mako_options[] = {
    {"Mako: RGBA8 games", protocol::opt_mako_direct},
    {"Mako: BGRX/BGRA games (RGBA8 view)", protocol::opt_mako_direct_bgr},
};
// renut's direct out under the bridge: LSFG's last pass writes the generated
// frame's output itself, with no draw after the chain, when the generator is
// at the window's size and the game draws all of it. Checked once a game
// against the draw, kept if they differ (the dump's "generated frame's
// output:" line). Off: always the draw.
inline constexpr OptionEntry lsfg_options[] = {
    {"LSFG: RGBA8 games (Direct out 641)", protocol::opt_direct_out},
};

// The names of the options in bits, comma separated.
inline void option_names(const std::uint32_t bits, char* const out, const std::size_t size) {
    out[0] = '\0';
    std::size_t used = 0;
    const auto add = [&](const OptionEntry& entry) {
        if ((bits & static_cast<std::uint32_t>(entry.bit)) == 0 || used + 1U >= size) {
            return;
        }
        const int wrote = std::snprintf(out + used, size - used, "%s%s", used == 0 ? "" : ", ", entry.name);
        if (wrote > 0) {
            used = std::min(size - 1U, used + static_cast<std::size_t>(wrote));
        }
    };
    for (const OptionEntry& entry : renut_options) {
        add(entry);
    }
    for (const OptionEntry& entry : mako_options) {
        add(entry);
    }
    for (const OptionEntry& entry : lsfg_options) {
        add(entry);
    }
    if (used == 0) {
        std::snprintf(out, size, "nothing");
    }
}

// The A/B by option (the plugin's note_ab): every real frame of each of the
// last two settings, the one set now first.
struct AbSide {
    std::uint32_t word{};
    std::uint32_t chain_us{};
    std::uint32_t list_us{};
    std::uint32_t frames{};
    std::uint32_t direct{};
};
inline bool read_ab(const std::uint32_t current, AbSide& now, AbSide& before) {
    const protocol::LinkBlock* const block = link();
    if (block == nullptr) {
        return false;
    }
    const auto& counters = block->diag.counters;
    std::array<AbSide, 2> sides{};
    for (std::uint32_t index = 0; index < 2U; ++index) {
        const std::uint32_t shift = index * 16U;
        const std::uint32_t times = counters[index == 0 ? protocol::diag_ab_first : protocol::diag_ab_second];
        sides[index] = AbSide{(counters[protocol::diag_ab_words] >> shift) & 0xFFFFU, times & 0xFFFFU, times >> 16U,
            (counters[protocol::diag_ab_frames] >> shift) & 0xFFFFU,
            (counters[protocol::diag_ab_direct] >> shift) & 0xFFFFU};
    }
    // The setting now: the side with its word and some frames (a side with
    // none may hold any word: 0xFFFF before the first).
    const std::uint32_t want = current & 0xFFFFU;
    std::size_t at = 2U;
    for (std::size_t index = 0; index < 2U; ++index) {
        if (sides[index].frames != 0 && sides[index].word == want) {
            at = index;
        }
    }
    if (at == 2U) {
        return false;
    }
    now = sides[at];
    before = sides[1U - at];
    return true;
}

// ---- pages ----------------------------------------------------------------

class OptimizationsGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", "Optimisations");
        auto* const list = new tsl::elm::List();
        // Switch an option and back, in one spot: both settings, each over
        // all of its frames since the switch (the plugin's sums, not the
        // last 128).
        list->addItem(new tsl::elm::CategoryHeader("A/B: every real frame of each setting"));
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            for (std::size_t line = 0; line < 4U; ++line) {
                renderer->drawString(ab_[line], false, x, y + 18 + static_cast<s32>(line) * 21, 16, renderer->a(0xFFFF));
            }
        }), 92);
        const auto add = [list](const OptionEntry& entry) {
            const auto bit = static_cast<std::uint32_t>(entry.bit);
            auto* const item = new tsl::elm::ToggleListItem(entry.name, (g_control.optimizations & bit) != 0);
            item->setStateChangedListener([bit](const bool state) {
                g_control.optimizations = state ? (g_control.optimizations | bit) : (g_control.optimizations & ~bit);
                push_control();
            });
            list->addItem(item);
        };
        list->addItem(new tsl::elm::CategoryHeader("renut's optimisations (A/B checked)"));
        for (const OptionEntry& entry : renut_options) {
            add(entry);
        }
        list->addItem(new tsl::elm::CategoryHeader("Mako writes the real frame itself (no copy)"));
        for (const OptionEntry& entry : mako_options) {
            add(entry);
        }
        // What Mako's store does on this window now, and why it copies.
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            renderer->drawString(mako_now_, false, x, y + 18, 16, renderer->a(0xFFFF));
        }), 28);
        list->addItem(new tsl::elm::CategoryHeader("LSFG writes its frame itself (no draw, same size)"));
        for (const OptionEntry& entry : lsfg_options) {
            add(entry);
        }
        // What LSFG's store does on this window now, and why it draws.
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            renderer->drawString(lsfg_now_[0], false, x, y + 18, 16, renderer->a(0xFFFF));
            renderer->drawString(lsfg_now_[1], false, x, y + 39, 16, renderer->a(0xFFFF));
        }), 48);
        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (tick_++ % 15 != 0) {
            return;
        }
        ab_lines();
        now_lines();
    }

private:
    void ab_lines() {
        AbSide now;
        AbSide before;
        ab_[1][0] = ab_[2][0] = ab_[3][0] = '\0';
        if (!read_ab(g_control.optimizations, now, before)) {
            std::snprintf(ab_[0], sizeof(ab_[0]), "No frames of this setting yet");
            return;
        }
        side_line(ab_[0], "Now", now);
        if (before.frames == 0) {
            std::snprintf(ab_[1], sizeof(ab_[1]), "Before: none yet, switch it back");
        } else {
            side_line(ab_[1], "Before", before);
            const std::uint32_t changed = now.word ^ before.word;
            if (std::popcount(changed) == 1) {
                char name[64];
                option_names(changed, name, sizeof(name));
                std::snprintf(ab_[2], sizeof(ab_[2]), "Changed: %s", name);
            } else {
                std::snprintf(ab_[2], sizeof(ab_[2]), "Changed: %d options (the dump names them)",
                    std::popcount(changed));
            }
        }
        std::snprintf(ab_[3], sizeof(ab_[3]), "LSFG stored its frame: %u now, %u before",
            static_cast<unsigned>(now.direct), static_cast<unsigned>(before.direct));
    }

    // What the options of Mako and LSFG do on this window now (the dump's
    // "upscaler:" and "generated frame's output:" lines, shorter).
    void now_lines() {
        mako_now_[0] = lsfg_now_[0][0] = lsfg_now_[1][0] = '\0';
        protocol::StatusBlock status;
        if (!read_status(status)) {
            return;
        }
        const std::uint32_t opts = g_control.optimizations;
        const bool rgba8 = status.swapchain_format == 0U || status.swapchain_format == 37U;
        const bool bgr = status.swapchain_format == 154U || status.swapchain_format == 155U;
        const auto mako_bit = static_cast<std::uint32_t>(bgr ? protocol::opt_mako_direct_bgr : protocol::opt_mako_direct);
        const char* const mako = (status.flags & protocol::status_upscale_active) == 0 ? "Mako is not active"
            : (status.flags & protocol::status_mako_output) != 0 ? (bgr ? "Mako stores it (B-G-R view)" : "Mako stores it (no copy)")
            : !rgba8 && !bgr                                            ? "copied (window format)"
            : (opts & mako_bit) == 0                                    ? "copied (option off)"
            : (status.flags & protocol::status_mako_check_failed) != 0 ? "copied (its store differed)"
                                                                        : "copied (not checked yet)";
        std::snprintf(mako_now_, sizeof(mako_now_), "Here now: %s", mako);

        const bool same_size = status.generator_width == status.swapchain_width
            && status.generator_height == status.swapchain_height;
        const bool whole = (status.flags & protocol::status_upscale_active) != 0
            || (status.render_width == status.swapchain_width && status.render_height == status.swapchain_height);
        char (&first)[64] = lsfg_now_[0];
        char (&second)[64] = lsfg_now_[1];
        if (status.active_mode == protocol::GenerationMode::off) {
            std::snprintf(first, sizeof(first), "Here now: no generation");
        } else if ((status.flags & protocol::status_lsfg_output) != 0) {
            std::snprintf(first, sizeof(first), "Here now: LSFG stores it (no draw)");
        } else if (!rgba8) {
            std::snprintf(first, sizeof(first), "Here now: does nothing, window not RGBA8");
        } else if (!same_size) {
            std::snprintf(first, sizeof(first), "Here now: does nothing, the draw scales");
            std::snprintf(second, sizeof(second), "generator %ux%u, window %ux%u",
                static_cast<unsigned>(status.generator_width), static_cast<unsigned>(status.generator_height),
                static_cast<unsigned>(status.swapchain_width), static_cast<unsigned>(status.swapchain_height));
        } else if (!whole) {
            std::snprintf(first, sizeof(first), "Here now: does nothing, the draw scales");
            std::snprintf(second, sizeof(second), "the game draws %ux%u of %ux%u",
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                static_cast<unsigned>(status.swapchain_width), static_cast<unsigned>(status.swapchain_height));
        } else if ((opts & static_cast<std::uint32_t>(protocol::opt_direct_out)) == 0) {
            std::snprintf(first, sizeof(first), "Here now: drawn (option off)");
        } else if ((status.flags & protocol::status_lsfg_check_failed) != 0) {
            std::snprintf(first, sizeof(first), "Here now: drawn (its store differed)");
        } else {
            std::snprintf(first, sizeof(first), "Here now: drawn (not checked yet)");
        }
    }

    static void side_line(char (&out)[96], const char* const label, const AbSide& side) {
        if (side.chain_us == 0) {
            std::snprintf(out, sizeof(out), "%s: all %u.%02u ms (%u frames)", label, side.list_us / 1000U,
                (side.list_us % 1000U) / 10U, static_cast<unsigned>(side.frames));
            return;
        }
        std::snprintf(out, sizeof(out), "%s: Gen %u.%02u, all %u.%02u ms (%u frames)", label, side.chain_us / 1000U,
            (side.chain_us % 1000U) / 10U, side.list_us / 1000U, (side.list_us % 1000U) / 10U,
            static_cast<unsigned>(side.frames));
    }

    std::uint32_t tick_{};
    char ab_[4][96]{};
    char mako_now_[64]{};
    char lsfg_now_[2][64]{};
};

class UpscaleGui : public tsl::Gui {
public:
    explicit UpscaleGui(const bool docked) : docked_(docked) {}

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", docked_ ? "Upscaler, docked" : "Upscaler, handheld");
        auto* const list = new tsl::elm::List();
        protocol::UpscaleSettings& settings = docked_ ? g_control.upscale_docked : g_control.upscale_handheld;
        list->addItem(new tsl::elm::CategoryHeader("From the game's crop to the full window"));
        list->addItem(cycle_item("Mode", [&settings] { return std::string(upscale_mode_name(settings.mode)); },
            [&settings] {
                static constexpr protocol::UpscaleMode modes[] = {
                    protocol::UpscaleMode::automatic, protocol::UpscaleMode::always, protocol::UpscaleMode::off};
                settings.mode = next_of(settings.mode, modes);
            }));
        list->addItem(cycle_item("Filter", [&settings] { return std::string(protocol::filter_name(settings.filter)); },
            [&settings] {
                static constexpr protocol::UpscaleFilter filters[] = {
                    protocol::UpscaleFilter::mako, protocol::UpscaleFilter::fsr1, protocol::UpscaleFilter::bilinear};
                settings.filter = next_of(settings.filter, filters);
            }));
        list->addItem(cycle_item("Sharpness", [&settings] { return std::to_string(settings.sharpness_milli / 10U) + "%"; },
            [&settings] { settings.sharpness_milli = static_cast<std::uint16_t>((settings.sharpness_milli + 100U) % 1100U); }));
        list->addItem(cycle_item("Flat early exit", [&settings] { return number_or(settings.flat_milli, "Off"); },
            [&settings] {
                static constexpr std::uint16_t flats[] = {0, 10, 20, 40, 60, 100};
                settings.flat_milli = next_of(settings.flat_milli, flats);
            }));
        list->addItem(toggle_item("FP16 (packed halves)", settings.fp16));
        frame->setContent(list);
        return frame;
    }

private:
    bool docked_;
};

inline void write_dump(bool game_running, std::uint64_t title_id,
    const char* path = "sdmc:/switch/lsfg-switch/overlay-dump.txt");

class MainGui : public tsl::Gui {
public:
    explicit MainGui(const std::uint64_t title_id) : title_id_(title_id) {
        load_control();
    }

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", "Frame generation and Mako");
        auto* const list = new tsl::elm::List();

        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            renderer->drawString(status_[0], false, x, y + 20, 18, renderer->a(0xFFFF));
            renderer->drawString(status_[1], false, x, y + 42, 18, renderer->a(0xFFFF));
            renderer->drawString(status_[2], false, x, y + 64, 18, renderer->a(0xFFFF));
            renderer->drawString(status_[3], false, x, y + 86, 18, renderer->a(0xF88F));
        }), 100);

        list->addItem(new tsl::elm::CategoryHeader("Generation"));
        list->addItem(toggle_item("Enabled in this game", g_control.enabled));
        // One mode: x2, every real frame and one generated after it.
        g_control.mode = protocol::GenerationMode::x2_base60;
        list->addItem(cycle_item("Mode", [] { return std::string("x2"); }, [] {
            g_control.mode = protocol::GenerationMode::x2_base60;
        }));
        list->addItem(cycle_item("Preset", [] { return std::string(preset_name(g_control.preset)); }, [] {
            static constexpr protocol::QualityPreset presets[] = {protocol::QualityPreset::performance,
                protocol::QualityPreset::balanced, protocol::QualityPreset::conservative};
            g_control.preset = next_of(g_control.preset, presets);
        }));
        list->addItem(cycle_item("Flow scale", [] { return "1/" + std::to_string(g_control.flow_denominator); }, [] {
            static constexpr std::uint8_t flows[] = {1, 2, 4};
            g_control.flow_denominator = next_of(g_control.flow_denominator, flows);
        }));

        list->addItem(cycle_item("Generator height, docked", [] { return number_or(g_control.height_docked, "Max"); }, [] {
            static constexpr std::uint16_t heights[] = {0, 360, 480, 540, 720, 900, 1080};
            g_control.height_docked = next_of(g_control.height_docked, heights);
        }));
        list->addItem(cycle_item("Generator height, handheld", [] { return number_or(g_control.height_handheld, "Max"); }, [] {
            static constexpr std::uint16_t heights[] = {0, 360, 480, 540, 720};
            g_control.height_handheld = next_of(g_control.height_handheld, heights);
        }));
        // Under 30 real fps with the window's queue holding the pairs, the
        // game's present comes back when its pair goes on screen
        // (policy::SteadyRelease): steadier real frames, less latency.
        list->addItem(toggle_item("Low latency under 30 fps", g_control.low_latency));
        // x2's steady pace: each real frame stays until the next pair is due,
        // the generated frame's timestamp from how long each one stays.
        {
            auto* const item = new tsl::elm::ToggleListItem("Steady pace", g_control.pace_as_ready == 0);
            item->setStateChangedListener([](const bool state) {
                g_control.pace_as_ready = state ? 0 : 1;
                push_control();
            });
            list->addItem(item);
        }
        list->addItem(cycle_item("Max generation time", [] { return number_or(g_control.max_generation_time_us / 1000U, "Off") + (g_control.max_generation_time_us != 0 ? " ms" : ""); }, [] {
            static constexpr std::uint32_t limits[] = {0, 6000, 8000, 10000, 12000, 16000};
            g_control.max_generation_time_us = next_of(g_control.max_generation_time_us, limits);
        }));
        list->addItem(toggle_item("Emergency bypass", g_control.emergency_bypass));
        // Every image shown is a generated one, so a capture shows them.
        {
            auto* const item = new tsl::elm::ToggleListItem("Show generated frames only",
                g_control.debug_view == protocol::DebugView::generated_only);
            item->setStateChangedListener([](const bool state) {
                g_control.debug_view = state ? protocol::DebugView::generated_only : protocol::DebugView::none;
                push_control();
            });
            list->addItem(item);
        }
        // renut_lsfg_check: one frame's chain twice, compared byte for byte.
        list->addItem(cycle_item("A/B check", [] { return number_or(g_control.check_period_s, "Off") + (g_control.check_period_s != 0 ? " s" : ""); }, [] {
            static constexpr std::uint16_t periods[] = {0, 5, 10, 30};
            g_control.check_period_s = next_of(g_control.check_period_s, periods);
        }));

        list->addItem(new tsl::elm::CategoryHeader("More"));
        auto* const optimizations = new tsl::elm::ListItem("Optimisations");
        optimizations->setClickListener([](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            tsl::changeTo<OptimizationsGui>();
            return true;
        });
        list->addItem(optimizations);
        for (const bool docked : {true, false}) {
            auto* const upscale = new tsl::elm::ListItem(docked ? "Upscaler, docked" : "Upscaler, handheld");
            upscale->setClickListener([docked](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                tsl::changeTo<UpscaleGui>(docked);
                return true;
            });
            list->addItem(upscale);
        }
        // The memory set aside for this game at its start (reserve_mb): a
        // game whose allocator has none to spare needs it, and the plugin
        // says how much it lacked.
        list->addItem(new tsl::elm::CategoryHeader("Memory at the next start (A more, Y less)"));
        list->addItem(reserve_item("Set aside for this game", title_id_, true));
        suggested_ = new tsl::elm::ListItem("Plugin asks for", "none");
        suggested_->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0 || needed_mb_ == 0) {
                return false;
            }
            const bool done = save_profile(title_id_) && set_profile_reserve(title_id_, needed_mb_);
            suggested_->setValue(done ? reserve_text(needed_mb_) + " set, restart the game" : "Failed");
            asked_ = done;
            return true;
        });
        list->addItem(suggested_);

        auto* const save = new tsl::elm::ListItem("Save as this game's profile");
        save->setClickListener([this, save](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            save->setValue(save_profile(title_id_) ? "Saved" : "Failed");
            return true;
        });
        list->addItem(save);

        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (++tick_ % 120 == 0) {
            write_dump(true, title_id_);
        }
        if (tick_ % 15 != 0) {
            return;
        }
        protocol::StatusBlock status;
        if (!read_status(status)) {
            std::snprintf(status_[0], sizeof(status_[0]), "Runtime: not answering");
            status_[1][0] = status_[2][0] = status_[3][0] = '\0';
            return;
        }
        std::snprintf(status_[0], sizeof(status_[0]), "%s, %s, %s", state_text(status.state),
            std::string(protocol::mode_name(status.active_mode)).c_str(), (status.flags & protocol::status_docked) != 0 ? "docked" : "handheld");
        // Generated frames counted apart; presented is NX-FPS's count, which
        // takes in every frame that reaches the display, the generated too.
        std::snprintf(status_[1], sizeof(status_[1]), "Real %.1f + gen %.1f = %.1f fps, %u Hz",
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
        const std::uint32_t chain_us = average(protocol::diag_gpu_chain_avg_us, status.generation_time_avg_us);
        std::snprintf(status_[2], sizeof(status_[2]), "Gen %u.%02u ms (max %u.%02u) at %ux%u, %u barriers%s",
            chain_us / 1000U, (chain_us % 1000U) / 10U,
            status.generation_time_max_us / 1000U, (status.generation_time_max_us % 1000U) / 10U,
            static_cast<unsigned>(status.generator_width), static_cast<unsigned>(status.generator_height),
            static_cast<unsigned>(status.barriers_per_frame), "");
        if (status.checks != 0) {
            const std::size_t used = std::strlen(status_[2]);
            std::snprintf(status_[2] + used, sizeof(status_[2]) - used, ", A/B %u/%u same",
                static_cast<unsigned>(status.checks - status.check_failures), static_cast<unsigned>(status.checks));
        }
        if ((status.flags & protocol::status_upscale_active) != 0) {
            // all: the plugin's whole GPU list per real frame (Mako, LSFG and
            // the copies), what to compare an option on and off with.
            const std::uint32_t mako_us = average(protocol::diag_gpu_mako_avg_us, status.upscale_time_us);
            const std::uint32_t list_us = average(protocol::diag_gpu_list_avg_us, 0U);
            std::snprintf(status_[3], sizeof(status_[3]), "%s%s from %ux%u, %u.%02u ms, all %u.%02u ms%s",
                std::string(protocol::filter_name(status.upscale_filter)).c_str(),
                (status.flags & protocol::status_mako_fp16) != 0 ? " FP16" : "",
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                mako_us / 1000U, (mako_us % 1000U) / 10U, list_us / 1000U, (list_us % 1000U) / 10U,
                (status.flags & protocol::status_mako_output) != 0 ? ", no copy" : "");
        } else if (status.message_view().empty() && status.active_mode != protocol::GenerationMode::off) {
            // Without Mako: the whole list too, and how the generated frame
            // reached its output.
            const std::uint32_t list_us = average(protocol::diag_gpu_list_avg_us, 0U);
            std::snprintf(status_[3], sizeof(status_[3]), "All %u.%02u ms, frame %s", list_us / 1000U,
                (list_us % 1000U) / 10U,
                (status.flags & protocol::status_lsfg_output) != 0 ? "stored by LSFG (no draw)" : "drawn");
        } else {
            std::snprintf(status_[3], sizeof(status_[3]), "%.*s", static_cast<int>(status.message_view().size()),
                status.message_view().data());
        }
        // The plugin's ask, while generation is on here and none was set.
        const std::uint32_t needed = g_control.enabled != 0 ? status.reserve_needed_mb : 0U;
        if (suggested_ != nullptr && !asked_ && needed != needed_mb_) {
            needed_mb_ = needed;
            suggested_->setValue(needed_mb_ == 0 ? std::string("none") : reserve_text(needed_mb_) + " (A: set)");
        }
    }

private:
    std::uint64_t title_id_;
    std::uint32_t tick_{};
    char status_[4][96]{};
    tsl::elm::ListItem* suggested_{};
    std::uint32_t needed_mb_{};
    bool asked_{};
};

// Every game whose profile sets memory aside, to lower or remove it with no
// game running: a game that no longer starts with it can be put right here.
class ReservesGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", "Memory set aside per game");
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader("Taken at the game's start (A more, Y less)"));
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
                static char labels[64][96];
                if (shown == 64) {
                    break;
                }
                std::snprintf(labels[shown], sizeof(labels[shown]), "%s%s",
                    reserve.name[0] != '\0' ? reserve.name : entry->d_name, reserve.enabled ? "" : " (generation off)");
                list->addItem(reserve_item(labels[shown], title_id, false));
                ++shown;
            }
            closedir(directory);
        }
        if (shown == 0) {
            list->addItem(new tsl::elm::ListItem("No game sets memory aside"));
        }
        frame->setContent(list);
        return frame;
    }
};

// What the overlay sees of the runtime, written to the SD card each time
// the main page opens: so a test on the console can be read afterwards.
inline void write_dump(const bool game_running, const std::uint64_t title_id, const char* const path) {
    mkdir("sdmc:/switch/lsfg-switch", 0777);
    FILE* const file = std::fopen(path, "wb");
    if (file == nullptr) {
        return;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(shmemGetAddr(&_sharedmemory));
    std::fprintf(file, "game_running %d title %016lX shmem 0x%lx\n", game_running ? 1 : 0, title_id,
        static_cast<unsigned long>(base));
    if (base != 0) {
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(base);
        // The link block, then NX-FPS's after it (its refresh fields too).
        for (std::size_t row = 0; row < 0x3a0; row += 32) {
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
                "upscaler: %s, %s%s from %ux%u to %ux%u, last pass %u us (shown while active), real frame's output %s;"
                " Mako's own store against the copy: %s\n",
                active ? "active" : "not active", filter.c_str(),
                (status.flags & protocol::status_mako_fp16) != 0 ? " FP16" : " FP32",
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                static_cast<unsigned>(status.swapchain_width), static_cast<unsigned>(status.swapchain_height),
                static_cast<unsigned>(status.upscale_time_us),
                !active                                           ? "-"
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
        {
            // The A/B by option: the setting now against the one before it.
            protocol::ControlBlock current;
            const std::uint32_t word
                = read_block(block->control, current) ? current.optimizations : g_control.optimizations;
            AbSide now;
            AbSide before;
            if (read_ab(word, now, before)) {
                char names[200];
                option_names(now.word ^ before.word, names, sizeof(names));
                std::fprintf(file,
                    "A/B by Optimisations, every real frame of each of the last two settings (checks left out):"
                    " now 0x%04x, %u frames: LSFG chain %u us, whole list %u us, LSFG stored its frame in %u;"
                    " before 0x%04x, %u frames: LSFG chain %u us, whole list %u us, LSFG stored its frame in %u;"
                    " they differ in: %s\n",
                    static_cast<unsigned>(now.word), static_cast<unsigned>(now.frames),
                    static_cast<unsigned>(now.chain_us), static_cast<unsigned>(now.list_us),
                    static_cast<unsigned>(now.direct), static_cast<unsigned>(before.word),
                    static_cast<unsigned>(before.frames), static_cast<unsigned>(before.chain_us),
                    static_cast<unsigned>(before.list_us), static_cast<unsigned>(before.direct),
                    before.frames != 0 ? names : "(no frames before yet)");
            } else {
                std::fprintf(file, "A/B by Optimisations: no frames of the setting now yet\n");
            }
        }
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
        std::fprintf(file, "preload: %u files, %u KiB\n",
            static_cast<unsigned>(counters[protocol::diag_preload_files]),
            static_cast<unsigned>(counters[protocol::diag_preload_kib]));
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
            std::fprintf(file, "  latency: capture %u us, generation %u us\n", low(latency), high(latency));
            std::fprintf(file, "  the frame before, at the present: shown %u, generating %u, generated %u, captured %u, copy pending %u; two in flight after %u\n",
                ten(heads, 0), ten(heads, 10), ten(heads, 20), ten(captures, 0), ten(captures, 10), ten(captures, 20));
            std::fprintf(file, "  game textures %u, window textures %u, bridge slots %u\n",
                static_cast<unsigned>(layout & 0xFFU), static_cast<unsigned>((layout >> 8U) & 0xFFU),
                static_cast<unsigned>((layout >> 16U) & 0xFFU));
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
            std::fprintf(file, "upscaler %s: %s, %s, FP16 %s, sharpness %u, flat %u\n", where,
                upscale_mode_name(settings.mode), filter.c_str(), settings.fp16 != 0 ? "asked" : "off",
                static_cast<unsigned>(settings.sharpness_milli), static_cast<unsigned>(settings.flat_milli));
        };
        upscaler("docked", control.upscale_docked);
        upscaler("handheld", control.upscale_handheld);
        std::fprintf(file, "Mako writes the real frame itself (Optimisations): RGBA8 games %s, BGRX/BGRA games %s\n",
            (control.optimizations & protocol::opt_mako_direct) != 0 ? "on" : "off",
            (control.optimizations & protocol::opt_mako_direct_bgr) != 0 ? "on" : "off");
        std::fprintf(file, "LSFG writes its frame itself (Optimisations, Direct out 641): %s\n",
            (control.optimizations & protocol::opt_direct_out) != 0 ? "on" : "off");
    }
    std::fclose(file);
}

} // namespace lsfg_switch
