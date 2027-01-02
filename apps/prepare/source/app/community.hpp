// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Profiles made by other players: how they are written to be shared, the list
// they are downloaded in, and the form on GitHub one is sent with. The list is
// made by scripts/community-profiles.py, in the repository's "community"
// branch, of the forms that were accepted.

#include "options.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

// The settings of a profile in one line, "height_docked=720 antialiasing=smaa":
// what is not as it comes, and nothing of the player's.
[[nodiscard]] std::string pack_profile(std::string_view profile);

// The profile a packed one makes for a game, as the plugin reads it; empty
// when it is not one. The screen's refresh stays the player's: refresh_hz.
[[nodiscard]] std::string unpack_profile(std::string_view packed, std::uint64_t id, std::string_view name, std::uint8_t refresh_hz);

// What the pages show of a profile's text.
[[nodiscard]] std::optional<Values> read_values(std::string_view profile);

struct SharedProfile {
    std::uint32_t number{};  // its form's
    std::uint64_t game{};
    std::string game_name;
    std::string title;
    std::string by;
    std::string date;     // "2027-01-02"
    std::string version;  // leaven_nx's
    std::string notes;
    std::string settings;  // packed
    bool docked{};         // where it was tried
    bool handheld{};
};

// The newest first; those this version cannot read are left out. known:
// whether it was the list at all.
[[nodiscard]] std::vector<SharedProfile> read_shared(std::string_view json, bool& known);

// The form, filled in: what the QR code has.
[[nodiscard]] std::string share_address(std::string_view packed, std::uint64_t id, std::string_view name, std::string_view version);

// A QR code: side x side squares, dark where true.
struct Code {
    int side{};
    std::vector<bool> dark;

    [[nodiscard]] bool at(const int x, const int y) const noexcept {
        return dark[static_cast<std::size_t>(y * side + x)];
    }
};
[[nodiscard]] Code make_code(const std::string& text);  // side 0: it does not fit

} // namespace leaven::app
