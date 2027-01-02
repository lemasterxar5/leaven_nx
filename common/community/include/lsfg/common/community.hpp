// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The community's profiles, for the overlay and the app: a game's settings in
// one line, the list they are published in, how far each one is to be
// trusted, and putting one in the place of the player's own.
//
// The list is in the branch "community" of the repository: index.json has
// them all and games/<title id>.json those of a game. What a player shares
// goes to service/share, which opens an issue, and the workflow community.yml
// puts it in the list. The service gives the lists too, with each profile from
// the moment it is shared. Nothing in them is written by a player: the
// settings and what was measured with them.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsfg::community {

// Where the lists are. The branch's own files come up to five minutes late:
// they are for when the service does not answer.
enum class Source : std::uint8_t { service, branch };
inline constexpr std::array sources{Source::service, Source::branch};
[[nodiscard]] std::string list_address(Source source);
[[nodiscard]] std::string game_address(Source source, std::uint64_t id);
// {"share": "https://..."}: where to send one. Not there while it is closed.
inline constexpr const char* service_address = "https://raw.githubusercontent.com/lemasterxar5/leaven_nx/community/share.json";

// -1, 0 or 1: a is older, the same, or newer. "v0.1.10" is newer than "0.1.9".
[[nodiscard]] int compare_versions(std::string_view a, std::string_view b) noexcept;

// What a profile has that is not as it comes, in one line: "enabled=true
// flow=2". Empty with nothing of its own, or one that cannot be read. Not the
// dock's refresh, which is of the player's screen, nor what only measures.
[[nodiscard]] std::string pack_profile(std::string_view profile);
// A whole profile.ini from it. Empty when it is not one: nothing in it is
// used then. Never more than one generated frame.
[[nodiscard]] std::string unpack_profile(
    std::string_view packed, std::uint64_t id, std::string_view name, std::uint8_t refresh_hz);

struct Shared {
    std::uint32_t number{};  // its issue's
    std::uint64_t game{};
    std::string game_name;
    std::string date;      // "2027-01-02"
    std::string version;   // leaven_nx's it was made with
    std::string verified;  // and the one it was verified with, empty when it was not
    std::string settings;  // packed
    bool docked{};
    // Measured while playing, 0 for what was not: frames a second in tenths,
    // the GPU's time for the plugin and the GPU's clock.
    std::uint32_t real{};
    std::uint32_t made{};
    std::uint32_t cost_us{};
    std::uint32_t gpu_mhz{};
};

enum class Trust : std::uint8_t { verified, unverified, very_old };

struct List {
    bool known{};  // it was a list
    // Older than this is very old: several versions have come out since.
    std::string old_before;
    std::vector<Shared> profiles;  // the most trusted first, and of those the newest
};
[[nodiscard]] List read_list(std::string_view json);
// A source's answer, known when it was one. The service always has a list,
// and in the branch a file that is not there is one with none.
[[nodiscard]] List read_answer(Source source, long status, std::string_view json);
[[nodiscard]] bool same_list(const List& a, const List& b) noexcept;
[[nodiscard]] Trust trust_of(const Shared& shared, std::string_view old_before) noexcept;

// In English: tr() when they are shown.
[[nodiscard]] const char* trust_name(Trust trust) noexcept;
[[nodiscard]] const char* trust_text(Trust trust) noexcept;
// "30 + 30 fps", or "60 fps" without generation; empty when it was not measured.
[[nodiscard]] std::string rate_text(const Shared& shared);

// What is sent to share one (service/share).
[[nodiscard]] std::string share_text(const Shared& shared);
// Where to send it, from service_address; empty when it is not one.
[[nodiscard]] std::string read_service(std::string_view json);
enum class Sent : std::uint8_t { done, again_later, refused };
[[nodiscard]] Sent read_sent(long status) noexcept;
// After sending it, what the service answered: the list with it, when it did
// not come with it yet.
void add_sent(List& list, Shared shared, std::string_view json);

// In a game's folder, which has to be there. The player's own profile is kept
// next to it, and a second one of the community does not take its place.
inline constexpr std::string_view mark = "; A profile of the community";
[[nodiscard]] bool use(const std::string& folder, const Shared& shared);
[[nodiscard]] bool kept_aside(const std::string& folder);
[[nodiscard]] bool bring_back(const std::string& folder);
// The number of the community's profile in use, none with the player's own.
[[nodiscard]] std::optional<std::uint32_t> in_use(std::string_view profile) noexcept;

} // namespace lsfg::community
