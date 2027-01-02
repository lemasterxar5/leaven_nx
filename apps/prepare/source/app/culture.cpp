// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "culture.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace leaven::app {

std::uint64_t add_grown(const std::string_view text) noexcept {
    std::uint64_t total = 0;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        // Without its end it was being written when the console went off.
        if (text[at] == '+' && end < text.size()) {
            std::uint64_t frames = 0;
            const char* const last = text.data() + end;
            const std::from_chars_result read = std::from_chars(text.data() + at + 1U, last, frames);
            if (read.ec == std::errc{} && read.ptr == last && frames < (1ULL << 48U)) {
                total += frames;
            }
        }
        at = end + 1U;
    }
    return total;
}

int cells_of(const std::uint64_t frames) noexcept {
    if (frames == 0) {
        return 0;
    }
    // Four after an hour at 30 a second, thirteen after ten.
    const double cells = 1.0 + std::floor(std::sqrt(static_cast<double>(frames) / 6000.0));
    return static_cast<int>(std::min(cells, static_cast<double>(most_cells)));
}

std::string grouped(std::uint64_t number) {
    std::string out = std::to_string(number);
    for (std::size_t at = out.size(); at > 3U;) {
        at -= 3U;
        out.insert(at, 1, ' ');
    }
    return out;
}

Seat cell_seat(const int index) noexcept {
    // As the seeds of a sunflower: the same room for each one.
    constexpr float turn = 2.3999632F;
    const auto n = static_cast<float>(index);
    const float away = std::sqrt((mother_radius + 8.0F) * (mother_radius + 8.0F) + n * 128.0F);
    return {std::cos(n * turn - 0.8F) * away, std::sin(n * turn - 0.8F) * away};
}

float colony_radius(const int cells) noexcept {
    if (cells <= 0) {
        return mother_radius;
    }
    const Seat last = cell_seat(cells - 1);
    return std::sqrt(last.x * last.x + last.y * last.y) + cell_radius;
}

Dish place_colonies(const std::vector<float>& radii, const float dish_radius) {
    constexpr float apart = 7.0F;
    Dish dish;
    float outside = 1.0F;
    for (std::size_t index = 0; index < radii.size(); ++index) {
        const float r = radii[index];
        Seat place;
        // Around the middle and further out until there is room.
        for (int step = 0; index != 0; ++step) {
            const auto n = static_cast<float>(step);
            const float away = 4.0F * std::sqrt(n);
            place = {std::cos(n * 2.3999632F) * away, std::sin(n * 2.3999632F) * away};
            const bool free = std::none_of(dish.middles.begin(), dish.middles.end(), [&](const Seat& other) {
                const float dx = place.x - other.x;
                const float dy = place.y - other.y;
                const float room = r + radii[static_cast<std::size_t>(&other - dish.middles.data())] + apart;
                return dx * dx + dy * dy < room * room;
            });
            if (free) {
                break;
            }
        }
        dish.middles.push_back(place);
        outside = std::max(outside, std::sqrt(place.x * place.x + place.y * place.y) + r);
    }
    dish.scale = std::min(1.0F, dish_radius / outside);
    return dish;
}

} // namespace leaven::app
