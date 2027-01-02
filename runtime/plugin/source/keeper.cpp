// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keeper.hpp"

#include "link.hpp"
#include "sd_card.hpp"
#include "start_log.hpp"

#include <lsfg/common/protocol.hpp>
#include <lsfg/common/start_guard.hpp>

#include <switch.h>

#include <saltysd_core.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <sys/reent.h>

namespace lsfg::plugin::keeper {
namespace {

namespace guard = lsfg::start_guard;

constexpr const char* reports = "sdmc:/atmosphere/crash_reports";
// Made by the app's Help page: games are never kept out.
constexpr const char* off_flag = "sdmc:/SaltySD/plugins/leaven_nx/no_safe_start.flag";
constexpr std::size_t stack_size = 0x2000;
constexpr std::size_t newlib_reent_tls_offset = 0x1f0;
constexpr std::int64_t second = 1'000'000'000;
constexpr unsigned write_every = 120;  // seconds between two lines of grown.txt

using Path = std::array<char, 96>;
Path g_start{};
Path g_grown{};
bool g_watching{};  // start.txt was written, and waits for its words

alignas(0x1000) std::array<std::byte, stack_size> g_stack{};
Thread g_thread{};

void path_of(Path& out, const std::uint64_t title_id, const char* const file) noexcept {
    std::snprintf(out.data(), out.size(), "sdmc:/SaltySD/plugins/leaven_nx/profiles/%016llX/%s",
        static_cast<unsigned long long>(title_id), file);
}

[[nodiscard]] std::uint64_t newest_report(const std::uint64_t title_id) noexcept {
    std::uint64_t newest = 0;
    DIR* const folder = SaltySDCore_opendir(reports);
    if (folder == nullptr) {
        return 0;
    }
    while (const dirent* const entry = SaltySDCore_readdir(folder)) {
        newest = std::max(newest, guard::report_of(entry->d_name, title_id));
    }
    SaltySDCore_closedir(folder);
    return newest;
}

// The frames generated in the seconds written since the last look, from the
// overlay's history of the last minute.
[[nodiscard]] std::uint32_t generated_since(std::uint32_t& seen) noexcept {
    const std::uint32_t seconds = link::get(protocol::diag_history_seconds);
    std::uint32_t at = std::max(seen, seconds > protocol::history_length ? seconds - protocol::history_length : 0U);
    std::uint32_t frames = 0;
    for (; at < seconds; ++at) {
        const auto word = static_cast<protocol::DiagCounter>(protocol::diag_history + at % protocol::history_length);
        frames += protocol::unpack_second(link::get(word)).generated;
    }
    seen = seconds;
    return frames;
}

void add(const Path& path, const std::string_view text, bool& waiting) noexcept {
    waiting = !sd_card::append(path.data(), text.data(), text.size());
}

void keep(void*) {
    unsigned shown = 0;  // seconds in which the game put something on the screen
    std::uint32_t presents = 0;
    bool picture = g_watching;
    bool lived = g_watching;
    std::uint32_t seen = 0;
    std::uint32_t frames = 0;
    for (unsigned passed = 1;; ++passed) {
        svcSleepThread(second);
        const std::uint32_t now = link::get(protocol::diag_present_calls);
        shown += now != presents ? 1U : 0U;
        presents = now;
        // One that the card had no time for is tried again each second.
        if (picture && shown >= guard::picture_seconds) {
            add(g_start, guard::picture_word, picture);
        }
        if (lived && !picture && shown >= guard::picture_seconds + guard::lived_seconds) {
            add(g_start, guard::lived_word, lived);
        }
        if (passed % 30U == 0) {
            frames += generated_since(seen);
        }
        if (passed % write_every == 0 && frames != 0) {
            std::array<char, 16> line{'+'};
            const std::to_chars_result end = std::to_chars(line.data() + 1, line.data() + line.size() - 1, frames);
            *end.ptr = '\n';
            bool waiting = false;
            add(g_grown, {line.data(), static_cast<std::size_t>(end.ptr + 1 - line.data())}, waiting);
            frames = waiting ? frames : 0U;
        }
    }
}

} // namespace

bool keep_out(const std::uint64_t title_id, const std::string_view profile) noexcept {
    path_of(g_start, title_id, guard::file_name.data());
    path_of(g_grown, title_id, "grown.txt");

    std::array<char, 256> text{};
    std::size_t size = 0;
    if (FILE* const file = SaltySDCore_fopen(g_start.data(), "rb"); file != nullptr) {
        size = SaltySDCore_fread(text.data(), 1, text.size(), file);
        SaltySDCore_fclose(file);
    }
    const guard::Record before = guard::parse({text.data(), std::min(size, text.size())});
    const std::uint32_t digest = guard::digest(profile);
    const std::optional<std::uint64_t> newest
        = guard::wants_reports(before, digest) ? std::optional{newest_report(title_id)} : std::nullopt;
    guard::Record now = guard::next(before, digest, newest);
    if (now.kept != guard::Kept::no) {
        if (FILE* const file = SaltySDCore_fopen(off_flag, "r"); file != nullptr) {
            SaltySDCore_fclose(file);
            now.kept = guard::Kept::no;
            now.unseen = 0;
        }
    }
    if (now.kept != guard::Kept::no && guard::stays_out(before, digest)) {
        start_log::line("leaven_nx: still kept out of this game until its profile changes\n");
        return true;
    }
    std::array<char, 128> line{};
    const std::size_t length = guard::write(now, line);
    if (FILE* const file = SaltySDCore_fopen(g_start.data(), "wb"); file != nullptr) {
        g_watching = SaltySDCore_fwrite(line.data(), 1, length, file) == length;
        SaltySDCore_fclose(file);
    }
    if (now.kept == guard::Kept::no) {
        return false;
    }
    start_log::line("leaven_nx: kept out of this game: %s\n",
        now.kept == guard::Kept::crashed ? "it crashed in its last start" : "it showed no picture in its last two starts");
    return true;
}

void start() noexcept {
    // The thread inherits newlib's global state, not the hooking thread's.
    auto** const reent_slot
        = reinterpret_cast<_reent**>(static_cast<std::byte*>(armGetTls()) + newlib_reent_tls_offset);
    _reent* const saved = *reent_slot;
    *reent_slot = _impure_ptr != nullptr ? _impure_ptr : &_impure_data;
    const ::Result created = threadCreate(&g_thread, &keep, nullptr, g_stack.data(), g_stack.size(), 0x3b, -2);
    *reent_slot = saved;
    if (R_SUCCEEDED(created)) {
        static_cast<void>(threadStart(&g_thread));
    }
}

} // namespace lsfg::plugin::keeper
