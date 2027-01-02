// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "profiles.hpp"

#include "../app/culture.hpp"
#include "../app/install.hpp"

#include <lsfg/common/profile.hpp>
#include <lsfg/common/start_guard.hpp>

#include <array>
#include <cinttypes>
#include <cstdio>
#include <span>
#include <string_view>
#include <vector>

namespace leaven::console::profiles {
namespace {

using Text = std::array<char, lsfg::profile::max_text_size>;

[[nodiscard]] std::string path_of(const std::uint64_t id, const char* const file = "profile.ini") {
    std::array<char, 96> path{};
    std::snprintf(path.data(), path.size(), "SaltySD/plugins/leaven_nx/profiles/%016" PRIX64 "/%s", id, file);
    return path.data();
}

constexpr const char* aside = "profile.before.ini";
constexpr std::string_view shared_mark = "; A profile of the community";

[[nodiscard]] std::string_view view(const std::vector<std::uint8_t>& bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::span<const std::uint8_t> bytes_of(const std::string_view text) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Whole or not at all: written next to it, and then in its place.
[[nodiscard]] bool put(const std::string& root, const std::string& path, const std::span<const std::uint8_t> bytes) {
    app::make_folders(root, path);
    const std::string fresh = root + path + ".new";
    if (!app::write_file(fresh, bytes)) {
        static_cast<void>(std::remove(fresh.c_str()));
        return false;
    }
    static_cast<void>(std::remove((root + path).c_str()));
    return std::rename(fresh.c_str(), (root + path).c_str()) == 0;
}

} // namespace

Loaded load(const std::string& root, const std::uint64_t id) {
    Loaded out;
    const std::vector<std::uint8_t> bytes = app::read_file(root + path_of(id), &out.there);
    if (bytes.empty()) {
        return out;
    }
    lsfg::profile::Profile parsed;
    // The overlay and the plugin read no more than this either.
    if (bytes.size() >= 4096U || !lsfg::succeeded(lsfg::profile::parse(view(bytes), parsed))) {
        out.readable = false;
        return out;
    }
    if (parsed.has_settings) {
        out.values.control = parsed.settings;
    }
    out.values.reserve_mb = parsed.presentation.reserve_mb;
    out.values.reserve_running = parsed.presentation.reserve_mb != 0 && parsed.presentation.reserve_running;
    out.name = parsed.name_view();
    return out;
}

bool save(const std::string& root, const std::uint64_t id, const app::Values& values) {
    const std::string path = path_of(id);
    std::vector<std::uint8_t> bytes = app::read_file(root + path);
    lsfg::profile::Profile before;
    // One it cannot read is left as it is, not written over.
    if (bytes.size() >= 4096U || (!bytes.empty() && !lsfg::succeeded(lsfg::profile::parse(view(bytes), before)))) {
        return false;
    }
    app::protocol::ControlBlock settings = values.control;
    settings.mode = app::protocol::GenerationMode::x2_base60;
    static Text text;
    std::size_t size = lsfg::profile::merge_settings(view(bytes), id, settings, text.data(), text.size());
    if (size >= text.size()) {
        return false;
    }
    bytes.assign(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(size));
    if (before.presentation.reserve_mb != values.reserve_mb
        || (values.reserve_mb != 0 && before.presentation.reserve_running != values.reserve_running)) {
        size = lsfg::profile::with_reserve(view(bytes), id, values.reserve_mb, values.reserve_running, text.data(), text.size());
        if (size >= text.size()) {
            return false;
        }
        bytes.assign(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(size));
    }
    // What the game will read has to be readable.
    lsfg::profile::Profile after;
    if (bytes.size() >= 4096U || !lsfg::succeeded(lsfg::profile::parse(view(bytes), after))) {
        return false;
    }
    return put(root, path, bytes);
}

bool forget(const std::string& root, const std::uint64_t id) {
    const std::string path = root + path_of(id);
    return !app::file_exists(path) || std::remove(path.c_str()) == 0;
}

std::string text(const std::string& root, const std::uint64_t id) {
    return std::string(view(app::read_file(root + path_of(id))));
}

bool use(const std::string& root, const std::uint64_t id, const app::SharedProfile& shared) {
    const std::string before = text(root, id);
    const Loaded own = load(root, id);
    const std::string made = app::unpack_profile(shared.settings, id, own.name.empty() ? shared.game_name : own.name,
        own.readable ? own.values.control.docked_refresh_hz : app::protocol::ControlBlock{}.docked_refresh_hz);
    if (made.empty()) {
        return false;
    }
    // None there was is an empty file: bringing it back leaves the game with none.
    if (!before.starts_with(shared_mark) && !put(root, path_of(id, aside), bytes_of(before))) {
        return false;
    }
    const std::string head = std::string(shared_mark) + ": number " + std::to_string(shared.number) + ", by " + shared.by + "\n\n";
    return put(root, path_of(id), bytes_of(head + made));
}

bool kept_aside(const std::string& root, const std::uint64_t id) {
    return app::file_exists(root + path_of(id, aside));
}

bool bring_back(const std::string& root, const std::uint64_t id) {
    const std::string from = root + path_of(id, aside);
    bool found = false;
    const std::vector<std::uint8_t> bytes = app::read_file(from, &found);
    if (!found || !(bytes.empty() ? forget(root, id) : put(root, path_of(id), bytes))) {
        return false;
    }
    return std::remove(from.c_str()) == 0;
}

Kept kept(const std::string& root, const std::uint64_t id) {
    namespace guard = lsfg::start_guard;
    Kept out;
    const std::vector<std::uint8_t> start = app::read_file(root + path_of(id, guard::file_name.data()));
    const guard::Record record = guard::parse(view(start).substr(0, 256));
    // With another profile since, it is tried at the next start.
    if (guard::stays_out(record, guard::digest(text(root, id)))) {
        out.out = record.kept;
    }
    const std::string path = path_of(id, "grown.txt");
    const std::vector<std::uint8_t> grown = app::read_file(root + path);
    out.grown = app::add_grown(view(grown));
    // One line again, when there are many.
    if (grown.size() > 2048U) {
        const std::string sum = "+" + std::to_string(out.grown) + "\n";
        static_cast<void>(put(root, path, bytes_of(sum)));
    }
    return out;
}

bool try_again(const std::string& root, const std::uint64_t id) {
    const std::string path = root + path_of(id, lsfg::start_guard::file_name.data());
    return !app::file_exists(path) || std::remove(path.c_str()) == 0;
}

} // namespace leaven::console::profiles
