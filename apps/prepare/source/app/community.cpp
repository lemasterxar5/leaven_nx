// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "community.hpp"

#include "json.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/profile.hpp>

#include <qrcodegen.hpp>

#include <algorithm>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <exception>
#include <memory>

namespace leaven::app {
namespace {

namespace profile = lsfg::profile;

constexpr std::size_t most_packed = 1500;
constexpr std::size_t most_shared = 4000;

struct Line {
    std::string_view key;
    std::string_view value;
};

[[nodiscard]] std::string_view trim(std::string_view text) noexcept {
    constexpr std::string_view spaces = " \t\r";
    const std::size_t first = text.find_first_not_of(spaces);
    if (first == std::string_view::npos) {
        return {};
    }
    text.remove_prefix(first);
    return text.substr(0, text.find_last_not_of(spaces) + 1U);
}

// The "key = value" lines of a profile's text, or of one of its sections.
[[nodiscard]] std::vector<Line> lines_of(const std::string_view text, const std::string_view only = {}) {
    std::vector<Line> out;
    std::string_view section;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view line = trim(text.substr(at, end - at));
        at = end + 1U;
        if (!line.empty() && line.front() == '[') {
            section = line;
            continue;
        }
        const std::size_t equal = line.find('=');
        if (line.empty() || line.front() == ';' || line.front() == '#' || equal == std::string_view::npos
            || (!only.empty() && section != only)) {
            continue;
        }
        out.push_back({trim(line.substr(0, equal)), trim(line.substr(equal + 1U))});
    }
    return out;
}

[[nodiscard]] std::string settings_text(const protocol::ControlBlock& settings) {
    std::string out(profile::max_text_size, '\0');
    out.resize(std::min(profile::write_settings(settings, out.data(), out.size()), out.size() - 1U));
    return out;
}

[[nodiscard]] bool plain(const std::string_view text, const bool value) noexcept {
    return !text.empty() && text.size() <= 32U && std::all_of(text.begin(), text.end(), [value](const char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || (value && (c == '.' || c == '-'));
    });
}

// How the game's memory is asked for: as important to it as the rest.
constexpr std::array<std::string_view, 4> memory_keys{"reserve_mb", "reserve_when", "ask_game", "window_textures"};

[[nodiscard]] bool of_memory(const std::string_view key) noexcept {
    return std::find(memory_keys.begin(), memory_keys.end(), key) != memory_keys.end();
}
[[nodiscard]] bool of_upscale(const std::string_view key) noexcept {
    return key == "docked" || key == "handheld" || key.starts_with("filter_") || key.starts_with("sharpness_")
        || key.starts_with("flat_") || key.starts_with("fp16_") || key.starts_with("edges_");
}

[[nodiscard]] std::unique_ptr<profile::Profile> parsed(const std::string_view text) {
    auto out = std::make_unique<profile::Profile>();
    if (!lsfg::succeeded(profile::parse(text, *out))) {
        out.reset();
    }
    return out;
}

// Cut at a whole letter, with no control characters in it.
[[nodiscard]] std::string shown(const std::string& text, const std::size_t most) {
    std::string out;
    for (const char letter : text) {
        out += static_cast<unsigned char>(letter) < 0x20U || letter == 0x7F ? ' ' : letter;
    }
    if (out.size() > most) {
        std::size_t end = most;
        while (end != 0 && (static_cast<unsigned char>(out[end]) & 0xC0U) == 0x80U) {
            --end;
        }
        out.resize(end);
    }
    return std::string(trim(out));
}

void add_escaped(std::string& out, const std::string_view text) {
    static constexpr std::string_view digits = "0123456789ABCDEF";
    for (const char letter : text) {
        const auto byte = static_cast<unsigned char>(letter);
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') || byte == '-'
            || byte == '_' || byte == '.') {
            out += letter;
        } else if (byte == ' ') {
            out += '+';
        } else {
            out += '%';
            out += digits[byte >> 4U];
            out += digits[byte & 15U];
        }
    }
}

} // namespace

std::string pack_profile(const std::string_view text) {
    const std::unique_ptr<profile::Profile> from = parsed(text);
    if (from == nullptr) {
        return {};
    }
    std::string out;
    const auto add = [&out](const Line& line) {
        if (!out.empty()) {
            out += ' ';
        }
        out.append(line.key).append("=").append(line.value);
    };
    const std::string now = settings_text(from->has_settings ? from->settings : protocol::ControlBlock{});
    const std::string usual = settings_text(protocol::ControlBlock{});
    const std::vector<Line> theirs = lines_of(now);
    const std::vector<Line> before = lines_of(usual);
    for (std::size_t index = 0; index < std::min(theirs.size(), before.size()); ++index) {
        const Line& line = theirs[index];
        // The mode is the same in all, and the refresh the player's screen's.
        // Nor what only measures.
        if (line.value != before[index].value && line.key != "mode" && line.key != "docked_refresh"
            && line.key != "opt_profile_passes") {
            add(line);
        }
    }
    for (const Line& line : lines_of(text, "[presentation]")) {
        if (of_memory(line.key) && plain(line.key, false) && plain(line.value, true)) {
            add(line);
        }
    }
    return out;
}

std::string unpack_profile(const std::string_view packed, const std::uint64_t id, const std::string_view name, const std::uint8_t refresh_hz) {
    if (packed.size() > most_packed) {
        return {};
    }
    std::string memory;
    std::string settings;
    std::string upscale;
    for (std::size_t at = 0; at < packed.size();) {
        const std::size_t end = std::min(packed.find(' ', at), packed.size());
        const std::string_view word = packed.substr(at, end - at);
        at = end + 1U;
        if (word.empty()) {
            continue;
        }
        const std::size_t equal = word.find('=');
        if (equal == std::string_view::npos || !plain(word.substr(0, equal), false) || !plain(word.substr(equal + 1U), true)) {
            return {};
        }
        const std::string_view key = word.substr(0, equal);
        if (key == "mode" || key == "docked_refresh") {
            continue;
        }
        std::string& section = of_memory(key) ? memory : of_upscale(key) ? upscale : settings;
        section.append(key).append(" = ").append(word.substr(equal + 1U)).append("\n");
    }
    std::array<char, 40> title{};
    std::snprintf(title.data(), title.size(), "title_id = %016" PRIX64 "\n", id);
    std::string head = std::string("[title]\n") + title.data();
    // The name as a profile keeps it: one line, and no longer than it reads.
    const std::string called = shown(std::string(name), profile::name_capacity - 1U);
    if (!called.empty()) {
        head += "name = " + called + "\n";
    }
    if (!memory.empty()) {
        head += "\n[presentation]\n" + memory;
    }
    const std::unique_ptr<profile::Profile> made = parsed(head + "\n[lsfg]\n" + settings + "\n[upscale]\n" + upscale);
    if (made == nullptr) {
        return {};
    }
    protocol::ControlBlock control = made->settings;
    control.mode = protocol::GenerationMode::x2_base60;
    control.docked_refresh_hz = refresh_hz;
    const std::string out = head + "\n" + settings_text(control);
    return parsed(out) != nullptr ? out : std::string{};
}

std::optional<Values> read_values(const std::string_view text) {
    const std::unique_ptr<profile::Profile> from = parsed(text);
    if (from == nullptr) {
        return std::nullopt;
    }
    Values out;
    if (from->has_settings) {
        out.control = from->settings;
    }
    out.reserve_mb = from->presentation.reserve_mb;
    out.reserve_running = from->presentation.reserve_mb != 0 && from->presentation.reserve_running;
    return out;
}

std::vector<SharedProfile> read_shared(const std::string_view text, bool& known) {
    std::vector<SharedProfile> out;
    const std::optional<json::Value> root = json::parse(text);
    known = root && root->kind == json::Value::Kind::object && (*root)["format"].number == 1.0
        && (*root)["profiles"].kind == json::Value::Kind::list;
    if (!known) {
        return out;
    }
    for (const json::Value& entry : (*root)["profiles"].items) {
        if (out.size() == most_shared) {
            break;
        }
        SharedProfile one;
        const std::string& id = entry["game"].text;
        const std::from_chars_result read = std::from_chars(id.data(), id.data() + id.size(), one.game, 16);
        one.settings = entry["settings"].text;
        const double number = entry["number"].number;
        if (read.ec != std::errc{} || read.ptr != id.data() + id.size() || id.size() != 16U || number < 0.0 || number > 1e9
            || one.settings.empty() || unpack_profile(one.settings, one.game, {}, 60).empty()) {
            continue;
        }
        one.number = static_cast<std::uint32_t>(number);
        one.game_name = shown(entry["name"].text, 80);
        one.title = shown(entry["title"].text, 80);
        one.by = shown(entry["by"].text, 40);
        one.date = shown(entry["date"].text, 10);
        one.version = shown(entry["version"].text, 12);
        one.notes = shown(entry["notes"].text, 600);
        one.docked = entry["docked"].boolean;
        one.handheld = entry["handheld"].boolean;
        if (one.game_name.empty()) {
            one.game_name = id;
        }
        if (one.title.empty()) {
            one.title = one.game_name;
        }
        out.push_back(std::move(one));
    }
    std::stable_sort(out.begin(), out.end(), [](const SharedProfile& a, const SharedProfile& b) {
        return a.date != b.date ? a.date > b.date : a.number > b.number;
    });
    return out;
}

std::string share_address(const std::string_view packed, const std::uint64_t id, const std::string_view name, const std::string_view version) {
    std::string out = "https://github.com/lemasterxar5/leaven_nx/issues/new?template=profile.yml&game=";
    add_escaped(out, shown(std::string(name), 48));
    std::array<char, 24> title{};
    std::snprintf(title.data(), title.size(), "%016" PRIX64, id);
    out.append("&title_id=").append(title.data()).append("&version=");
    add_escaped(out, version);
    out += "&settings=";
    add_escaped(out, packed);
    return out;
}

Code make_code(const std::string& text) {
    Code out;
    try {
        const qrcodegen::QrCode made = qrcodegen::QrCode::encodeBinary({text.begin(), text.end()}, qrcodegen::QrCode::Ecc::LOW);
        out.side = made.getSize();
        out.dark.reserve(static_cast<std::size_t>(out.side * out.side));
        for (int y = 0; y < out.side; ++y) {
            for (int x = 0; x < out.side; ++x) {
                out.dark.push_back(made.getModule(x, y));
            }
        }
    } catch (const std::exception&) {
        return {};
    }
    return out;
}

} // namespace leaven::app
