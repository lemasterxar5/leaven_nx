// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "profiles.hpp"

#include "../app/install.hpp"

#include <lsfg/common/profile.hpp>

#include <array>
#include <cinttypes>
#include <cstdio>
#include <string_view>
#include <vector>

namespace leaven::console::profiles {
namespace {

using Text = std::array<char, lsfg::profile::max_text_size>;

[[nodiscard]] std::string path_of(const std::uint64_t id) {
    std::array<char, 96> path{};
    std::snprintf(path.data(), path.size(), "SaltySD/plugins/leaven_nx/profiles/%016" PRIX64 "/profile.ini", id);
    return path.data();
}

[[nodiscard]] std::string_view view(const std::vector<std::uint8_t>& bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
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
    app::make_folders(root, path);
    const std::string fresh = root + path + ".new";
    if (!app::write_file(fresh, bytes)) {
        static_cast<void>(std::remove(fresh.c_str()));
        return false;
    }
    static_cast<void>(std::remove((root + path).c_str()));
    return std::rename(fresh.c_str(), (root + path).c_str()) == 0;
}

bool forget(const std::string& root, const std::uint64_t id) {
    const std::string path = root + path_of(id);
    return !app::file_exists(path) || std::remove(path.c_str()) == 0;
}

} // namespace leaven::console::profiles
