// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Every setting of a game's profile, by the names the overlay gives them:
// its values, what it does in a few sentences, and what the preview has to
// show for it.

#include <lsfg/common/protocol.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

namespace protocol = lsfg::protocol;

// What a profile keeps that can be changed here.
struct Values {
    protocol::ControlBlock control{};
    std::uint32_t reserve_mb{};
    bool reserve_running{};
    // What was set aside before the start when "from the running game" was
    // turned on: what turning it off goes back to. Not in the profile.
    std::uint32_t reserve_start_mb{};
};

// What the preview compares for an option.
enum class Example : std::uint8_t {
    none,       // it changes no picture
    motion,     // the game's frames alone, and with the generated ones
    generated,  // a frame really drawn, and the generated one in its place
    upscaler,   // the game's picture stretched, and upscaled
    antialiasing,  // the game's picture as it draws it, and smoothed
};
inline constexpr std::size_t example_count = 5;

// The part of the model it is best seen in.
enum class Focus : std::uint8_t { middle, tail, letters, street };

// Which screen the option is for: both, or one of them.
enum class Screen : std::uint8_t { any, docked, handheld };

struct Effect {
    const char* text;
    bool good;
};

// The texts are in English here: tr() when they are shown.
struct Option {
    const char* name;
    const char* text;
    Example example{Example::none};
    Focus focus{Focus::middle};
    Screen screen{Screen::any};
    std::vector<Effect> effects;  // of turning it on, or up
    // Its values in words, those of the language in use; the one it has and how
    // to set another.
    std::vector<std::string> (*names)(const Values&);
    std::size_t (*get)(const Values&);
    void (*set)(Values&, std::size_t);
    // A line about the value it has; empty for none.
    std::string (*note)(const Values&){};
    bool slider{};

    // Off and On, and nothing else.
    [[nodiscard]] bool is_switch() const noexcept;
};

struct Group {
    const char* name;
    std::vector<Option> options;
};

[[nodiscard]] std::span<const Group> groups();

// A profile's values, nothing when it cannot be read.
[[nodiscard]] std::optional<Values> read_values(std::string_view profile);

} // namespace leaven::app
