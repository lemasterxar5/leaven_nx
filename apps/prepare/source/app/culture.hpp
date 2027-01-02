// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The culture: every game is a colony, and grows with the frames generated in
// it. What the plugin wrote of them (grown.txt), how many cells they make and
// where each colony goes in the dish.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

// The sum of the "+N" lines; what is not one is left out.
[[nodiscard]] std::uint64_t add_grown(std::string_view text) noexcept;

// Cells around the first one: one more at once, later ones take longer.
[[nodiscard]] int cells_of(std::uint64_t frames) noexcept;
inline constexpr int most_cells = 40;

// "1 234 567"
[[nodiscard]] std::string grouped(std::uint64_t number);

struct Seat {
    float x{};
    float y{};
};
// Where the cell number index (from 0) goes, from the middle of its colony.
[[nodiscard]] Seat cell_seat(int index) noexcept;
inline constexpr float mother_radius = 30.0F;
inline constexpr float cell_radius = 9.5F;

[[nodiscard]] float colony_radius(int cells) noexcept;

struct Dish {
    std::vector<Seat> middles;  // in the order of what was given
    float scale{1.0F};          // all of it, to fit
};
// Colonies of these radii, largest first, none over another, in a round dish.
[[nodiscard]] Dish place_colonies(const std::vector<float>& radii, float dish_radius);

} // namespace leaven::app
