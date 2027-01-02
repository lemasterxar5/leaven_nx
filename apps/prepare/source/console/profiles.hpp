// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A game's profile on the card, read and written as the overlay does: what
// is not a setting ([title], [builds], comments) stays as it was.

#include "../app/host.hpp"

#include <cstdint>
#include <string>

namespace leaven::console::profiles {

struct Loaded {
    app::Values values;
    std::string name;  // the one its [title] has
    bool there{};
    bool readable{true};
};

[[nodiscard]] Loaded load(const std::string& root, std::uint64_t id);
[[nodiscard]] bool save(const std::string& root, std::uint64_t id, const app::Values& values);
[[nodiscard]] bool forget(const std::string& root, std::uint64_t id);

// The text of it, empty with none.
[[nodiscard]] std::string text(const std::string& root, std::uint64_t id);

// A profile of another player's in its place: the one there was is kept next
// to it, until it is brought back. Not one of theirs over another: what is
// kept is always the player's.
[[nodiscard]] bool use(const std::string& root, std::uint64_t id, const lsfg::community::Shared& shared);
[[nodiscard]] bool kept_aside(const std::string& root, std::uint64_t id);
[[nodiscard]] bool bring_back(const std::string& root, std::uint64_t id);

// What the plugin wrote of the game: why it stays out, and the frames made.
struct Kept {
    app::Kept out{};
    std::uint64_t grown{};
};
[[nodiscard]] Kept kept(const std::string& root, std::uint64_t id);
[[nodiscard]] bool try_again(const std::string& root, std::uint64_t id);

} // namespace leaven::console::profiles
