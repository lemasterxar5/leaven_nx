// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "options.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/common/profile.hpp>

#include <algorithm>
#include <array>
#include <memory>

namespace leaven::app {
namespace {

using lsfg::language::format;
using lsfg::language::tr;

using Names = std::vector<std::string>;

[[nodiscard]] Names off_on(const Values&) {
    return {tr("Off"), tr("On")};
}

// The values to choose from, with the one it has now among them: a profile
// written by hand can have any, and it is shown as it is.
using Stops = std::vector<std::uint32_t>;
template <typename List>
[[nodiscard]] Stops stops(const List& usual, const std::uint32_t now) {
    Stops out(usual.begin(), usual.end());
    const auto at = std::lower_bound(out.begin(), out.end(), now);
    if (at == out.end() || *at != now) {
        out.insert(at, now);
    }
    return out;
}
[[nodiscard]] std::size_t place(const Stops& values, const std::uint32_t now) noexcept {
    return static_cast<std::size_t>(std::lower_bound(values.begin(), values.end(), now) - values.begin());
}

template <protocol::Optimization bit>
[[nodiscard]] Option optimization(const char* const name, const char* const text, std::vector<Effect> effects,
    const Example example = Example::none, const Focus focus = Focus::middle) {
    Option option{name, text, example, focus, Screen::any, std::move(effects), off_on,
        [](const Values& v) -> std::size_t { return (v.control.optimizations & bit) != 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) {
            v.control.optimizations = on != 0 ? (v.control.optimizations | bit) : (v.control.optimizations & ~std::uint32_t{bit});
        }};
    return option;
}

// One upscaler for both screens, as in the overlay.
[[nodiscard]] bool upscales(const Values& v) noexcept {
    return v.control.upscale_docked.mode != protocol::UpscaleMode::off
        || v.control.upscale_handheld.mode != protocol::UpscaleMode::off;
}

[[nodiscard]] const protocol::UpscaleSettings& upscale(const Values& v) noexcept {
    return v.control.upscale_docked;
}
template <typename Change>
void change_upscale(Values& v, const Change change) {
    change(v.control.upscale_docked);
    v.control.upscale_handheld = v.control.upscale_docked;
}

constexpr std::array<std::uint32_t, 7> docked_heights{360, 480, 512, 540, 720, 900, 1080};
constexpr std::array<std::uint32_t, 5> handheld_heights{360, 480, 512, 540, 720};
constexpr std::array<std::uint32_t, 6> flat_steps{0, 10, 20, 40, 60, 100};
constexpr std::array<std::uint32_t, 6> time_limits{0, 6000, 8000, 10000, 12000, 16000};
constexpr std::array<std::uint32_t, 11> sharp_steps{0, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000};
constexpr std::array<std::uint32_t, 14> reserve_steps{0, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 112, 128};

[[nodiscard]] Names numbers(const Stops& values, const char* const zero, const char* const pattern, const std::uint32_t divide = 1) {
    Names names;
    for (const std::uint32_t value : values) {
        names.push_back(value == 0 ? std::string(zero) : format(pattern, static_cast<unsigned>(value / divide)));
    }
    return names;
}

[[nodiscard]] std::uint32_t height_of(const Values& v, const bool docked) noexcept {
    return lsfg::policy::generator_max_height(docked, docked ? v.control.height_docked : 0U,
        docked ? 0U : v.control.height_handheld, v.control.max_height);
}

[[nodiscard]] Stops docked_stops(const Values& v) {
    return stops(docked_heights, height_of(v, true));
}
[[nodiscard]] Stops handheld_stops(const Values& v) {
    return stops(handheld_heights, height_of(v, false));
}
[[nodiscard]] Stops sharp_stops(const Values& v) {
    return stops(sharp_steps, upscale(v).sharpness_milli);
}
[[nodiscard]] Stops flat_stops(const Values& v) {
    return stops(flat_steps, upscale(v).flat_milli);
}
[[nodiscard]] Stops time_stops(const Values& v) {
    return stops(time_limits, v.control.max_generation_time_us);
}
// From the running game there is no Off: the switch under it is that, and
// the step after Off would be set aside before the start (as the overlay's).
[[nodiscard]] Stops reserve_stops(const Values& v) {
    Stops out = stops(reserve_steps, v.reserve_mb);
    if (v.reserve_running) {
        out.erase(out.begin());
    }
    return out;
}

// The memory bar's stops, as the overlay's.
[[nodiscard]] Stops memory_stops(const Values& v) {
    static const Stops usual = [] {
        Stops out{0};
        for (std::uint32_t mb = protocol::min_memory_mb; mb <= 64U; mb += 2U) {
            out.push_back(mb);
        }
        for (std::uint32_t mb = 72; mb <= protocol::max_memory_mb; mb += mb < 96U ? 8U : 16U) {
            out.push_back(mb);
        }
        return out;
    }();
    return stops(usual, v.control.memory_mb);
}

[[nodiscard]] std::vector<Group> make() {
    std::vector<Group> out;

    // ---- Main ---------------------------------------------------------------
    Group main{"Main", {}};
    main.options.push_back({"Frame Generation",
        "Puts a new frame between every two of the game, so 30 fps look like 60. The game does not run faster: it looks "
        "smoother, and what you press takes a little longer to show. A game that already runs at 60 needs a TV at 120 Hz.",
        Example::motion, Focus::middle, Screen::any, {{"Much smoother", true}, {"Uses GPU", false}, {"A little more delay", false}},
        off_on, [](const Values& v) -> std::size_t { return v.control.enabled != 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) { v.control.enabled = on != 0 ? 1 : 0; },
        [](const Values& v) {
            return std::string(v.control.enabled != 0 ? tr("On from the game's next start.")
                    : upscales(v) && v.control.antialiasing != protocol::Antialiasing::off
                    ? tr("Off: only the upscaler and the antialiasing run.")
                    : upscales(v) ? tr("Off: only the upscaler runs.")
                    : v.control.antialiasing != protocol::Antialiasing::off
                    ? tr("Off: only the antialiasing runs.")
                    : tr("Off: the game runs as if leaven_nx was not there."));
        }});
    main.options.push_back({"Docked height",
        "How many lines the generated frames have on the TV. More lines keep more detail in them and cost more GPU and memory. "
        "The game's own frames never change. If the game stutters with Frame Generation on, lower this first.",
        Example::generated, Focus::street, Screen::docked, {{"Sharper", true}, {"More GPU", false}, {"More memory", false}},
        [](const Values& v) { return numbers(docked_stops(v), "", tr("%u lines")); },
        [](const Values& v) { return place(docked_stops(v), height_of(v, true)); },
        [](Values& v, const std::size_t at) { v.control.height_docked = static_cast<std::uint16_t>(docked_stops(v)[at]); }, nullptr, true});
    main.options.push_back({"Handheld height",
        "The same for the console's own screen, which has 720 lines. In handheld mode the GPU runs slower, so the usual "
        "value is lower; on a screen this small it is hard to tell.",
        Example::generated, Focus::street, Screen::handheld, {{"Sharper", true}, {"More GPU", false}, {"More battery", false}},
        [](const Values& v) { return numbers(handheld_stops(v), "", tr("%u lines")); },
        [](const Values& v) { return place(handheld_stops(v), height_of(v, false)); },
        [](Values& v, const std::size_t at) { v.control.height_handheld = static_cast<std::uint16_t>(handheld_stops(v)[at]); }, nullptr, true});
    out.push_back(std::move(main));

    // ---- Upscaler -----------------------------------------------------------
    Group upscaler{"Upscaler", {}};
    upscaler.options.push_back({"Mode",
        "For games that draw fewer pixels than the screen has. Instead of stretching their picture, it rebuilds the edges. "
        "It works with Frame Generation on or off. In a game that stretches its own picture there is nothing for it to do.",
        Example::upscaler, Focus::letters, Screen::any, {{"Sharper", true}, {"More GPU", false}},
        [](const Values&) { return Names{tr("Off"), tr("Auto"), tr("Always")}; },
        [](const Values& v) { return static_cast<std::size_t>(upscale(v).mode); },
        [](Values& v, const std::size_t at) {
            change_upscale(v, [at](protocol::UpscaleSettings& s) { s.mode = static_cast<protocol::UpscaleMode>(at); });
        },
        [](const Values& v) {
            return std::string(upscale(v).mode == protocol::UpscaleMode::off ? tr("Off in this game: the example shows what it would do.")
                    : v.control.enabled == 0 ? tr("Works with Frame Generation off too. On from the game's next start.")
                                             : "");
        }});
    upscaler.options.push_back({"Filter",
        "How the picture is rebuilt. Mako gives the best result for its cost. FSR 1 is AMD's: a little sharper, and it takes "
        "over twice as long. Bilinear is a plain stretch, the cheapest of the three.",
        Example::upscaler, Focus::letters, Screen::any, {},
        [](const Values&) { return Names{"Mako", "FSR 1", tr("Bilinear")}; },
        [](const Values& v) { return static_cast<std::size_t>(upscale(v).filter); },
        [](Values& v, const std::size_t at) {
            change_upscale(v, [at](protocol::UpscaleSettings& s) { s.filter = static_cast<protocol::UpscaleFilter>(at); });
        }});
    upscaler.options.push_back({"Sharpness",
        "How much the edges stand out. Too much draws a halo around them and brings out noise. It costs nothing, so choose "
        "what looks best to you.",
        Example::upscaler, Focus::letters, Screen::any, {},
        [](const Values& v) { return numbers(sharp_stops(v), "0%", "%u%%", 10); },
        [](const Values& v) { return place(sharp_stops(v), upscale(v).sharpness_milli); },
        [](Values& v, const std::size_t at) {
            const auto value = static_cast<std::uint16_t>(sharp_stops(v)[at]);
            change_upscale(v, [value](protocol::UpscaleSettings& s) { s.sharpness_milli = value; });
        }, nullptr, true});
    upscaler.options.push_back({"Smooth edges",
        "Straightens the staircase on slanted edges before upscaling. For games that draw without antialiasing; in one that "
        "already smooths its edges it only takes GPU time. With Mako and FSR 1.",
        Example::upscaler, Focus::tail, Screen::any, {{"Fewer jagged edges", true}, {"More GPU", false}}, off_on,
        [](const Values& v) -> std::size_t { return upscale(v).smooth_edges != 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) {
            change_upscale(v, [on](protocol::UpscaleSettings& s) { s.smooth_edges = on != 0 ? 1 : 0; });
        },
        [](const Values& v) {
            return std::string(upscale(v).filter == protocol::UpscaleFilter::bilinear ? tr("It does nothing with the Bilinear filter.")
                    : v.control.antialiasing != protocol::Antialiasing::off ? tr("Not used while Antialiasing is on: that one smooths them already.")
                                                                           : "");
        }});
    upscaler.options.push_back({"Skip flat areas",
        "Uses a plain filter where there is nearly no detail, such as a clear sky, to save GPU time. The higher it is, the "
        "more it skips, and faint textures start to look soft.",
        Example::upscaler, Focus::middle, Screen::any, {{"Less GPU", true}, {"Softer textures", false}},
        [](const Values& v) { return numbers(flat_stops(v), tr("Off"), "%u"); },
        [](const Values& v) { return place(flat_stops(v), upscale(v).flat_milli); },
        [](Values& v, const std::size_t at) {
            const auto value = static_cast<std::uint16_t>(flat_stops(v)[at]);
            change_upscale(v, [value](protocol::UpscaleSettings& s) { s.flat_milli = value; });
        }});
    upscaler.options.push_back({"FP16",
        "Mako with numbers of half the size, which this GPU works out faster, where the package brings that form. Leave it on. "
        "Smooth edges always uses full size numbers.",
        Example::upscaler, Focus::letters, Screen::any, {{"Less GPU", true}}, off_on,
        [](const Values& v) -> std::size_t { return upscale(v).fp16 != 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) { change_upscale(v, [on](protocol::UpscaleSettings& s) { s.fp16 = on != 0 ? 1 : 0; }); }});
    out.push_back(std::move(upscaler));

    // ---- Image --------------------------------------------------------------
    Group image{"Image", {}};
    image.options.push_back({"Antialiasing",
        "Smooths the staircase on the edges of all the game draws, its menus and letters too. FXAA is the lighter one and softens "
        "the picture a little. SMAA follows each edge and keeps it sharper. In a game that already smooths its edges it only takes GPU time.",
        Example::antialiasing, Focus::tail, Screen::any, {{"Fewer jagged edges", true}, {"More GPU", false}},
        [](const Values&) { return Names{tr("Off"), "FXAA", "SMAA"}; },
        [](const Values& v) { return std::min<std::size_t>(static_cast<std::size_t>(v.control.antialiasing), 2U); },
        [](Values& v, const std::size_t at) { v.control.antialiasing = static_cast<protocol::Antialiasing>(at); },
        [](const Values& v) {
            return std::string(v.control.antialiasing == protocol::Antialiasing::off
                    ? tr("Off in this game: the example shows what SMAA would do.")
                    : tr("Works with Frame Generation off too. On from the game's next start."));
        }});
    image.options.push_back(optimization<protocol::opt_light>("Light form",
        "A shorter way of making each generated frame, in about half the GPU time and with 4 MB less. The picture is not the "
        "same as the full one, though in our tests it was as close to the real frame. If something moving looks wrong, try it off.",
        {{"Half the GPU time", true}, {"Less memory", true}}, Example::generated, Focus::street));
    image.options.push_back(optimization<protocol::opt_agree>("Less ghosting",
        "Where the two real frames do not match, looks for the movement they agree on instead of mixing them, so what moves "
        "fast leaves less of a double image. It costs very little GPU time and works only with Light form.",
        {{"Cleaner movement", true}, {"More GPU", false}}, Example::generated, Focus::street));
    image.options.push_back({"Preset",
        "The network that follows what moves. Performance is the light one. Balanced and Conservative use the full one, "
        "which costs about twice the GPU time and rarely looks better.",
        Example::generated, Focus::street, Screen::any, {},
        [](const Values&) { return Names{tr("Performance"), tr("Balanced"), tr("Conservative")}; },
        [](const Values& v) { return std::size_t{2} - std::min<std::size_t>(static_cast<std::size_t>(v.control.preset), 2U); },
        [](Values& v, const std::size_t at) { v.control.preset = static_cast<protocol::QualityPreset>(2U - at); }});
    image.options.push_back({"Flow scale",
        "The size at which movement is looked for. 1/4 is the fastest and follows fast movement best. 1/1 looks at every "
        "detail and can cost more than twice as much.",
        Example::generated, Focus::street, Screen::any, {},
        [](const Values&) { return Names{"1/4", "1/2", "1/1"}; },
        [](const Values& v) -> std::size_t { return v.control.flow_denominator >= 4 ? 0U : v.control.flow_denominator >= 2 ? 1U : 2U; },
        [](Values& v, const std::size_t at) { v.control.flow_denominator = static_cast<std::uint8_t>(at == 0 ? 4 : at == 1 ? 2 : 1); }});
    image.options.push_back(optimization<protocol::opt_scale_once>("Scale generated frame once",
        "Stretches the generated frame to the screen in one step instead of two. It saves GPU time and memory when the "
        "height is lower than the screen. The filter is another, so the frame is not the same to the last pixel.",
        {{"Less GPU", true}, {"Less memory", true}}, Example::generated, Focus::street));
    image.options.push_back(optimization<protocol::opt_few_copies>("Fewer copies",
        "Takes each frame from where the game draws it, without copying it whole first. It needs the option above, and does "
        "nothing with the upscaler or the antialiasing on. The game's own frames do not change; a generated one may, in a "
        "pixel here and there.",
        {{"Less GPU", true}, {"Less memory", true}}));
    out.push_back(std::move(image));

    // ---- Pacing -------------------------------------------------------------
    Group pacing{"Pacing", {}};
    pacing.options.push_back({"Steady pace",
        "Keeps every frame on screen for the same time, even when the game's speed goes up and down a little. Off, each one "
        "is shown as soon as it is ready.",
        Example::none, Focus::middle, Screen::any, {{"Smoother", true}}, off_on,
        [](const Values& v) -> std::size_t { return v.control.pace_as_ready == 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) { v.control.pace_as_ready = on != 0 ? 0 : 1; }});
    pacing.options.push_back({"Low latency under 30 fps",
        "When the game runs below 30 fps, it waits for its last frame to be on screen before preparing the next one. What "
        "you press shows sooner and the pace is steadier.",
        Example::none, Focus::middle, Screen::any, {{"Less delay", true}, {"Steadier", true}}, off_on,
        [](const Values& v) -> std::size_t { return v.control.low_latency != 0 ? 1U : 0U; },
        [](Values& v, const std::size_t on) { v.control.low_latency = on != 0 ? 1 : 0; }});
    pacing.options.push_back({"Max generation time",
        "If making a frame takes longer than this, that frame is left out and only the game's is shown. Useful in scenes "
        "where the GPU cannot keep up. Off: every generated frame is shown.",
        Example::none, Focus::middle, Screen::any, {}, [](const Values& v) { return numbers(time_stops(v), tr("Off"), tr("%u ms"), 1000); },
        [](const Values& v) { return place(time_stops(v), v.control.max_generation_time_us); },
        [](Values& v, const std::size_t at) { v.control.max_generation_time_us = time_stops(v)[at]; }});
    pacing.options.push_back(optimization<protocol::opt_one_frame>("One frame at a time",
        "The game waits for each generated frame before it goes on. There is less delay and the pace is steadier, but the "
        "GPU needs time to spare or the game loses fps.",
        {{"Less delay", true}, {"Needs spare GPU", false}}));
    pacing.options.push_back(optimization<protocol::opt_two_frames>("Room for two frames",
        "Room for a second frame, taken from the game's own memory, so the game does not stop while one is generated. For "
        "games that lose fps although the GPU is not busy. One frame at a time wins over it.",
        {{"More fps", true}, {"More delay", false}, {"More memory", false}}));
    pacing.options.push_back(optimization<protocol::opt_early_start>("Start next frame early",
        "Lets the game prepare its next frame while the last one is generated. Only for the few games that share their own "
        "screen memory, such as Super Mario Odyssey. In the others it does nothing.",
        {{"More fps", true}, {"Some games only", false}}));
    pacing.options.push_back(optimization<protocol::opt_start_at_once>("Generate at once",
        "Starts to generate as soon as the game's frame is drawn. It helps a few games that wait with the GPU free. If the "
        "picture breaks or the game closes, turn it off.",
        {{"Less waiting", true}, {"Some games only", false}}));
    out.push_back(std::move(pacing));

    // ---- Memory -------------------------------------------------------------
    Group memory{"Memory", {}};
    memory.options.push_back({"Memory for the generator",
        "The most memory the generator may take while you play. Auto takes what the height needs. If the overlay says Not "
        "enough memory, go up a little at a time: too much can close the game.",
        Example::none, Focus::middle, Screen::any, {},
        [](const Values& v) { return numbers(memory_stops(v), tr("Auto"), tr("%u MB")); },
        [](const Values& v) { return place(memory_stops(v), v.control.memory_mb); },
        [](Values& v, const std::size_t at) { v.control.memory_mb = static_cast<std::uint16_t>(memory_stops(v)[at]); }, nullptr, true});
    memory.options.push_back({"Set aside for this game",
        "Memory kept for the plugin before the game starts, for games that have none to spare. The overlay says how much is "
        "missing. The game gets that much less: if it no longer starts, lower this here.",
        Example::none, Focus::middle, Screen::any, {{"Frame Generation can run", true}, {"The game has less", false}},
        [](const Values& v) {
            return numbers(reserve_stops(v), tr("Off"), v.reserve_running ? tr("up to %u MB") : tr("%u MB"));
        },
        [](const Values& v) { return place(reserve_stops(v), v.reserve_mb); },
        [](Values& v, const std::size_t at) { v.reserve_mb = reserve_stops(v)[at]; }, nullptr, true});
    memory.options.push_back({"Take it from the running game",
        "Takes that memory once the game is running, not before it starts. For games that do not start with less, such as "
        "Tears of the Kingdom. Not every game allows it.",
        Example::none, Focus::middle, Screen::any, {{"The game starts", true}, {"Some games only", false}}, off_on,
        [](const Values& v) -> std::size_t { return v.reserve_running ? 1U : 0U; },
        [](Values& v, const std::size_t on) {
            if ((on != 0) == v.reserve_running) {
                return;
            }
            v.reserve_running = on != 0;
            if (on != 0) {
                v.reserve_start_mb = v.reserve_mb;
                // The most to take when nothing was chosen, as in the overlay.
                v.reserve_mb = v.reserve_mb == 0 ? 64U : v.reserve_mb;
            } else {
                // Not the same amount before the start: Tears of the Kingdom
                // does not start with it.
                v.reserve_mb = v.reserve_start_mb;
            }
        }});
    out.push_back(std::move(memory));

    // ---- Speed --------------------------------------------------------------
    Group speed{"Speed", {}};
    speed.options.push_back(optimization<protocol::opt_recorded>("Recorded lists",
        "Writes the GPU's orders once and repeats them in every frame. It saves a little CPU. The picture is the same.", {{"Less CPU", true}}));
    speed.options.push_back(optimization<protocol::opt_waves>("Waves",
        "Orders the generator's steps so the GPU stops half as many times between them. The picture is the same.", {{"Less GPU", true}}));
    speed.options.push_back(optimization<protocol::opt_compute_wait>("Compute-engine waits",
        "The generator's steps wait for each other without the GPU changing engines in between. The picture is the same.",
        {{"Less GPU", true}}));
    speed.options.push_back(optimization<protocol::opt_blit_copies>("2D blit copies",
        "Copies pictures with the GPU's 2D engine, which is faster. The picture is the same.", {{"Less GPU", true}}));
    speed.options.push_back(optimization<protocol::opt_direct_out>("Direct output",
        "The last step writes the generated frame straight to its place, with no copy after it. It is checked in each game "
        "and used only if the picture is the same.",
        {{"Less GPU", true}}));
    speed.options.push_back(optimization<protocol::opt_sampler_base_level>("Base-level samplers",
        "Reads pictures at one level of detail only. The picture is the same and the difference is small: leave it off unless "
        "you want to try.",
        {}));
    speed.options.push_back(optimization<protocol::opt_mako_direct>("Mako direct, RGBA games",
        "Mako writes the game's frame straight to its place, with no copy after it. For games whose screen is in RGBA order. "
        "The picture is the same.",
        {{"Less GPU", true}}));
    speed.options.push_back(optimization<protocol::opt_mako_direct_bgr>("Mako direct, BGRA games",
        "The same for games whose screen is in BGRA order.", {{"Less GPU", true}}));
    out.push_back(std::move(speed));
    return out;
}

} // namespace

bool Option::is_switch() const noexcept {
    return names == &off_on;
}

std::span<const Group> groups() {
    static const std::vector<Group> all = make();
    return all;
}

std::optional<Values> read_values(const std::string_view text) {
    const auto from = std::make_unique<lsfg::profile::Profile>();
    if (!lsfg::succeeded(lsfg::profile::parse(text, *from))) {
        return std::nullopt;
    }
    Values out;
    if (from->has_settings) {
        out.control = from->settings;
    }
    out.reserve_mb = from->presentation.reserve_mb;
    out.reserve_running = from->presentation.reserve_mb != 0 && from->presentation.reserve_running;
    return out;
}

} // namespace leaven::app
