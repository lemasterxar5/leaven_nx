// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/profile.hpp>
#include <lsfg/instrument/presentation.hpp>

#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

void require(const bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

constexpr std::string_view paper_mario_profile = R"(; a comment
[title]
name = Paper Mario: The Thousand-Year Door
title_id = 0100ECD018EBE000
supported = false

[builds]
1.0.1 = 0EFFE4AF1DEC3A79

[presentation]
present_interval = 2
swapchain_buffers = 3
handheld_width = 1280
handheld_height = 720
texture_format = 0x25
)";

void test_profile_parse() {
    lsfg::profile::Profile profile{};
    require(lsfg::succeeded(lsfg::profile::parse(paper_mario_profile, profile)), "profile parses");
    require(profile.title_id == 0x0100ECD018EBE000ULL, "title id");
    require(!profile.supported, "supported flag");
    require(profile.name_view() == "Paper Mario: The Thousand-Year Door", "title name");
    require(profile.build_count == 1, "one recorded build");
    require(profile.builds[0].version_view() == "1.0.1", "build version");
    require(profile.builds[0].build_id == 0x0EFFE4AF1DEC3A79ULL, "build id");
    require(profile.presentation.present_interval == 2, "present interval");
    require(profile.presentation.swapchain_buffers == 3, "swapchain buffers");
    require(profile.presentation.handheld_width == 1280, "handheld width");
    require(profile.presentation.texture_format == 0x25, "hexadecimal format");

    const lsfg::profile::BuildEntry* const found
        = profile.find_build(0x0EFFE4AF1DEC3A79ULL);
    require(found != nullptr && found->version_view() == "1.0.1", "build lookup");
    require(profile.find_build(1) == nullptr, "unknown build is not found");
}

void test_profile_refusals() {
    const auto refused = [](const std::string_view text, const char* message) {
        lsfg::profile::Profile profile{};
        require(lsfg::profile::parse(text, profile) == lsfg::ErrorCode::invalid_argument, message);
    };

    refused("[title]\nsupported = true\n", "a profile without a title id");
    refused("[title]\ntitle_id = 0100ECD018EBE00\n", "a title id of the wrong length");
    refused("[title]\ntitle_id = 0100ECD018EBE00G\n", "a title id that is not hexadecimal");
    refused("[title]\ntitle_id = 0100ECD018EBE000\nsupported = maybe\n", "an unreadable flag");
    refused(
        "[title]\ntitle_id = 0100ECD018EBE000\ntitle_id = 0100ECD018EBE000\n",
        "a repeated title id");
    refused("title_id = 0100ECD018EBE000\n", "a key outside any section");
    refused("[title\ntitle_id = 0100ECD018EBE000\n", "an unterminated section header");
    refused("[title]\ntitle_id = 0100ECD018EBE000\n[builds]\n1.0.0 = short\n", "a short build id");
    refused(
        "[title]\ntitle_id = 0100ECD018EBE000\n[builds]\n1.0.0 = 0EFFE4AF1DEC3A79\n"
        "1.0.1 = 0EFFE4AF1DEC3A79\n",
        "the same build recorded twice");
    refused(
        "[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\npresent_interval = 300\n",
        "a present interval that does not fit");

    std::string many = "[title]\ntitle_id = 0100ECD018EBE000\n[builds]\n";
    for (std::size_t index = 0; index <= lsfg::profile::max_builds; ++index) {
        many += "1.0.";
        many += static_cast<char>('0' + static_cast<char>(index));
        many += " = 0EFFE4AF1DEC3A7";
        many += static_cast<char>('0' + static_cast<char>(index));
        many += '\n';
    }
    refused(many, "more builds than the profile can hold");

    refused(std::string(lsfg::profile::max_text_size + 1U, ' '), "a profile that is too large");
}

void test_profile_forward_compatibility() {
    constexpr std::string_view text = "[title]\ntitle_id = 0100ECD018EBE000\nfuture_key = 7\n"
                                      "[future_section]\nanything = at all\n";
    lsfg::profile::Profile profile{};
    require(lsfg::succeeded(lsfg::profile::parse(text, profile)), "unknown keys are ignored");
    require(profile.title_id == 0x0100ECD018EBE000ULL, "known keys still parse");
}

void test_targeting() {
    lsfg::profile::Profile profile{};
    require(lsfg::succeeded(lsfg::profile::parse(paper_mario_profile, profile)), "profile parses");

    constexpr std::uint64_t title = 0x0100ECD018EBE000ULL;
    constexpr std::uint64_t build = 0x0EFFE4AF1DEC3A79ULL;

    require(
        lsfg::succeeded(
            lsfg::profile::check(profile, title, build, lsfg::profile::Targeting::strict)),
        "the recorded build is allowed");
    require(
        lsfg::profile::check(profile, title + 1, build, lsfg::profile::Targeting::strict)
            == lsfg::ErrorCode::title_not_allowed,
        "another title is refused");
    require(
        lsfg::profile::check(profile, title, build + 1, lsfg::profile::Targeting::strict)
            == lsfg::ErrorCode::build_not_allowed,
        "an unrecorded build is refused under strict targeting");
    require(
        lsfg::succeeded(
            lsfg::profile::check(profile, title, build + 1, lsfg::profile::Targeting::permissive)),
        "an unrecorded build is allowed under permissive targeting");

    const lsfg::profile::Profile empty{};
    require(
        lsfg::profile::check(empty, 0, 0, lsfg::profile::Targeting::permissive)
            == lsfg::ErrorCode::title_not_allowed,
        "an unparsed profile refuses everything");
}

// leaven_nx's per-title settings: parsed, refused when out of range, and
// written back by the overlay in a form that parses to the same block.
void test_profile_settings() {
    constexpr std::string_view text = R"([title]
title_id = 0100ECD018EBE000

[presentation]
window_textures = 4
reserve_mb = 34
nv_memory_mb = 24

[lsfg]
enabled = true
mode = x3_30
preset = balanced
flow = 2
low_latency = false
docked_refresh = 90
steady_pace = false
antialiasing = smaa
height_docked = 900
height_handheld = 540
max_height = 720
memory_mb = 28
fps_target = 30
opt_waves = false
opt_sampler_base_level = true
opt_one_frame = true
opt_scale_once = true
opt_few_copies = false
opt_two_frames = true
opt_early_start = true
opt_start_at_once = true
opt_light = false

[upscale]
docked = always
filter_docked = bilinear
sharpness_docked = 250
flat_docked = 40
fp16_docked = false
edges_docked = true
handheld = off
)";
    lsfg::profile::Profile profile;
    require(lsfg::succeeded(lsfg::profile::parse(text, profile)), "settings parse");
    require(profile.has_settings, "settings are recorded");
    const lsfg::protocol::ControlBlock& settings = profile.settings;
    require(settings.enabled == 1 && settings.mode == lsfg::protocol::GenerationMode::x3_base30, "mode");
    require(settings.preset == lsfg::protocol::QualityPreset::balanced && settings.flow_denominator == 2, "preset and flow");
    require(settings.low_latency == 0 && settings.docked_refresh_hz == 90, "latency and refresh");
    require(settings.pace_as_ready == 1, "the steady pace off");
    require(settings.antialiasing == lsfg::protocol::Antialiasing::smaa, "antialiasing");
    require(settings.height_docked == 900 && settings.height_handheld == 540, "heights");
    require(settings.fps_target == 30, "limiter target");
    require(settings.memory_mb == 28, "the memory bar");
    {
        // The overlay's save, read back; without the key, none.
        char saved[8192];
        const std::size_t size = lsfg::profile::merge_settings(text, 0x0100ECD018EBE000ULL, settings, saved, sizeof(saved));
        lsfg::profile::Profile again;
        require(size < sizeof(saved) && lsfg::succeeded(lsfg::profile::parse({saved, size}, again)), "saved settings parse");
        require(again.settings.memory_mb == 28, "the memory bar is saved");
        require(again.settings.antialiasing == lsfg::protocol::Antialiasing::smaa, "the antialiasing is saved");
        for (const auto& [value, good] : {std::pair{"0", true}, {"16", true}, {"128", true}, {"15", false}, {"129", false}, {"x", false}}) {
            lsfg::profile::Profile bar;
            const std::string one = std::string("[title]\ntitle_id = 0100ECD018EBE000\n[lsfg]\nenabled = true\nmemory_mb = ") + value + "\n";
            require(lsfg::succeeded(lsfg::profile::parse(one, bar)) == good, "the memory bar's range");
        }
    }
    require((settings.optimizations & lsfg::protocol::opt_waves) == 0, "an optimisation off");
    require((settings.optimizations & lsfg::protocol::opt_sampler_base_level) != 0, "an optimisation on");
    require((settings.optimizations & lsfg::protocol::opt_one_frame) != 0, "one frame at a time on");
    require((settings.optimizations & lsfg::protocol::opt_scale_once) != 0, "the frame scaled once on");
    require((settings.optimizations & lsfg::protocol::opt_few_copies) == 0, "fewer copies off");
    require((settings.optimizations & lsfg::protocol::opt_two_frames) != 0, "room for two frames on");
    require((settings.optimizations & lsfg::protocol::opt_early_start) != 0, "the next frame early on");
    require((settings.optimizations & lsfg::protocol::opt_start_at_once) != 0, "generate at once on");
    require((settings.optimizations & lsfg::protocol::opt_light) == 0, "the light form off");
    require((settings.optimizations & lsfg::protocol::opt_blit_copies) != 0
            && (settings.optimizations & lsfg::protocol::opt_recorded) != 0,
        "the rest keep their defaults");
    require(settings.upscale_docked.mode == lsfg::protocol::UpscaleMode::always, "docked upscale");
    require(settings.upscale_docked.filter == lsfg::protocol::UpscaleFilter::bilinear, "docked filter");
    require(settings.upscale_docked.sharpness_milli == 250 && settings.upscale_docked.flat_milli == 40, "docked Mako");
    require(settings.upscale_docked.fp16 == 0, "docked precision");
    require(settings.upscale_docked.smooth_edges == 1 && settings.upscale_handheld.smooth_edges == 0,
        "smooth edges, docked only");
    require(settings.upscale_handheld.mode == lsfg::protocol::UpscaleMode::off, "handheld upscale");
    require(profile.presentation.window_textures == 4, "window textures");
    require(profile.presentation.reserve_mb == 34, "reserved memory");
    require(profile.presentation.nv_memory_mb == 24, "nvdrv memory");
    {
        lsfg::profile::Profile plain;
        require(lsfg::succeeded(lsfg::profile::parse("[title]\ntitle_id = 0100ECD018EBE000\n", plain)), "plain");
        require(plain.presentation.window_textures == lsfg::profile::Presentation::window_textures_auto,
            "window textures default to auto");
        require(plain.settings.pace_as_ready == 0, "the steady pace on by default");
        require(plain.settings.memory_mb == 0, "no memory bar by default");
        require(plain.settings.antialiasing == lsfg::protocol::Antialiasing::off, "no antialiasing by default");
        lsfg::profile::Profile shared;
        require(lsfg::succeeded(lsfg::profile::parse(
                    "[title]\ntitle_id = 0100F8F0000A2000\n[presentation]\nwindow_textures = shared\n", shared))
                && shared.presentation.window_textures == lsfg::profile::Presentation::window_textures_shared,
            "a window shared with the game's textures");
        // When the reserve is taken: before the start unless the profile says.
        require(!plain.presentation.reserve_running && !profile.presentation.reserve_running,
            "the reserve set aside before the start by default");
        lsfg::profile::Profile running;
        require(lsfg::succeeded(lsfg::profile::parse(
                    "[title]\ntitle_id = 0100F2C0115B6000\n[presentation]\nreserve_mb = 32\nreserve_when = running\n",
                    running))
                && running.presentation.reserve_running && running.presentation.reserve_mb == 32,
            "a reserve taken while the game runs");
        lsfg::profile::Profile start;
        require(lsfg::succeeded(lsfg::profile::parse(
                    "[title]\ntitle_id = 0100F2C0115B6000\n[presentation]\nreserve_when = start\n", start))
                && !start.presentation.reserve_running,
            "a reserve taken before the start");
        // The game's own allocator, asked for the rest only when told to.
        require(!plain.presentation.ask_game && !running.presentation.ask_game && !start.presentation.ask_game,
            "the game is not asked for more by default");
        const std::string_view asking = "[title]\ntitle_id = 0100000000010000\n[presentation]\n"
                                        "window_textures = shared\nreserve_mb = 12\nask_game = true\n";
        lsfg::profile::Profile asks;
        require(lsfg::succeeded(lsfg::profile::parse(asking, asks)) && asks.presentation.ask_game
                && asks.presentation.reserve_mb == 12 && !asks.presentation.reserve_running,
            "what the reserve lacks asked of the game");
        lsfg::profile::Profile not_asked;
        require(lsfg::succeeded(lsfg::profile::parse(
                    "[title]\ntitle_id = 0100000000010000\n[presentation]\nreserve_mb = 12\nask_game = false\n",
                    not_asked))
                && !not_asked.presentation.ask_game,
            "and not when it says no");
        // The overlay's two ways of writing the profile keep it.
        std::array<char, 4096> kept{};
        const std::size_t with_settings = lsfg::profile::merge_settings(
            asking, 0x0100000000010000ULL, settings, kept.data(), kept.size());
        lsfg::profile::Profile saved_asks;
        require(with_settings < kept.size()
                && lsfg::succeeded(lsfg::profile::parse({kept.data(), with_settings}, saved_asks))
                && saved_asks.presentation.ask_game && saved_asks.presentation.reserve_mb == 12,
            "kept by the overlay's save");
        const std::size_t with_amount
            = lsfg::profile::with_reserve(asking, 0x0100000000010000ULL, 14, false, kept.data(), kept.size());
        lsfg::profile::Profile raised_asks;
        require(with_amount < kept.size()
                && lsfg::succeeded(lsfg::profile::parse({kept.data(), with_amount}, raised_asks))
                && raised_asks.presentation.ask_game && raised_asks.presentation.reserve_mb == 14,
            "and with another amount");
    }

    std::array<char, 4096> written{};
    const std::size_t size = lsfg::profile::write_settings(settings, written.data(), written.size());
    require(size < written.size(), "the settings fit");
    std::string round = "[title]\ntitle_id = 0100ECD018EBE000\n";
    round.append(written.data(), size);
    lsfg::profile::Profile again;
    require(lsfg::succeeded(lsfg::profile::parse(round, again)), "written settings parse");
    // The FPS limiter's fields are read from old profiles but no longer
    // written: they come back as the defaults.
    auto expected = settings;
    const lsfg::protocol::ControlBlock defaults{};
    expected.fps_target = defaults.fps_target;
    expected.display_sync = defaults.display_sync;
    require(std::memcmp(&again.settings, &expected, sizeof(expected)) == 0, "written settings round-trip");

    // The overlay's save keeps what it does not own.
    {
        const std::string_view shipped = "; comment\n[title]\ntitle_id = 0100ECD018EBE000\n[builds]\n1.0.1 = "
                                         "0EFFE4AF1DEC3A79\n[lsfg]\nenabled = false\n[presentation]\nwindow_textures = 4\n"
                                         "[upscale]\ndocked = off\n";
        std::array<char, 4096> merged{};
        const std::size_t merged_size
            = lsfg::profile::merge_settings(shipped, 0x0100ECD018EBE000ULL, settings, merged.data(), merged.size());
        require(merged_size < merged.size(), "merged fits");
        const std::string_view text_out{merged.data(), merged_size};
        require(text_out.starts_with("; comment\n[title]"), "the head is kept");
        require(text_out.find("enabled = false") == std::string_view::npos, "the old settings are gone");
        lsfg::profile::Profile parsed;
        require(lsfg::succeeded(lsfg::profile::parse(text_out, parsed)), "merged parses");
        require(parsed.build_count == 1 && parsed.presentation.window_textures == 4, "builds and presentation kept");
        require(std::memcmp(&parsed.settings, &expected, sizeof(expected)) == 0, "merged settings");
        const std::size_t fresh_size
            = lsfg::profile::merge_settings({}, 0x0100ECD018EBE000ULL, settings, merged.data(), merged.size());
        lsfg::profile::Profile fresh;
        require(fresh_size < merged.size()
                && lsfg::succeeded(lsfg::profile::parse({merged.data(), fresh_size}, fresh))
                && fresh.title_id == 0x0100ECD018EBE000ULL,
            "a new profile gets its title");
    }

    // The overlay's reserve: [presentation]'s reserve_mb set, the rest kept.
    {
        const std::string_view shipped = "; reserve_mb is the plugin's pool\n[title]\ntitle_id = 010035F022078000\n"
                                         "[presentation]\n; for docked play\nreserve_mb = 80\nwindow_textures = 5\n"
                                         "[lsfg]\nenabled = true\n";
        std::array<char, 4096> out{};
        const std::size_t lowered
            = lsfg::profile::with_reserve(shipped, 0x010035F022078000ULL, 64, false, out.data(), out.size());
        require(lowered < out.size(), "the reserve fits");
        const std::string text_out{out.data(), lowered};
        lsfg::profile::Profile parsed;
        require(lsfg::succeeded(lsfg::profile::parse(text_out, parsed)), "a profile with a new reserve parses");
        require(parsed.presentation.reserve_mb == 64, "the new reserve");
        require(parsed.presentation.window_textures == 5 && parsed.settings.enabled == 1, "the rest kept");
        require(text_out.find("reserve_mb = 80") == std::string::npos, "the old reserve gone");
        require(text_out.starts_with("; reserve_mb is the plugin's pool\n") && text_out.find("; for docked play") != std::string::npos,
            "comments kept, those naming the key too");

        const std::size_t removed
            = lsfg::profile::with_reserve(text_out, 0x010035F022078000ULL, 0, false, out.data(), out.size());
        lsfg::profile::Profile none;
        require(removed < out.size() && lsfg::succeeded(lsfg::profile::parse({out.data(), removed}, none))
                && none.presentation.reserve_mb == 0 && none.presentation.window_textures == 5,
            "a reserve of 0 takes the key out");

        // Taken from the running game: a new amount, then set aside before
        // the start instead, and nothing at all.
        const std::string_view late = "[title]\ntitle_id = 0100F2C0115B6000\n[presentation]\n; reserve_when = start\n"
                                      "reserve_when = running\nreserve_whenever = 1\nreserve_mb = 32\n[lsfg]\nenabled = true\n";
        const std::size_t raised
            = lsfg::profile::with_reserve(late, 0x0100F2C0115B6000ULL, 40, true, out.data(), out.size());
        lsfg::profile::Profile still_late;
        require(raised < out.size() && lsfg::succeeded(lsfg::profile::parse({out.data(), raised}, still_late))
                && still_late.presentation.reserve_mb == 40 && still_late.presentation.reserve_running,
            "a new amount from the running game");
        {
            const std::string late_out{out.data(), raised};
            const auto count = [&late_out](const std::string_view what) {
                std::size_t found = 0;
                for (std::size_t at = late_out.find(what); at != std::string::npos; at = late_out.find(what, at + 1)) {
                    ++found;
                }
                return found;
            };
            require(count("\nreserve_when = ") == 1 && count("\nreserve_mb = ") == 1, "each key once");
            require(count("; reserve_when = start\n") == 1 && count("reserve_whenever = 1\n") == 1,
                "comments and other keys that begin the same are kept");
            std::array<char, 4096> other{};
            const std::size_t before
                = lsfg::profile::with_reserve(late_out, 0x0100F2C0115B6000ULL, 40, false, other.data(), other.size());
            lsfg::profile::Profile early;
            require(before < other.size() && lsfg::succeeded(lsfg::profile::parse({other.data(), before}, early))
                    && early.presentation.reserve_mb == 40 && !early.presentation.reserve_running,
                "set aside before the start");
            const std::size_t nothing
                = lsfg::profile::with_reserve(late_out, 0x0100F2C0115B6000ULL, 0, true, other.data(), other.size());
            const std::string_view nothing_out{other.data(), nothing};
            lsfg::profile::Profile neither;
            require(nothing < other.size() && lsfg::succeeded(lsfg::profile::parse(nothing_out, neither))
                    && neither.presentation.reserve_mb == 0 && !neither.presentation.reserve_running
                    && nothing_out.find("\nreserve_when = ") == std::string_view::npos,
                "with no amount, no word on when");
            // Off and on again: the same file as the first time.
            const std::string off{nothing_out};
            const std::size_t again_size
                = lsfg::profile::with_reserve(off, 0x0100F2C0115B6000ULL, 40, true, other.data(), other.size());
            require(std::string_view(other.data(), again_size) == late_out, "off and on again leaves the same file");
        }
        const std::size_t saved = lsfg::profile::merge_settings(
            {out.data(), raised}, 0x0100F2C0115B6000ULL, settings, written.data(), written.size());
        lsfg::profile::Profile after_save;
        require(saved < written.size() && lsfg::succeeded(lsfg::profile::parse({written.data(), saved}, after_save))
                && after_save.presentation.reserve_mb == 40 && after_save.presentation.reserve_running,
            "and the overlay's save keeps it");

        const std::string_view bare = "[title]\ntitle_id = 0100ECD018EBE000\n[lsfg]\nenabled = true";
        const std::size_t added = lsfg::profile::with_reserve(bare, 0x0100ECD018EBE000ULL, 48, true, out.data(), out.size());
        lsfg::profile::Profile with_section;
        require(added < out.size() && lsfg::succeeded(lsfg::profile::parse({out.data(), added}, with_section))
                && with_section.presentation.reserve_mb == 48 && with_section.presentation.reserve_running
                && with_section.settings.enabled == 1,
            "a profile without [presentation] gets one");

        const std::size_t fresh = lsfg::profile::with_reserve({}, 0x0100ECD018EBE000ULL, 32, false, out.data(), out.size());
        lsfg::profile::Profile made;
        require(fresh < out.size() && lsfg::succeeded(lsfg::profile::parse({out.data(), fresh}, made))
                && made.title_id == 0x0100ECD018EBE000ULL && made.presentation.reserve_mb == 32,
            "a new profile gets its title and reserve");
        std::array<char, 16> tiny{};
        require(lsfg::profile::with_reserve(shipped, 0x010035F022078000ULL, 64, true, tiny.data(), tiny.size()) == tiny.size(),
            "too small an output says so");
    }

    for (const std::string_view bad : {
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[lsfg]\nmode = x5\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[lsfg]\nflow = 3\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[lsfg]\nheight_docked = 100\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[upscale]\nsharpness_docked = 2000\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[upscale]\ndocked = sometimes\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\nwindow_textures = 2\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\nwindow_textures = 6\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\nreserve_mb = 129\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\nreserve_when = later\n"},
             std::string_view{"[title]\ntitle_id = 0100ECD018EBE000\n[presentation]\nask_game = maybe\n"},
         }) {
        lsfg::profile::Profile refused;
        require(!lsfg::succeeded(lsfg::profile::parse(bad, refused)), "a bad setting is refused");
    }
}

void test_profile_path() {
    std::array<char, 128> path{};
    require(
        lsfg::profile::path_for("sdmc:/SaltySD/plugins/lsfg-nx/profiles", 0x0100ECD018EBE000ULL,
            path),
        "path fits");
    require(
        std::string_view(path.data())
            == "sdmc:/SaltySD/plugins/lsfg-nx/profiles/0100ECD018EBE000/profile.ini",
        "path text");
    require(!lsfg::profile::path_for(std::string(120, 'x'), 0, path), "an overlong root is refused");
}

// The profiles the package ships are parsed on console and nowhere else, so a
// typo in one is worth a thirty minute play session to discover. Parse them
// here instead, where a wrong build ID costs a test run.
void test_shipped_profiles() {
    std::size_t checked = 0;

    for (const std::filesystem::directory_entry& entry :
        std::filesystem::directory_iterator{LSFG_PROFILES_DIR}) {
        std::ifstream file(entry.path() / "profile.ini", std::ios::binary);
        require(file.is_open(), "a profile directory holds a profile.ini");

        const std::string text{
            std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        lsfg::profile::Profile profile{};
        require(lsfg::succeeded(lsfg::profile::parse(text, profile)), "a shipped profile parses");

        // The plugin finds a profile by the title ID the running process
        // reports, so a record filed under any other directory is unreachable.
        std::array<char, 17> identifier{};
        lsfg::profile::format_id(profile.title_id, identifier);
        require(
            entry.path().filename().string() == identifier.data(),
            "a profile directory names the title the profile records");

        require(profile.name_size != 0, "a shipped profile names its title");
        for (std::size_t index = 0; index < profile.build_count; ++index) {
            require(profile.builds[index].build_id != 0, "a recorded build has a build ID");
        }
        ++checked;
    }

    require(checked != 0, "the shipped profiles were found");
}

lsfg::instrument::TextureRecord make_texture(const std::uint64_t handle,
    const std::uint64_t offset) {
    lsfg::instrument::TextureRecord texture{};
    texture.handle = handle;
    texture.memory_pool = 0xdead'0000ULL;
    texture.pool_address = 0x8000'0000ULL;
    texture.pool_cpu_address = 0x9000'0000ULL;
    texture.texture_address = texture.pool_address + offset;
    texture.storage_offset = offset;
    texture.storage_size = 0x30'0000;
    texture.pool_size = 0x90'0000;
    texture.storage_alignment = 0x1000;
    texture.width = 1280;
    texture.height = 720;
    texture.depth = 1;
    texture.levels = 1;
    texture.samples = 1;
    texture.format = 0x25;
    texture.flags = 0x10;
    texture.target = 1;
    texture.stride = 0;
    texture.pool_flags = 0x12;
    texture.storage_class = 2;
    return texture;
}

void test_texture_log() {
    lsfg::instrument::TextureLog log;
    require(log.find(0) == nullptr, "a null handle is never found");

    log.record(make_texture(0x1000, 0));
    log.record(make_texture(0x2000, 0x30'0000));
    require(log.size() == 2, "two textures recorded");
    require(log.find(0x1000) != nullptr, "first texture found");

    lsfg::instrument::TextureRecord updated = make_texture(0x1000, 0x60'0000);
    log.record(updated);
    require(log.size() == 2, "a rebuilt texture replaces its record rather than adding one");
    require(log.find(0x1000)->storage_offset == 0x60'0000, "the newest record wins");

    for (std::size_t index = 0; index < lsfg::instrument::TextureLog::capacity; ++index) {
        log.record(make_texture(0x1'0000 + index, index));
    }
    require(log.size() == lsfg::instrument::TextureLog::capacity, "the log stays bounded");
    require(log.find(0x1000) == nullptr, "an overwritten texture is gone");
    require(log.observed() == lsfg::instrument::TextureLog::capacity + 3U, "every texture counted");

    // A window's textures (display) outlive any number of others built after
    // them, and give their place to another window's only.
    lsfg::instrument::TextureLog windows;
    for (std::uint64_t index = 0; index < 3; ++index) {
        lsfg::instrument::TextureRecord window = make_texture(0x5000 + index, index * 0x30'0000);
        window.flags = lsfg::instrument::TextureLog::flag_display | 0x8U;
        windows.record(window);
    }
    for (std::size_t index = 0; index < 3 * lsfg::instrument::TextureLog::capacity; ++index) {
        windows.record(make_texture(0x2'0000 + index, index));
    }
    for (std::uint64_t index = 0; index < 3; ++index) {
        require(windows.find(0x5000 + index) != nullptr, "a window's texture keeps its place");
    }
    require(windows.find(0x2'0000) == nullptr, "an ordinary texture still gives its place");
    require(windows.size() == lsfg::instrument::TextureLog::capacity, "the log stays bounded with windows in it");
    for (std::uint64_t index = 0; index < lsfg::instrument::TextureLog::capacity; ++index) {
        lsfg::instrument::TextureRecord window = make_texture(0x6000 + index, index);
        window.flags = lsfg::instrument::TextureLog::flag_display;
        windows.record(window);
    }
    require(windows.find(0x5000) == nullptr, "a newer window's textures take a window's place");
}

void test_swapchain_map() {
    lsfg::instrument::TextureLog log;
    for (std::size_t index = 0; index < 3; ++index) {
        log.record(make_texture(0x1000 + index, index * 0x30'0000));
    }

    const std::array<std::uint64_t, 3> handles{0x1000, 0x1001, 0x1002};
    lsfg::instrument::SwapchainMap map{};
    require(map.adopt(0xabc0, handles, log), "the swapchain is adopted");
    require(map.complete(), "every texture resolved");
    require(map.uniform, "the textures share a layout");
    require(map.index_of(0x1001) == 1, "index lookup");
    require(map.index_of(0x9999) == lsfg::instrument::SwapchainMap::capacity, "unknown handle");

    const std::array<std::uint64_t, 2> partial{0x1000, 0x7777};
    require(map.adopt(0xabc0, partial, log), "a partly unknown swapchain is still adopted");
    require(!map.complete(), "an unresolved texture leaves the map incomplete");
    require(!map.uniform, "an incomplete map is never uniform");

    lsfg::instrument::TextureRecord odd = make_texture(0x2222, 0);
    odd.height = 1080;
    log.record(odd);
    const std::array<std::uint64_t, 2> mixed{0x1000, 0x2222};
    require(map.adopt(0xabc0, mixed, log), "a mixed swapchain is adopted");
    require(map.complete(), "both textures resolved");
    require(!map.uniform, "differing layouts are not uniform");

    lsfg::instrument::TextureRecord different_storage = make_texture(0x3333, 0x30'0000);
    different_storage.storage_class = 3;
    log.record(different_storage);
    const std::array<std::uint64_t, 2> storage_mismatch{0x1000, 0x3333};
    require(map.adopt(0xabc0, storage_mismatch, log), "storage classes are recorded");
    require(!map.uniform, "differing storage classes are not one import layout");

    const std::array<std::uint64_t, 9> too_many{};
    require(!map.adopt(0xabc0, too_many, log), "an oversized swapchain is refused");
    require(!map.adopt(0xabc0, {}, log), "an empty swapchain is refused");
}

void test_textures_in_builder() {
    using lsfg::instrument::textures_in_builder;
    lsfg::instrument::TextureLog log;
    for (std::uint64_t index = 0; index < 5; ++index) {
        log.record(make_texture(0x1000 + index * 0xC0, index * 0x30'0000));
    }
    static const std::array<std::uint64_t, 5> list{0x1000, 0x10C0, 0x1180, 0x1240, 0x1300};
    static const std::array<std::uint64_t, 3> other{0x1000, 0x10C0, 0x7777};
    static const std::array<std::uint64_t, 3> twice{0x1000, 0x10C0, 0x1000};
    const auto address = [](const auto& array) { return reinterpret_cast<std::uint64_t>(array.data()); };
    // Only these are memory: anything else read would be a crash.
    const lsfg::instrument::Readable readable = [](const std::uintptr_t at, const std::size_t bytes) noexcept {
        const auto within = [at, bytes](const auto& array) {
            const auto start = reinterpret_cast<std::uintptr_t>(array.data());
            return at >= start && at + bytes <= start + sizeof(array);
        };
        return within(list) || within(other) || within(twice);
    };

    lsfg::instrument::WindowBuilderWords builder{0xdead0000, 0x77, 0xFFFFFF03, address(list), 0, 0, 0, 0};
    require(textures_in_builder(builder, log, readable).count == 3, "the count is one byte");
    require(textures_in_builder(builder, log, readable).address == address(list), "the list is the game's");
    builder = {0, 0, 5, 0, 0, 0, 0, address(list)};
    require(textures_in_builder(builder, log, readable).count == 5, "the list may be in any word");
    builder = {address(other), 0, 3, address(twice), address(list), 0, 0, 0};
    require(textures_in_builder(builder, log, readable).address == address(list),
        "a list with something else in it, or a texture twice, is not the window's");
    builder = {0, 0, 3, address(other), 0, 0, 0, 0};
    require(textures_in_builder(builder, log, readable).count == 0, "a texture never built is no texture");
    builder = {0, 0, 3, address(list) + 4, 0x9999'9998, 1, 0, 0};
    require(textures_in_builder(builder, log, readable).count == 0, "what cannot be read is not");
    builder = {0, 0, 6, address(list), 0, 0, 0, 0};
    require(textures_in_builder(builder, log, readable).count == 0, "nor past the end of the list");
    for (const std::uint64_t count : {0U, 9U, 0xFFU}) {
        builder = {0, 0, count, address(list), 0, 0, 0, 0};
        require(textures_in_builder(builder, log, readable).count == 0, "a count no window has");
    }
}

void test_event_trace_is_bounded() {
    lsfg::instrument::EventTrace trace;
    for (std::size_t index = 0; index < lsfg::instrument::EventTrace::capacity + 10U; ++index) {
        trace.push(lsfg::instrument::EventKind::queue_present_texture, index, 1, index);
    }
    require(trace.full(), "the trace fills");
    require(trace.view().size() == lsfg::instrument::EventTrace::capacity, "bounded size");
    require(trace.dropped() == 10, "later events are dropped rather than displacing earlier ones");
    require(trace.view().front().detail == 0, "the first call is kept");
    require(
        trace.view().back().detail == lsfg::instrument::EventTrace::capacity - 1U,
        "the trace holds a prefix of the call order");
}

void test_present_timeline_pacing() {
    lsfg::instrument::PresentTimeline timeline;
    timeline.set_expected_interval_us(33'333, 4000);

    const std::uint64_t frame = lsfg::instrument::us_to_ticks(33'333);
    std::uint64_t tick = frame;
    for (std::int32_t index = 0; index < 60; ++index) {
        timeline.on_acquire_begin(tick);
        timeline.on_acquire_end(tick + lsfg::instrument::us_to_ticks(100), index % 3);
        timeline.on_submit(tick + lsfg::instrument::us_to_ticks(20'000));
        timeline.on_fence(tick + lsfg::instrument::us_to_ticks(20'100));
        timeline.on_present(tick + lsfg::instrument::us_to_ticks(30'000), index % 3);
        tick += frame;
    }

    require(timeline.presents() == 60, "every present counted");
    require(timeline.acquires() == 60, "every acquire counted");
    require(timeline.sequence_faults() == 0, "a well ordered stream has no faults");
    require(timeline.outliers() == 0, "a steady stream has no pacing outliers");
    require(timeline.present_interval().count == 59, "intervals need two presents");

    const std::uint64_t mean = timeline.present_interval().mean();
    require(mean > 33'000 && mean < 33'700, "the mean interval is the frame time");
    require(timeline.acquire_block().max <= 101, "acquire blocking time");
    require(timeline.submit_to_present().mean() == 10'000, "submit to present gap");

    require(timeline.histogram()[8] == 59, "every interval lands in the 32 to 36 ms bucket");
}

void test_present_timeline_faults() {
    lsfg::instrument::PresentTimeline timeline;
    timeline.set_expected_interval_us(33'333, 4000);

    const std::uint64_t frame = lsfg::instrument::us_to_ticks(33'333);
    timeline.on_acquire_begin(0);
    timeline.on_acquire_end(0, 0);
    timeline.on_present(frame, 0);

    // A present of a texture the game does not hold, which is what a
    // mis-scheduled generated frame would look like from the outside.
    timeline.on_present(frame * 2, 1);
    require(timeline.sequence_faults() == 1, "presenting an unacquired texture is a fault");

    // A doubled present rate, which is what pass-through must never produce.
    timeline.on_acquire_begin(frame * 2);
    timeline.on_acquire_end(frame * 2, 2);
    timeline.on_present(frame * 2 + (frame / 2), 2);
    require(timeline.outliers() == 1, "a halved interval is an outlier");

    timeline.reset_intervals();
    require(timeline.outliers() == 0, "a reset drops the derived timings");
    require(timeline.presents() == 3, "a reset keeps the totals");
    require(timeline.present_interval().count == 0, "a reset drops the interval distribution");
}

} // namespace

int main() {
    test_profile_parse();
    test_profile_refusals();
    test_profile_forward_compatibility();
    test_targeting();
    test_profile_settings();
    test_profile_path();
    test_shipped_profiles();
    test_texture_log();
    test_swapchain_map();
    test_textures_in_builder();
    test_event_trace_is_bounded();
    test_present_timeline_pacing();
    test_present_timeline_faults();

    std::cout << "instrumentation tests passed\n";
    return EXIT_SUCCESS;
}
