// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The main page's panel: what the open game shows and at what resolution,
// and what the plugin costs it. describe() fills it from the plugin's shared
// memory, draw() puts it on the page.

#include "clocks.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/protocol.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace leaven_nx::status_panel {

namespace protocol = lsfg::protocol;
using lsfg::language::english;
using lsfg::language::said;
using lsfg::language::tr;

enum class Tone : std::uint8_t { quiet, good, warning };

struct Row {
    const char* label;
    std::array<char, 96> value{'-', '\0'};
};

struct Panel {
    Tone tone{Tone::quiet};
    std::array<char, 160> state{'\0'};
    std::array<char, 64> place{'\0'};  // empty: the state has the whole line
    // What is on the screen, at what resolution, what the plugin takes for
    // it, and how the console is doing.
    std::array<Row, 9> rows{{{english("Frame rate")}, {english("Real + generated")}, {english("Game resolution")}, {english("Generated frames")},
        {english("Upscaler")}, {english("Plugin GPU time")}, {english("Plugin memory")}, {english("Console GPU")}, {english("Console CPU / RAM")}}};
};

enum Line : std::size_t { rate, split, game, generated, upscaler, cost, memory, gpu, others };
// A thin line above these.
inline constexpr bool starts_group(const std::size_t row) {
    return row == rate || row == game || row == cost || row == gpu;
}

inline constexpr s32 margin = 4;
inline constexpr s32 state_height = 36;
inline constexpr s32 row_height = 23;
inline constexpr s32 group_gap = 9;
inline constexpr s32 card_height = state_height + 9 * row_height + 4 * group_gap + 8;
inline constexpr u16 height = static_cast<u16>(margin + card_height + 12);

template <std::size_t N, typename... Args>
inline void put(std::array<char, N>& out, const char* const format, const Args... args) {
    std::snprintf(out.data(), out.size(), format, args...);
}

// What the upscaler makes of the game's picture: the whole window with
// generation, and by itself no more than the screen has.
struct Size {
    std::uint32_t width{};
    std::uint32_t height{};
};
inline Size upscaled(const protocol::StatusBlock& status) {
    if (status.active_mode != protocol::GenerationMode::off) {
        return {status.swapchain_width, status.swapchain_height};
    }
    const bool docked = (status.flags & protocol::status_docked) != 0;
    const auto along = [](const std::uint32_t drawn, const std::uint32_t window, const std::uint32_t screen) {
        return std::max(drawn, std::min(window, screen));
    };
    return {along(status.render_width, status.swapchain_width, docked ? 1920U : 1280U),
        along(status.render_height, status.swapchain_height, docked ? 1080U : 720U)};
}

// notice: what the user has to do, null for nothing. idle: the upscaler's row
// while it does not run.
inline void describe(Panel& out, const protocol::StatusBlock& status, const protocol::DiagBlock& diag,
    const bool enabled, const char* const notice, const char* const idle) {
    out = Panel{};
    const auto counter = [&diag](const protocol::DiagCounter index) { return diag.counters[index]; };
    const auto u = [](const auto value) { return static_cast<unsigned>(value); };
    const auto fps = [](const std::uint32_t millis) { return static_cast<double>(millis) / 1000.0; };
    const bool generating = status.active_mode != protocol::GenerationMode::off;
    const bool upscaling = (status.flags & protocol::status_upscale_active) != 0;
    const bool smoothing = (status.flags & (protocol::status_fxaa | protocol::status_smaa)) != 0;

    if (notice != nullptr) {
        out.tone = Tone::warning;
        put(out.state, "%s", notice);
    } else if (enabled && !generating && !status.message_view().empty()) {
        out.tone = Tone::warning;
        // The long ones are whole in "Troubleshooting".
        const std::string message = said(status.message_view());
        if (lsfg::language::columns(message) <= 36U) {
            put(out.state, "%s", message.c_str());
        } else {
            put(out.state, "%s", tr("Cannot generate: see Troubleshooting"));
        }
    } else {
        const bool on = generating && status.generated_fps_millis != 0;
        out.tone = on || ((smoothing || upscaling) && !enabled) ? Tone::good : Tone::quiet;
        put(out.state, "%s", on          ? tr("Generating")
                : enabled                ? tr("Starting")
                : smoothing && upscaling ? tr("Upscaler and antialiasing")
                : upscaling              ? tr("Only the upscaler")
                : smoothing              ? tr("Only antialiasing")
                                         : tr("Generation is off"));
        put(out.place, tr("%s, %u Hz"), (status.flags & protocol::status_docked) != 0 ? tr("Docked") : tr("Handheld"),
            u(status.output_refresh_hz));
    }

    put(out.rows[rate].value, "%.1f fps", fps(status.present_fps_millis));
    if (generating) {
        put(out.rows[split].value, "%.1f + %.1f", fps(status.real_fps_millis), fps(status.generated_fps_millis));
        put(out.rows[generated].value, "%ux%u", u(status.generator_width), u(status.generator_height));
    }
    // What the game draws of its window, which may be less than all of it.
    const bool cropped = status.render_width != 0 && status.render_height != 0;
    if (cropped || status.swapchain_width != 0) {
        put(out.rows[game].value, "%ux%u", cropped ? u(status.render_width) : u(status.swapchain_width),
            cropped ? u(status.render_height) : u(status.swapchain_height));
    }
    if (upscaling) {
        const std::string filter = said(protocol::filter_name(status.upscale_filter));
        const Size to = upscaled(status);
        put(out.rows[upscaler].value, tr("%s to %ux%u"), filter.c_str(), u(to.width), u(to.height));
    } else {
        put(out.rows[upscaler].value, "%s", idle);
    }

    // All the plugin gives the GPU for a real frame: the generation, the
    // upscaler, the antialiasing and the copies, averaged over about the last 128.
    const std::uint32_t list_us = counter(protocol::diag_gpu_list_avg_us);
    const std::uint32_t cost_us = list_us != 0 ? list_us : status.generation_time_avg_us;
    if ((generating || upscaling || smoothing) && cost_us != 0) {
        put(out.rows[cost].value, tr("%u.%02u ms a frame"), u(cost_us / 1000U), u((cost_us % 1000U) / 10U));
    }
    const std::uint32_t taken = counter(protocol::diag_heap_bytes);  // KiB
    const std::uint32_t used = std::min(counter(protocol::diag_memory_used_kib), taken);
    if (taken != 0) {
        put(out.rows[memory].value, tr("%u MB (%u in use)"), u((taken + 1023U) >> 10U), u((used + 1023U) >> 10U));
    }
    if (const std::uint32_t mhz = clocks::mhz(1); mhz != 0) {
        put(out.rows[gpu].value, tr("%u%% at %u MHz"), u(clocks::g_load / 10U), u(mhz));
    }
    if (const std::uint32_t cpu = clocks::mhz(0), ram = clocks::mhz(2); cpu != 0 && ram != 0) {
        put(out.rows[others].value, tr("%u / %u MHz"), u(cpu), u(ram));
    }
}

inline void draw(const Panel& panel, tsl::gfx::Renderer* const renderer, const s32 x, const s32 y, const s32 w) {
    renderer->drawRoundedRect(x + 8, y + margin, w - 1, card_height, 12, renderer->aWithOpacity(tsl::tableBGColor));
    const s32 left = x + 22;
    const s32 right = x + w - 7;
    const auto at_right = [&](const char* const text, const s32 at, const tsl::Color color) {
        const std::string value(text);
        renderer->drawString(value, false, right - renderer->getTextDimensions(value, false, 16).first, at, 16,
            renderer->a(color));
    };
    s32 at = y + margin + 25;
    renderer->drawString(panel.state.data(), false, left, at, panel.place[0] != '\0' ? 19 : 16,
        renderer->a(panel.tone == Tone::good ? tsl::healthyRamTextColor
                : panel.tone == Tone::warning ? tsl::warningTextColor
                                              : tsl::sectionTextColor),
        right - left);
    at_right(panel.place.data(), at, tsl::sectionTextColor);
    at = y + margin + state_height;
    for (std::size_t index = 0; index < panel.rows.size(); ++index) {
        if (starts_group(index)) {
            renderer->drawRect(left, at + group_gap / 2, right - left, 1, renderer->a(tsl::separatorColor));
            at += group_gap;
        }
        renderer->drawString(tr(panel.rows[index].label), false, left, at + 17, 16, renderer->a(tsl::sectionTextColor));
        at_right(panel.rows[index].value.data(), at + 17, tsl::infoTextColor);
        at += row_height;
    }
}

} // namespace leaven_nx::status_panel
