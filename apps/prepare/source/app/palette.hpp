// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The colours of the pages, and what moves from one thing to another in them.

#include "canvas.hpp"

#include <cmath>
#include <cstdint>

namespace leaven::app {

// Under the microscope: blue is the game's, coral what leaven_nx adds to it.
inline constexpr Colour night{0x0A, 0x13, 0x18};
inline constexpr Colour deep{0x04, 0x08, 0x0A};
inline constexpr Colour panel{0x0E, 0x1B, 0x22};
inline constexpr Colour raised{0x1A, 0x2E, 0x39};
inline constexpr Colour line{0x2C, 0x43, 0x50};
inline constexpr Colour ink{0xEA, 0xF6, 0xFD};
inline constexpr Colour soft{0xAE, 0xC5, 0xD1};
inline constexpr Colour faint{0x7A, 0x93, 0xA0};
inline constexpr Colour real{0xB3, 0xDB, 0xF5};
inline constexpr Colour made{0xFF, 0x8A, 0x70};
inline constexpr Colour on_bright{0x07, 0x14, 0x1C};
inline constexpr Colour warn{0xEC, 0xC4, 0x6E};
inline constexpr Colour good{0x8F, 0xE0, 0xB0};
inline constexpr Colour bad{0xFF, 0x7F, 0xA5};

inline constexpr float edge = 48.0F;
inline constexpr float foot = 664.0F;

[[nodiscard]] constexpr float mix(const float from, const float to, const float part) noexcept {
    return from + (to - from) * part;
}

[[nodiscard]] constexpr Colour mix(const Colour from, const Colour to, const float part) noexcept {
    const auto one = [part](const std::uint8_t a, const std::uint8_t b) {
        return static_cast<std::uint8_t>(mix(static_cast<float>(a), static_cast<float>(b), part));
    };
    return {one(from.r, to.r), one(from.g, to.g), one(from.b, to.b), one(from.a, to.a)};
}

// How much of the way to go in this frame.
[[nodiscard]] inline float ease(const float seconds, const float speed) noexcept {
    return 1.0F - std::exp(-seconds * speed);
}

} // namespace leaven::app
