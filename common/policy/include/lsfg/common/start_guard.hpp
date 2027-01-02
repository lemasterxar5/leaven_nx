// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A game that closes as it opens with the plugin opens without it the next
// time, and says so. What is known of its last start is in start.txt, next to
// its profile: the plugin writes it anew before it touches anything of the
// game's, and adds a word once the game shows a picture and another once it
// has run for a while. The overlay and the app read it. It is tried again as
// soon as the profile changes, or the player asks for it (the file is
// deleted).

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <system_error>

namespace lsfg::start_guard {

enum class Kept : std::uint8_t {
    no,
    crashed,       // the console wrote a crash report for it, and it had not run a minute
    never_showed,  // twice in a row it was closed without having shown a picture
};

struct Record {
    bool there{};
    std::uint32_t profile{};  // digest() of the profile it started with
    std::uint64_t report{};   // the newest crash report of the game, as known then
    bool sure{};              // it was looked for at that start, not remembered
    std::uint8_t unseen{};    // starts in a row with no picture, before that one
    Kept kept{Kept::no};
    bool picture{};           // it showed one for picture_seconds
    bool lived{};             // and ran for lived_seconds after
};

inline constexpr unsigned picture_seconds = 10;
inline constexpr unsigned lived_seconds = 50;
inline constexpr std::uint8_t most_unseen = 2;

inline constexpr std::string_view file_name = "start.txt";
inline constexpr std::string_view picture_word = "picture\n";
inline constexpr std::string_view lived_word = "lived\n";

// FNV-1a.
[[nodiscard]] constexpr std::uint32_t digest(const std::string_view text) noexcept {
    std::uint32_t out = 2166136261U;
    for (const char letter : text) {
        out = (out ^ static_cast<std::uint8_t>(letter)) * 16777619U;
    }
    return out;
}

[[nodiscard]] inline Record parse(std::string_view text) noexcept {
    Record out;
    const auto number = [](const std::string_view value, auto& into, const int base) noexcept {
        static_cast<void>(std::from_chars(value.data(), value.data() + value.size(), into, base));
    };
    constexpr std::string_view spaces = " \r\n\t";
    while (true) {
        const std::size_t first = text.find_first_not_of(spaces);
        if (first == std::string_view::npos) {
            return out;
        }
        text.remove_prefix(first);
        const std::string_view word = text.substr(0, text.find_first_of(spaces));
        text.remove_prefix(word.size());
        const std::size_t equal = word.find('=');
        const std::string_view key = word.substr(0, equal);
        const std::string_view value = equal == std::string_view::npos ? std::string_view{} : word.substr(equal + 1U);
        if (key == "profile") {
            out.there = true;
            number(value, out.profile, 16);
        } else if (key == "report") {
            number(value, out.report, 10);
        } else if (key == "sure") {
            out.sure = value == "1";
        } else if (key == "unseen") {
            number(value, out.unseen, 10);
        } else if (key == "kept") {
            out.kept = value == "crashed" ? Kept::crashed : value == "never_showed" ? Kept::never_showed : Kept::no;
        } else if (key == "picture") {
            out.picture = true;
        } else if (key == "lived") {
            out.lived = true;
        }
    }
}

// The first line of the file: the two words are added to it later.
[[nodiscard]] inline std::size_t write(const Record& record, std::array<char, 128>& out) noexcept {
    std::size_t size = 0;
    const auto text = [&](const std::string_view value) noexcept {
        const std::size_t count = std::min(value.size(), out.size() - size);
        std::memcpy(out.data() + size, value.data(), count);
        size += count;
    };
    const auto number = [&](const std::uint64_t value, const int base) noexcept {
        const std::to_chars_result result = std::to_chars(out.data() + size, out.data() + out.size(), value, base);
        size = result.ec == std::errc{} ? static_cast<std::size_t>(result.ptr - out.data()) : out.size();
    };
    text("profile=");
    number(record.profile, 16);
    text(" report=");
    number(record.report, 10);
    text(record.sure ? " sure=1" : " sure=0");
    text(" unseen=");
    number(record.unseen, 10);
    text(record.kept == Kept::crashed ? " kept=crashed" : record.kept == Kept::never_showed ? " kept=never_showed" : " kept=no");
    text("\n");
    return size;
}

// A crash report's moment from its name, "01767300000_0100b9c0148d0000.log",
// 0 when it is another game's or something else.
[[nodiscard]] inline std::uint64_t report_of(const std::string_view name, const std::uint64_t title_id) noexcept {
    std::uint64_t moment = 0;
    std::uint64_t title = 0;
    const char* const end = name.data() + name.size();
    const std::from_chars_result first = std::from_chars(name.data(), end, moment, 10);
    if (first.ec != std::errc{} || first.ptr == end || *first.ptr != '_') {
        return 0;
    }
    const std::from_chars_result second = std::from_chars(first.ptr + 1, end, title, 16);
    return second.ec == std::errc{} && second.ptr - first.ptr == 17 && title == title_id ? moment : 0;
}

// Still out since an earlier start, and nothing changed.
[[nodiscard]] constexpr bool stays_out(const Record& before, const std::uint32_t profile) noexcept {
    return before.there && before.profile == profile && before.kept != Kept::no;
}

// Whether the crash reports have to be looked at, a slow thing on a card with
// many: not in the start of a game whose last one went well.
[[nodiscard]] constexpr bool wants_reports(const Record& before, const std::uint32_t profile) noexcept {
    return !before.there || before.profile != profile || (!before.lived && before.kept == Kept::no);
}

// What to write for this start. newest: the game's newest crash report, 0
// with none, when it was looked for.
[[nodiscard]] constexpr Record next(
    const Record& before, const std::uint32_t profile, const std::optional<std::uint64_t> newest) noexcept {
    if (stays_out(before, profile)) {
        return before;
    }
    Record now;
    now.there = true;
    now.profile = profile;
    now.report = newest.value_or(before.report);
    now.sure = newest.has_value();
    if (!before.there || before.profile != profile || before.lived) {
        return now;
    }
    // A report not known at its start is of that start, unless it was not
    // looked for then: it may be of an earlier one that had run well.
    if (before.sure && newest.value_or(0) > before.report) {
        now.kept = Kept::crashed;
    } else if (!before.picture) {
        now.unseen = static_cast<std::uint8_t>(std::min<unsigned>(before.unseen + 1U, most_unseen));
        now.kept = now.unseen >= most_unseen ? Kept::never_showed : Kept::no;
    }
    return now;
}

} // namespace lsfg::start_guard
