// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// lsfg switch's pages in the overlay: the runtime's status, generation, the
// optimisations, Mako for dock and handheld, and saving it all as the game's
// profile. Built into FPSLocker's overlay, after its Utils.hpp, so it shares
// its SaltyNX shared memory mapping and its title id.

#include <lsfg/common/profile.hpp>
#include <lsfg/common/protocol.hpp>

#include <atomic>
#include <cstdio>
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

// sys-dock, for third-party docks on the OLED model: a status line only.
inline bool sys_dock_installed() {
    DIR* const contents = opendir("sdmc:/atmosphere/contents");
    if (contents == nullptr) {
        return false;
    }
    bool found = false;
    while (const dirent* const entry = readdir(contents)) {
        char path[320];
        std::snprintf(path, sizeof(path), "sdmc:/atmosphere/contents/%s/toolbox.json", entry->d_name);
        FILE* const file = std::fopen(path, "rb");
        if (file == nullptr) {
            continue;
        }
        char text[512] = {};
        const std::size_t read = std::fread(text, 1, sizeof(text) - 1, file);
        std::fclose(file);
        text[read] = '\0';
        if (std::strstr(text, "sys-dock") != nullptr) {
            found = true;
            break;
        }
    }
    closedir(contents);
    return found;
}

// Writes the game's profile: lsfg switch's settings for this title.
inline bool save_profile(const std::uint64_t title_id) {
    char directory[128];
    mkdir("sdmc:/SaltySD/plugins/lsfg-switch", 0777);
    mkdir("sdmc:/SaltySD/plugins/lsfg-switch/profiles", 0777);
    std::snprintf(directory, sizeof(directory), "sdmc:/SaltySD/plugins/lsfg-switch/profiles/%016lX", title_id);
    mkdir(directory, 0777);
    char path[160];
    std::snprintf(path, sizeof(path), "%s/profile.ini", directory);
    // The shipped profile's [title], [builds] and [presentation] stay.
    static char existing[4096];
    std::size_t existing_size = 0;
    if (FILE* const in = std::fopen(path, "rb"); in != nullptr) {
        existing_size = std::fread(existing, 1, sizeof(existing), in);
        std::fclose(in);
        if (existing_size == sizeof(existing)) {
            return false;
        }
    }
    static char text[8192];
    const std::size_t size = lsfg::profile::merge_settings(
        std::string_view{existing, existing_size}, title_id, g_control, text, sizeof(text));
    if (size >= sizeof(text)) {
        return false;
    }
    FILE* const file = std::fopen(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(text, 1, size, file) == size;
    std::fclose(file);
    return written;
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

// ---- pages ----------------------------------------------------------------

class OptimizationsGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", "Optimisations");
        auto* const list = new tsl::elm::List();
        struct Entry {
            const char* name;
            protocol::Optimization bit;
        };
        static constexpr Entry entries[] = {
            {"Waves (640)", protocol::opt_waves},
            {"Direct out (641)", protocol::opt_direct_out},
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
        list->addItem(new tsl::elm::CategoryHeader("renut's optimisations (A/B checked)"));
        for (const Entry& entry : entries) {
            const auto bit = static_cast<std::uint32_t>(entry.bit);
            auto* const item = new tsl::elm::ToggleListItem(entry.name, (g_control.optimizations & bit) != 0);
            item->setStateChangedListener([bit](const bool state) {
                g_control.optimizations = state ? (g_control.optimizations | bit) : (g_control.optimizations & ~bit);
                push_control();
            });
            list->addItem(item);
        }
        frame->setContent(list);
        return frame;
    }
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

inline void write_dump(bool game_running, std::uint64_t title_id);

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
        list->addItem(cycle_item("Mode", [] { return std::string(protocol::mode_name(g_control.mode)); }, [] {
            static constexpr protocol::GenerationMode modes[] = {protocol::GenerationMode::automatic,
                protocol::GenerationMode::x2_base30, protocol::GenerationMode::x3_base30,
                protocol::GenerationMode::x4_base30, protocol::GenerationMode::x2_base60, protocol::GenerationMode::off};
            g_control.mode = next_of(g_control.mode, modes);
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
        list->addItem(cycle_item("Docked refresh", [] { return std::to_string(g_control.docked_refresh_hz) + " Hz"; }, [] {
            static constexpr std::uint8_t rates[] = {60, 90, 100, 120};
            g_control.docked_refresh_hz = next_of(g_control.docked_refresh_hz, rates);
        }));
        list->addItem(cycle_item("Generator height, docked", [] { return number_or(g_control.height_docked, "Max"); }, [] {
            static constexpr std::uint16_t heights[] = {0, 360, 480, 540, 720, 900, 1080};
            g_control.height_docked = next_of(g_control.height_docked, heights);
        }));
        list->addItem(cycle_item("Generator height, handheld", [] { return number_or(g_control.height_handheld, "Max"); }, [] {
            static constexpr std::uint16_t heights[] = {0, 360, 480, 540, 720};
            g_control.height_handheld = next_of(g_control.height_handheld, heights);
        }));
        list->addItem(toggle_item("Low latency", g_control.low_latency));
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
        std::snprintf(status_[2], sizeof(status_[2]), "Gen %u.%02u ms (max %u.%02u) at %ux%u, %u barriers%s",
            status.generation_time_avg_us / 1000U, (status.generation_time_avg_us % 1000U) / 10U,
            status.generation_time_max_us / 1000U, (status.generation_time_max_us % 1000U) / 10U,
            static_cast<unsigned>(status.generator_width), static_cast<unsigned>(status.generator_height),
            static_cast<unsigned>(status.barriers_per_frame), "");
        if (status.checks != 0) {
            const std::size_t used = std::strlen(status_[2]);
            std::snprintf(status_[2] + used, sizeof(status_[2]) - used, ", A/B %u/%u same",
                static_cast<unsigned>(status.checks - status.check_failures), static_cast<unsigned>(status.checks));
        }
        if ((status.flags & protocol::status_upscale_active) != 0) {
            std::snprintf(status_[3], sizeof(status_[3]), "%s from %ux%u, %u.%02u ms", std::string(protocol::filter_name(status.upscale_filter)).c_str(),
                static_cast<unsigned>(status.render_width), static_cast<unsigned>(status.render_height),
                status.upscale_time_us / 1000U, (status.upscale_time_us % 1000U) / 10U);
        } else {
            std::snprintf(status_[3], sizeof(status_[3]), "%.*s", static_cast<int>(status.message_view().size()),
                status.message_view().data());
        }
    }

private:
    std::uint64_t title_id_;
    std::uint32_t tick_{};
    char status_[4][96]{};
};

// What the overlay sees of the runtime, written to the SD card each time
// the main page opens: so a test on the console can be read afterwards.
inline void write_dump(const bool game_running, const std::uint64_t title_id) {
    mkdir("sdmc:/switch/lsfg-switch", 0777);
    FILE* const file = std::fopen("sdmc:/switch/lsfg-switch/overlay-dump.txt", "wb");
    if (file == nullptr) {
        return;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(shmemGetAddr(&_sharedmemory));
    std::fprintf(file, "game_running %d title %016lX shmem 0x%lx\n", game_running ? 1 : 0, title_id,
        static_cast<unsigned long>(base));
    if (base != 0) {
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(base);
        for (std::size_t row = 0; row < 0x300; row += 32) {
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
        std::fprintf(file, "heap: pool %u KiB, short %u; worker %u (1 SDK thread, 2 libnx)\n",
            static_cast<unsigned>(block->diag.counters[protocol::diag_heap_bytes]),
            static_cast<unsigned>(block->diag.counters[protocol::diag_heap_short]),
            static_cast<unsigned>(block->diag.counters[protocol::diag_worker_kind]));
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
        std::fprintf(file, "timeouts %u, worker stage %u\n",
            static_cast<unsigned>(counters[protocol::diag_timeouts]),
            static_cast<unsigned>(counters[protocol::diag_worker_stage]));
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
        std::fprintf(file, "window extend %u (count %u), real acquire wait max %u us\n",
            static_cast<unsigned>(counters[protocol::diag_window_extend] & 0xFFU),
            static_cast<unsigned>(counters[protocol::diag_window_extend] >> 8U),
            static_cast<unsigned>(counters[protocol::diag_present_wait_max_us]));
        std::fprintf(file, "generated vs previous real %.2f, vs current real %.2f, real vs real %.2f; present call max %u us\n",
            static_cast<double>(counters[protocol::diag_gen_vs_prev]) / 100.0,
            static_cast<double>(counters[protocol::diag_gen_vs_cur]) / 100.0,
            static_cast<double>(counters[protocol::diag_prev_vs_cur]) / 100.0,
            static_cast<unsigned>(counters[protocol::diag_present_call_max_us]));
        std::fprintf(file, "game acquire wait max %u us\n", static_cast<unsigned>(counters[protocol::diag_game_acquire_max_us]));
        std::fprintf(file, "generated vs real by thirds: left %.2f, middle %.2f, right %.2f\n",
            static_cast<double>(counters[protocol::diag_third_left]) / 100.0,
            static_cast<double>(counters[protocol::diag_third_middle]) / 100.0,
            static_cast<double>(counters[protocol::diag_third_right]) / 100.0);
        std::fprintf(file, "real frames over 40 ms %u (plugin held over 8 ms in %u); gpu wait max %u us, plugin per frame max %u us\n",
            static_cast<unsigned>(counters[protocol::diag_long_reals]),
            static_cast<unsigned>(counters[protocol::diag_long_reals_ours]),
            static_cast<unsigned>(counters[protocol::diag_gpu_wait_max_us]),
            static_cast<unsigned>(counters[protocol::diag_hook_max_us]));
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
        std::fprintf(file, "control: enabled %u mode %s sequence %llu\n", static_cast<unsigned>(control.enabled),
            mode.c_str(), static_cast<unsigned long long>(control.sequence));
    }
    std::fclose(file);
}

// The entries FPSLocker's main page starts with.
inline void add_menu_entries(tsl::elm::List* const list, const bool game_running, const std::uint64_t title_id) {
    write_dump(game_running, title_id);
    list->addItem(new tsl::elm::CategoryHeader("lsfg switch"));
    if (!game_running || link() == nullptr) {
        list->addItem(new tsl::elm::ListItem("Frame generation", game_running ? "plugin not loaded" : "no game"));
        return;
    }
    auto* const item = new tsl::elm::ListItem("Frame generation and Mako");
    item->setClickListener([title_id](const u64 keys) {
        if ((keys & HidNpadButton_A) == 0) {
            return false;
        }
        tsl::changeTo<MainGui>(title_id);
        return true;
    });
    list->addItem(item);
}

} // namespace lsfg_switch
