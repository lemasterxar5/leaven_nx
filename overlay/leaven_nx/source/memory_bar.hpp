// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The memory bar: how much memory the generator may have, moved while the
// game runs (ControlBlock::memory_mb), and what the plugin made of it, in
// words. No console calls here: leaven_nx_menu.hpp puts it on the page.

#include <lsfg/common/language.hpp>
#include <lsfg/common/protocol.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace leaven_nx::memory_bar {

namespace protocol = lsfg::protocol;
using lsfg::language::format;
using lsfg::language::tr;

// The bar's stops, MB (0: Auto, what the plugin does without the bar): every
// 2 where one more or less changes the lines, wider past that. now: the
// value it has, a stop too when a profile was written with another by hand.
inline std::vector<std::uint16_t> stops(const std::uint16_t now) {
    std::vector<std::uint16_t> out{0};
    for (std::uint32_t mb = protocol::min_memory_mb; mb <= 64U; mb += 2U) {
        out.push_back(static_cast<std::uint16_t>(mb));
    }
    for (std::uint32_t mb = 72; mb <= protocol::max_memory_mb; mb += mb < 96U ? 8U : 16U) {
        out.push_back(static_cast<std::uint16_t>(mb));
    }
    const auto at = std::lower_bound(out.begin(), out.end(), now);
    if (at == out.end() || *at != now) {
        out.insert(at, now);
    }
    return out;
}

inline std::string name(const std::uint16_t mb) {
    return mb == 0 ? std::string(tr("Auto")) : format(tr("%u MB"), static_cast<unsigned>(mb));
}

// KiB as the bar's MB: up, so that a bar put there is enough.
[[nodiscard]] constexpr unsigned megabytes(const std::uint32_t kib) noexcept {
    return (kib + 1023U) >> 10U;
}

using Lines = std::array<char[192], 3>;

// Three lines under the bar.
inline void describe(Lines& out, const protocol::DiagBlock& diag, const std::uint16_t bar_mb, const bool enabled) {
    const auto counter = [&diag](const protocol::DiagCounter index) { return diag.counters[index]; };
    for (auto& line : out) {
        line[0] = '\0';
    }
    const std::uint32_t lines = counter(protocol::diag_memory_lines);
    const unsigned made = lines & 0xFFFFU;
    const unsigned asked = lines >> 16U;
    if (asked == 0) {
        // Not sized yet: generation is off, or was when the game started.
        const std::vector<std::string> lines = lsfg::language::wrap(enabled
                ? tr("Nothing made yet: if it stays so, save this game's profile and restart the game")
                : tr("Generation is off in this game"),
            44.0F, [](const std::string_view letter) { return static_cast<float>(lsfg::language::columns(letter)); });
        for (std::size_t index = 0; index < std::min(out.size(), lines.size()); ++index) {
            std::snprintf(out[index], sizeof(out[index]), "%s", lines[index].c_str());
        }
        return;
    }
    const unsigned least = megabytes(counter(protocol::diag_memory_least_kib));
    const unsigned full = megabytes(counter(protocol::diag_memory_full_kib));
    const unsigned pool = megabytes(counter(protocol::diag_heap_bytes));
    const unsigned restart = megabytes(counter(protocol::diag_memory_restart_kib));
    const std::uint32_t why = counter(protocol::diag_memory_state) & protocol::memory_refusal_mask;
    if (made == 0) {
        std::snprintf(out[0], sizeof(out[0]), tr("Does not fit: %u MB at least, %u for %u lines"), least, full, asked);
    } else {
        std::snprintf(out[0], sizeof(out[0]), tr("%u of %u lines, %u MB taken"), made, asked, pool);
    }
    if (made < asked) {
        if (why == protocol::memory_game_keeps) {
            std::snprintf(out[1], sizeof(out[1]), "%s", tr("The game has no more memory to give"));
        } else if (why == protocol::memory_not_asked) {
            std::snprintf(out[1], sizeof(out[1]), "%s", tr("It gives none while it runs: set it aside"));
        } else if (made != 0 && bar_mb != 0) {
            std::snprintf(out[1], sizeof(out[1]), tr("All %u lines need %u MB"), asked, full);
        }
        if (restart != 0 && (made == 0 || restart < least)) {
            // The least is of the bar's stops, which are even.
            const unsigned enough = (restart + 1U) & ~1U;
            if (bar_mb >= enough) {
                std::snprintf(out[2], sizeof(out[2]), tr("Save the profile and restart: %u MB is enough"), bar_mb);
            } else {
                std::snprintf(out[2], sizeof(out[2]), tr("Bar at %u MB, save the profile and restart"), enough);
            }
        }
    }
}

} // namespace leaven_nx::memory_bar
