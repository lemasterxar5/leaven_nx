// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "release.hpp"

#include "json.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace leaven::app {
namespace {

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

[[nodiscard]] bool has_number(const std::string_view version) noexcept {
    return numbers_of(version) != std::array<unsigned, 3>{};
}

// "**bold**", "`code`" and "[words](address)" as plain words.
[[nodiscard]] std::string plain(const std::string_view line) {
    std::string out;
    for (std::size_t at = 0; at < line.size(); ++at) {
        const char next = line[at];
        if (next == '`' || (next == '*' && at + 1U < line.size() && line[at + 1U] == '*')) {
            at += next == '*' ? 1U : 0U;
            continue;
        }
        if (next == '[') {
            const std::size_t close = line.find("](", at);
            const std::size_t end = close == std::string_view::npos ? close : line.find(')', close);
            if (end != std::string_view::npos) {
                out += line.substr(at + 1U, close - at - 1U);
                at = end;
                continue;
            }
        }
        out += next;
    }
    return out;
}

} // namespace

int compare_versions(const std::string_view a, const std::string_view b) noexcept {
    const auto left = numbers_of(a);
    const auto right = numbers_of(b);
    return left < right ? -1 : left > right ? 1 : 0;
}

std::optional<Release> newest(const std::string_view text, bool& known) {
    const std::optional<json::Value> answer = json::parse(text);
    known = answer && answer->kind == json::Value::Kind::list;
    std::optional<Release> best;
    if (!known) {
        return best;
    }
    for (const json::Value& entry : answer->items) {
        const std::string& tag = entry["tag_name"].text;
        if (entry["draft"].boolean || !has_number(tag) || (best && compare_versions(tag, best->version) <= 0)) {
            continue;
        }
        for (const json::Value& asset : entry["assets"].items) {
            const std::string& name = asset["name"].text;
            const std::string& url = asset["browser_download_url"].text;
            if (!name.starts_with("leaven_nx-") || !name.ends_with(".zip") || !url.starts_with("https://")) {
                continue;
            }
            Release found;
            found.version = tag.front() == 'v' ? tag.substr(1) : tag;
            found.notes = entry["body"].text;
            found.url = url;
            found.size = static_cast<std::uint64_t>(asset["size"].number);
            constexpr std::string_view kind = "sha256:";
            if (const std::string& digest = asset["digest"].text; digest.starts_with(kind)) {
                found.sha256 = digest.substr(kind.size());
            }
            best = std::move(found);
            break;
        }
    }
    return best;
}

std::vector<Note> read_notes(std::string_view notes) {
    // "## New in 0.2.0" up to the next heading of its level.
    if (const std::size_t start = notes.find("## New"); start != std::string_view::npos) {
        const std::size_t end = notes.find("\n## ", start);
        notes = notes.substr(start, end == std::string_view::npos ? end : end - start);
    }
    std::vector<Note> out;
    while (!notes.empty()) {
        const std::size_t end = notes.find('\n');
        std::string_view line = notes.substr(0, end);
        notes.remove_prefix(end == std::string_view::npos ? notes.size() : end + 1U);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        // Tables and rules have no place in a column of text.
        if (line.empty() || line.front() == '|' || line.starts_with("---")) {
            continue;
        }
        Note note;
        if (line.front() == '#') {
            note.kind = Note::Kind::heading;
            line.remove_prefix(std::min(line.find_first_not_of("# "), line.size()));
        } else if (line.starts_with("- ") || line.starts_with("* ")) {
            note.kind = Note::Kind::point;
            line.remove_prefix(2);
        }
        note.text = plain(line);
        if (!note.text.empty()) {
            out.push_back(std::move(note));
        }
    }
    return out;
}

Place place_of(const std::string_view path) noexcept {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos
        || path.find(':') != std::string_view::npos || path.find("//") != std::string_view::npos) {
        return Place::refuse;
    }
    for (std::size_t at = 0; at <= path.size();) {
        const std::size_t end = std::min(path.find('/', at), path.size());
        const std::string_view part = path.substr(at, end - at);
        if (part == ".." || part == ".") {
            return Place::refuse;
        }
        at = end + 1U;
    }
    if (path.back() == '/') {
        return Place::skip;
    }
    // Never the player's own copy of the DLL, nor what was made from it.
    if (path.ends_with("Lossless.dll") || path.starts_with("switch/leaven_nx/cache/")) {
        return Place::skip;
    }
    if (path.starts_with("SaltySD/plugins/leaven_nx/profiles/") || path == "SaltySD/exceptions.txt") {
        return Place::if_missing;
    }
    if (path.starts_with("SaltySD/flags/")) {
        return Place::first_time;
    }
    if (path == "SaltySD/plugins/leaven_nx.elf" || path.starts_with("SaltySD/plugins/leaven_nx/")
        || path == "switch/.overlays/leaven_nx.ovl" || path.starts_with("switch/leaven_nx/")) {
        return Place::replace;
    }
    if (path.starts_with("atmosphere/contents/0000000000534C56/") || path.starts_with("atmosphere/exefs_patches/SaltyNX_Fixes/")
        || path.starts_with("SaltySD/saltynx_")) {
        return Place::saltynx;
    }
    // Whatever else a later version brings goes where it says, or this app
    // could not install it whole. Settings are the player's once they are
    // there.
    for (const std::string_view tree : {"SaltySD/", "switch/", "atmosphere/", "config/"}) {
        if (path.starts_with(tree)) {
            return path.ends_with(".ini") ? Place::if_missing : Place::replace;
        }
    }
    return Place::skip;
}

} // namespace leaven::app
