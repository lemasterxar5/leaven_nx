// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/community.hpp>

#include <lsfg/common/json.hpp>
#include <lsfg/common/language.hpp>
#include <lsfg/common/profile.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <memory>
#include <optional>
#include <tuple>

namespace lsfg::community {
namespace {

using language::english;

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

[[nodiscard]] std::array<unsigned, 3> numbers_of(std::string_view version) noexcept {
    std::array<unsigned, 3> out{};
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) {
        version.remove_prefix(1);
    }
    const char* at = version.data();
    const char* const end = at + version.size();
    for (unsigned& number : out) {
        const auto read = std::from_chars(at, end, number);
        if (read.ec != std::errc{}) {
            break;
        }
        at = read.ptr;
        if (at == end || *at != '.') {
            break;
        }
        ++at;
    }
    return out;
}

void add_text(std::string& out, const char* const name, const std::string_view value) {
    out.append("\"").append(name).append("\":\"");
    for (const char letter : value) {
        // A name or settings have none of these; if one has, it is left out.
        if (letter != '"' && letter != '\\' && static_cast<unsigned char>(letter) >= 0x20U) {
            out += letter;
        }
    }
    out += "\",";
}

void add_number(std::string& out, const char* const name, const std::uint32_t value) {
    out.append("\"").append(name).append("\":").append(std::to_string(value)).append(",");
}

[[nodiscard]] std::uint32_t number_of(const json::Value& value, const double most) noexcept {
    return value.kind == json::Value::Kind::number && value.number >= 0.0 && value.number <= most
        ? static_cast<std::uint32_t>(value.number)
        : 0U;
}

// The files of a game's folder.
constexpr const char* profile_file = "/profile.ini";
constexpr const char* aside_file = "/profile.before.ini";

[[nodiscard]] std::optional<std::string> read_file(const std::string& path) {
    FILE* const file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return std::nullopt;
    }
    std::string out(profile::max_text_size + 1U, '\0');
    out.resize(std::fread(out.data(), 1, out.size(), file));
    std::fclose(file);
    return out;
}

// Whole or not at all: written next to it, and then in its place.
[[nodiscard]] bool write_file(const std::string& path, const std::string_view text) {
    const std::string fresh = path + ".new";
    FILE* const file = std::fopen(fresh.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (std::fclose(file) != 0 || !written) {
        static_cast<void>(std::remove(fresh.c_str()));
        return false;
    }
    static_cast<void>(std::remove(path.c_str()));
    return std::rename(fresh.c_str(), path.c_str()) == 0;
}

[[nodiscard]] constexpr const char* root_of(const Source source) noexcept {
    return source == Source::service ? "https://leaven-nx-share.lemasterxar5.workers.dev/"
                                     : "https://raw.githubusercontent.com/lemasterxar5/leaven_nx/community/";
}

void sort(List& list) {
    std::stable_sort(list.profiles.begin(), list.profiles.end(), [&list](const Shared& a, const Shared& b) {
        const Trust left = trust_of(a, list.old_before);
        const Trust right = trust_of(b, list.old_before);
        return left != right ? left < right : std::tie(b.date, b.number) < std::tie(a.date, a.number);
    });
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

std::string list_address(const Source source) {
    return std::string(root_of(source)) + "index.json";
}

std::string game_address(const Source source, const std::uint64_t id) {
    std::array<char, 32> name{};
    std::snprintf(name.data(), name.size(), "games/%016" PRIX64 ".json", id);
    return std::string(root_of(source)) + name.data();
}

int compare_versions(const std::string_view a, const std::string_view b) noexcept {
    const auto left = numbers_of(a);
    const auto right = numbers_of(b);
    return left < right ? -1 : left > right ? 1 : 0;
}

Trust trust_of(const Shared& shared, const std::string_view old_before) noexcept {
    // Verified later with a newer version, it is as old as that.
    const std::string_view with = compare_versions(shared.verified, shared.version) > 0 ? shared.verified : shared.version;
    if (!old_before.empty() && compare_versions(with, old_before) < 0) {
        return Trust::very_old;
    }
    return shared.verified.empty() ? Trust::unverified : Trust::verified;
}

const char* trust_name(const Trust trust) noexcept {
    return trust == Trust::verified ? english("Verified") : trust == Trust::very_old ? english("Very old") : english("Unverified");
}

const char* trust_text(const Trust trust) noexcept {
    return trust == Trust::verified ? english("leaven_nx's authors have checked it.")
        : trust == Trust::very_old  ? english("Made with a very old version: it may not go well with yours.")
                                    : english("It works for who shared it. Nobody else has checked it yet.");
}

std::string rate_text(const Shared& shared) {
    const auto whole = [](const std::uint32_t tenths) { return std::to_string((tenths + 5U) / 10U); };
    if (shared.real == 0) {
        return {};
    }
    return (shared.made != 0 ? whole(shared.real) + " + " + whole(shared.made) : whole(shared.real)) + " fps";
}

List read_list(const std::string_view text) {
    List out;
    const std::optional<json::Value> root = json::parse(text);
    out.known = root && root->kind == json::Value::Kind::object && (*root)["format"].number == 1.0
        && (*root)["profiles"].kind == json::Value::Kind::list;
    if (!out.known) {
        return out;
    }
    out.old_before = shown((*root)["old_before"].text, 12);
    for (const json::Value& entry : (*root)["profiles"].items) {
        if (out.profiles.size() == most_shared) {
            break;
        }
        Shared one;
        const std::string& id = entry["game"].text;
        const std::from_chars_result read = std::from_chars(id.data(), id.data() + id.size(), one.game, 16);
        one.settings = entry["settings"].text;
        if (read.ec != std::errc{} || read.ptr != id.data() + id.size() || id.size() != 16U || one.settings.empty()
            || unpack_profile(one.settings, one.game, {}, 60).empty()) {
            continue;
        }
        one.number = number_of(entry["number"], 1e9);
        one.game_name = shown(entry["name"].text, 80);
        one.date = shown(entry["date"].text, 10);
        one.version = shown(entry["version"].text, 12);
        one.verified = shown(entry["verified"].text, 12);
        one.docked = entry["docked"].boolean;
        one.real = number_of(entry["real"], 2400);
        one.made = number_of(entry["made"], 2400);
        one.cost_us = number_of(entry["cost_us"], 1e6);
        one.gpu_mhz = number_of(entry["gpu_mhz"], 5000);
        if (one.game_name.empty()) {
            one.game_name = id;
        }
        out.profiles.push_back(std::move(one));
    }
    sort(out);
    return out;
}

List read_answer(const Source source, const long status, const std::string_view text) {
    if (status == 404 && source == Source::branch) {
        List none;
        none.known = true;
        return none;
    }
    return status == 200 ? read_list(text) : List{};
}

bool same_list(const List& a, const List& b) noexcept {
    return a.known == b.known && a.old_before == b.old_before
        && std::equal(a.profiles.begin(), a.profiles.end(), b.profiles.begin(), b.profiles.end(), [](const Shared& left, const Shared& right) {
               return left.number == right.number && left.verified == right.verified && left.docked == right.docked
                   && left.settings == right.settings;
           });
}

std::string share_text(const Shared& shared) {
    std::string out = "{\"format\":1,";
    std::array<char, 24> id{};
    std::snprintf(id.data(), id.size(), "%016" PRIX64, shared.game);
    add_text(out, "game", id.data());
    add_text(out, "name", shown(shared.game_name, 60));
    add_text(out, "version", shared.version);
    add_text(out, "settings", shared.settings);
    add_number(out, "real", shared.real);
    add_number(out, "made", shared.made);
    add_number(out, "cost_us", shared.cost_us);
    add_number(out, "gpu_mhz", shared.gpu_mhz);
    return out + "\"docked\":" + (shared.docked ? "true}" : "false}");
}

std::string read_service(const std::string_view text) {
    const std::optional<json::Value> root = json::parse(text);
    std::string out = root ? (*root)["share"].text : std::string{};
    return out.starts_with("https://") && out.size() < 200U ? out : std::string{};
}

Sent read_sent(const long status) noexcept {
    return status >= 200 && status < 300 ? Sent::done : status >= 400 && status < 500 && status != 429 ? Sent::refused : Sent::again_later;
}

void add_sent(List& list, Shared shared, const std::string_view text) {
    const bool there = std::any_of(list.profiles.begin(), list.profiles.end(), [&shared](const Shared& one) {
        return one.game == shared.game && one.docked == shared.docked && one.settings == shared.settings;
    });
    if (there) {
        return;
    }
    const std::optional<json::Value> root = json::parse(text);
    shared.number = root ? number_of((*root)["number"], 1e9) : 0;
    shared.verified.clear();
    list.known = true;
    list.profiles.push_back(std::move(shared));
    sort(list);
}

std::optional<std::uint32_t> in_use(const std::string_view text) noexcept {
    constexpr std::string_view before = ": number ";
    std::uint32_t number = 0;
    if (!text.starts_with(mark) || !text.substr(mark.size()).starts_with(before)) {
        return std::nullopt;
    }
    const char* const first = text.data() + mark.size() + before.size();
    return std::from_chars(first, text.data() + text.size(), number).ec == std::errc{} ? std::optional{number} : std::nullopt;
}

bool use(const std::string& folder, const Shared& shared) {
    const std::string before = read_file(folder + profile_file).value_or(std::string{});
    // With the game's name as the player has it, and their screen's refresh.
    const std::unique_ptr<profile::Profile> own = parsed(before);
    const std::string made = unpack_profile(shared.settings, shared.game,
        own == nullptr || own->name_view().empty() ? std::string_view{shared.game_name} : own->name_view(),
        own == nullptr || !own->has_settings ? protocol::ControlBlock{}.docked_refresh_hz : own->settings.docked_refresh_hz);
    // None there was is an empty file: bringing it back leaves the game with none.
    return !made.empty() && (before.starts_with(mark) || write_file(folder + aside_file, before))
        && write_file(folder + profile_file, std::string(mark) + ": number " + std::to_string(shared.number) + "\n\n" + made);
}

bool kept_aside(const std::string& folder) {
    return read_file(folder + aside_file).has_value();
}

bool bring_back(const std::string& folder) {
    const std::optional<std::string> own = read_file(folder + aside_file);
    if (!own) {
        return false;
    }
    const std::string place = folder + profile_file;
    if (own->empty() ? read_file(place).has_value() && std::remove(place.c_str()) != 0 : !write_file(place, *own)) {
        return false;
    }
    return std::remove((folder + aside_file).c_str()) == 0;
}

} // namespace lsfg::community
