// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The published versions, and what to do with each file of a package.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

struct Release {
    std::string version;  // "0.1.1"
    std::string notes;    // Markdown, as published
    std::string url;      // the package's
    std::string sha256;   // in lower case; empty when GitHub does not say
    std::uint64_t size{};
};

// Below 0 when a is older than b, above when it is newer. "v" and what
// follows the numbers do not count.
[[nodiscard]] int compare_versions(std::string_view a, std::string_view b) noexcept;

// The newest one with a package, pre-releases too, from what GitHub answers.
// known: whether the answer was a list of releases at all.
[[nodiscard]] std::optional<Release> newest(std::string_view json, bool& known);

// A line of the notes with no Markdown.
struct Note {
    enum class Kind : std::uint8_t { text, heading, point };
    Kind kind{};
    std::string text;
};
// What is new, when the notes have a part for it; all of them otherwise.
[[nodiscard]] std::vector<Note> read_notes(std::string_view notes);

// What an update does with a file of the package.
enum class Place : std::uint8_t {
    skip,        // a folder, the documents, what this app does not know
    replace,     // leaven_nx's own
    if_missing,  // the player's once it is there: profiles, exceptions.txt
    saltynx,     // SaltyNX's: only with the player's word when it is another
    first_time,  // only with a SaltyNX that was not there: its flags
    refuse,      // a path that leaves the card's folders: a broken package
};
[[nodiscard]] Place place_of(std::string_view path) noexcept;

} // namespace leaven::app
