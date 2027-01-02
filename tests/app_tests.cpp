// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the app does to the card: which release it takes, what an update
// writes and what it leaves alone, each option through a profile, and the
// community's.

#include "app/culture.hpp"
#include "app/install.hpp"
#include "app/options.hpp"
#include "app/packed.hpp"
#include "app/release.hpp"
#include "console/profiles.hpp"

#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/community.hpp>
#include <lsfg/common/start_guard.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace app = leaven::app;
namespace profiles = leaven::console::profiles;
namespace shared = lsfg::community;
using Bytes = std::vector<std::uint8_t>;

int g_failures = 0;

void require(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

[[nodiscard]] Bytes bytes_of(const std::string_view text) {
    return {text.begin(), text.end()};
}

// A folder that stands for the card, gone at the end.
class Card {
public:
    Card() {
        std::random_device random;
        path_ = std::filesystem::temp_directory_path() / ("leaven_nx-tests-" + std::to_string(random()));
        std::filesystem::create_directories(path_);
    }
    ~Card() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;

    [[nodiscard]] std::string root() const {
        return path_.generic_string() + "/";
    }
    void put(const std::string& path, const std::string_view text) const {
        app::make_folders(root(), path);
        require(app::write_file(root() + path, bytes_of(text)), "the test writes " + path);
    }
    [[nodiscard]] std::string get(const std::string& path) const {
        bool found = false;
        const Bytes bytes = app::read_file(root() + path, &found);
        return found ? std::string(bytes.begin(), bytes.end()) : "(none)";
    }
    // Every file with what it holds.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> all() const {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(path_)) {
            if (entry.is_regular_file()) {
                const std::string name = std::filesystem::relative(entry.path(), path_).generic_string();
                out.emplace_back(name, get(name));
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

private:
    std::filesystem::path path_;
};

struct Entry {
    std::string path;
    Bytes data;
    std::uint32_t method{};
    std::uint32_t size{};
    std::uint32_t crc{};
};

[[nodiscard]] Entry stored(std::string path, const std::string_view text) {
    Entry out;
    out.path = std::move(path);
    out.data = bytes_of(text);
    out.size = static_cast<std::uint32_t>(text.size());
    out.crc = lsfg::cache::crc32(out.data);
    return out;
}

void put(Bytes& out, const std::uint32_t value, const unsigned bytes) {
    for (unsigned index = 0; index < bytes; ++index) {
        out.push_back(static_cast<std::uint8_t>(value >> (index * 8U)));
    }
}

[[nodiscard]] Bytes zip_of(const std::vector<Entry>& entries) {
    Bytes out;
    Bytes directory;
    const auto common = [](Bytes& to, const Entry& entry) {
        put(to, 0, 2);
        put(to, entry.method, 2);
        put(to, 0, 4);
        put(to, entry.crc, 4);
        put(to, static_cast<std::uint32_t>(entry.data.size()), 4);
        put(to, entry.size, 4);
        put(to, static_cast<std::uint32_t>(entry.path.size()), 2);
        put(to, 0, 2);
    };
    for (const Entry& entry : entries) {
        const auto offset = static_cast<std::uint32_t>(out.size());
        put(out, 0x04034B50U, 4);
        put(out, 20, 2);
        common(out, entry);
        out.insert(out.end(), entry.path.begin(), entry.path.end());
        out.insert(out.end(), entry.data.begin(), entry.data.end());
        put(directory, 0x02014B50U, 4);
        put(directory, 20, 2);
        put(directory, 20, 2);
        common(directory, entry);
        put(directory, 0, 2);
        put(directory, 0, 2);
        put(directory, 0, 2);
        put(directory, 0, 4);
        put(directory, offset, 4);
        directory.insert(directory.end(), entry.path.begin(), entry.path.end());
    }
    const auto start = static_cast<std::uint32_t>(out.size());
    out.insert(out.end(), directory.begin(), directory.end());
    put(out, 0x06054B50U, 4);
    put(out, 0, 4);
    put(out, static_cast<std::uint32_t>(entries.size()), 2);
    put(out, static_cast<std::uint32_t>(entries.size()), 2);
    put(out, static_cast<std::uint32_t>(directory.size()), 4);
    put(out, start, 4);
    put(out, 0, 2);
    return out;
}

constexpr const char* game_profile = "SaltySD/plugins/leaven_nx/profiles/0100000000001000/profile.ini";
constexpr const char* saltynx_core = "SaltySD/saltynx_core.elf";

[[nodiscard]] std::vector<Entry> package() {
    return {stored("SaltySD/", ""), stored(app::places::plugin, "plugin 2"), stored(app::places::overlay, "overlay 2"),
        stored(app::places::app, "app 2"), stored(game_profile, "profile 2"), stored("SaltySD/exceptions.txt", "exceptions 2"),
        stored("SaltySD/flags/filelog.flag", ""), stored(app::places::saltynx, "saltynx 2"), stored(saltynx_core, "core 2"),
        stored("README.txt", "read me"), stored("switch/leaven_nx/cache/a/manifest.bin", "never")};
}

void test_versions() {
    require(app::compare_versions("0.1.1", "0.1.1") == 0, "the same version");
    require(app::compare_versions("v0.1.2", "0.1.1") > 0, "a newer one, with its v");
    require(app::compare_versions("0.1.10", "0.1.9") > 0, "numbers, not letters");
    // After 0.1.61 comes 0.1.62 or 0.2.0: 0.1.7 is an older one.
    require(app::compare_versions("v0.1.61", "0.1.6") > 0 && app::compare_versions("0.1.7", "0.1.61") < 0
            && app::compare_versions("0.2.0", "0.1.61") > 0,
        "nor tenths");
    require(app::compare_versions("0.2", "0.1.9") > 0 && app::compare_versions("0.2", "0.2.0") == 0, "missing numbers are zeros");
    require(app::compare_versions("0.1.1", "1.0.0") < 0, "an older one");
}

void test_newest() {
    bool known = false;
    constexpr std::string_view answer = R"([
      {"tag_name":"v0.1.0","draft":false,"prerelease":true,"body":"old","assets":[
        {"name":"leaven_nx-0.1.0.zip","size":10,"digest":null,"browser_download_url":"https://example.com/0.1.0.zip"}]},
      {"tag_name":"v0.3.0","draft":true,"body":"","assets":[
        {"name":"leaven_nx-0.3.0.zip","size":30,"browser_download_url":"https://example.com/0.3.0.zip"}]},
      {"tag_name":"v0.2.0","draft":false,"prerelease":true,"body":"## New in 0.2.0\r\n- **One** \u00f1\r\n\r\n## Use\r\n- no","assets":[
        {"name":"symbols.zip","size":5,"browser_download_url":"https://example.com/s.zip"},
        {"name":"leaven_nx-0.2.0.zip","size":20,"digest":"sha256:ab12","browser_download_url":"https://example.com/0.2.0.zip"}]},
      {"tag_name":"v0.4.0","draft":false,"body":"no package","assets":[]},
      {"tag_name":"v0.5.0","draft":false,"body":"","assets":[
        {"name":"leaven_nx-0.5.0.zip","size":50,"browser_download_url":"http://example.com/0.5.0.zip"}]}
    ])";
    const auto found = app::newest(answer, known);
    require(known && found && found->version == "0.2.0", "the newest published one with a package");
    if (found) {
        require(found->size == 20 && found->sha256 == "ab12" && found->url == "https://example.com/0.2.0.zip", "its package");
        const std::vector<app::Note> notes = app::read_notes(found->notes);
        require(notes.size() == 2 && notes[1].kind == app::Note::Kind::point && notes[1].text == "One \xC3\xB1",
            "what is new, with no Markdown and nothing of the rest");
    }
    require(!app::newest("[]", known) && known, "no release yet");
    require(!app::newest(R"({"message":"rate limited"})", known) && !known, "an answer that is no list");
    require(!app::newest("[{\"tag_name\":", known) && !known, "half an answer");
    require(!app::newest("", known) && !known, "no answer");
}

void test_places() {
    using enum app::Place;
    constexpr std::array<std::pair<std::string_view, app::Place>, 20> expected{{
        {app::places::plugin, replace},
        {app::places::overlay, replace},
        {app::places::app, replace},
        {game_profile, if_missing},
        {"SaltySD/exceptions.txt", if_missing},
        {"SaltySD/flags/filelog.flag", first_time},
        {app::places::saltynx, saltynx},
        {saltynx_core, saltynx},
        {"switch/leaven_nx/Lossless.dll", skip},
        {"switch/leaven_nx/cache/a/manifest.bin", skip},
        {"SaltySD/plugins/other.elf", replace},
        {"switch/.overlays/other.ovl", replace},
        {"atmosphere/contents/0100000000001000/exefs/main.npdm", replace},
        {"atmosphere/config/system_settings.ini", if_missing},
        {"README.txt", skip},
        {"bootloader/hekate_ipl.ini", skip},
        {"../boot.bin", refuse},
        {"SaltySD/../../boot.bin", refuse},
        {"/atmosphere/x", refuse},
        {"sdmc:/x", refuse},
    }};
    for (const auto& [path, place] : expected) {
        require(app::place_of(path) == place, "the place of " + std::string(path));
    }
}

void test_packed() {
    // "leaven_nx makes a frame between two frames. " six times, by zlib.
    constexpr std::array<std::uint8_t, 45> deflated{0xCB, 0x49, 0x4D, 0x2C, 0x4B, 0xCD, 0x8B, 0xCF, 0xAB, 0x50, 0xC8, 0x4D, 0xCC,
        0x4E, 0x2D, 0x56, 0x48, 0x54, 0x48, 0x2B, 0x4A, 0xCC, 0x4D, 0x55, 0x48, 0x4A, 0x2D, 0x29, 0x4F, 0x4D, 0xCD, 0x53, 0x28,
        0x29, 0xCF, 0x87, 0x88, 0x14, 0xEB, 0x29, 0xE4, 0x0C, 0x63, 0xB5, 0x00};
    std::string text;
    for (int index = 0; index < 6; ++index) {
        text += "leaven_nx makes a frame between two frames. ";
    }
    Entry entry;
    entry.path = "a.txt";
    entry.data.assign(deflated.begin(), deflated.end());
    entry.method = 8;
    entry.size = static_cast<std::uint32_t>(text.size());
    entry.crc = 0x01985C72U;
    Bytes out;
    Bytes zip = zip_of({entry});
    const auto files = app::read_zip(zip);
    require(files && files->size() == 1 && app::unpack(zip, files->front(), out) && out == bytes_of(text), "a compressed file");
    entry.crc ^= 1U;
    zip = zip_of({entry});
    const auto wrong = app::read_zip(zip);
    require(wrong && !app::unpack(zip, wrong->front(), out), "one that is not what it says");
    zip.resize(zip.size() - 30U);
    require(!app::read_zip(zip), "half a zip");
    require(!app::read_zip({}), "no zip");
    require(!app::inflate(deflated, 100, out), "more than there is room for");
    require(app::read_icon(bytes_of("not a picture"), 64).empty(), "an icon that is none");
}

void test_first_install() {
    const Card card;
    const app::Installed result = app::install(zip_of(package()), card.root(), false);
    require(result.done && result.saltynx_changed && !result.other_saltynx, "a card with nothing: " + result.problem);
    require(card.get(app::places::plugin) == "plugin 2" && card.get(app::places::saltynx) == "saltynx 2"
            && card.get(game_profile) == "profile 2" && card.get("SaltySD/flags/filelog.flag").empty(),
        "everything is put on it");
    require(card.get("README.txt") == "(none)" && card.get("switch/leaven_nx/cache/a/manifest.bin") == "(none)",
        "but the documents and what is not to be shared");
    require(card.all().size() == 8U, "and nothing is left beside");
}

void test_update() {
    const Card card;
    card.put(app::places::plugin, "plugin 1");
    card.put(app::places::overlay, "overlay 1");
    card.put(app::places::app, "app 1");
    card.put(app::places::saltynx, "saltynx 1");
    card.put(saltynx_core, "core 2");
    card.put(game_profile, "the player's");
    card.put("switch/leaven_nx/Lossless.dll", "the player's");
    app::Installed result = app::install(zip_of(package()), card.root(), false);
    require(result.done && result.other_saltynx && !result.saltynx_changed, "another SaltyNX is left, and told: " + result.problem);
    require(card.get(app::places::plugin) == "plugin 2" && card.get(app::places::overlay) == "overlay 2"
            && card.get(app::places::app) == "app 2",
        "leaven_nx's files are the new ones");
    require(card.get(game_profile) == "the player's" && card.get("switch/leaven_nx/Lossless.dll") == "the player's"
            && card.get(app::places::saltynx) == "saltynx 1",
        "the player's stay");
    require(card.get("SaltySD/flags/filelog.flag") == "(none)", "no flag for a SaltyNX that was there");

    result = app::install(zip_of(package()), card.root(), true);
    require(result.done && result.saltynx_changed && card.get(app::places::saltynx) == "saltynx 2", "SaltyNX too, when asked");
    result = app::install(zip_of(package()), card.root(), true);
    require(result.done && !result.saltynx_changed && !result.other_saltynx, "the same SaltyNX needs no restart");

    // What this version of the app has never heard of.
    std::vector<Entry> later = package();
    later.push_back(stored("switch/leaven_nx/models/new.bin", "new"));
    later.push_back(stored("SaltySD/plugins/another.elf", "another"));
    result = app::install(zip_of(later), card.root(), true);
    require(result.done && card.get("switch/leaven_nx/models/new.bin") == "new" && card.get("SaltySD/plugins/another.elf") == "another",
        "a later version's new files go in too: " + result.problem);
}

void test_plugin_off() {
    const Card card;
    card.put(app::places::plugin_off, "plugin 1");
    require(app::install(zip_of(package()), card.root(), false).done, "an update with the plugin off");
    require(card.get(app::places::plugin_off) == "plugin 2" && card.get(app::places::plugin) == "(none)", "it stays off");
}

void test_nothing_changes() {
    const Card card;
    card.put(app::places::plugin, "plugin 1");
    card.put(app::places::overlay, "overlay 1");
    card.put(app::places::app, "app 1");
    const auto before = card.all();

    std::vector<Entry> entries = package();
    entries.back().path = "../outside.txt";
    require(!app::install(zip_of(entries), card.root(), true).done && card.all() == before, "a path out of the card");
    entries = package();
    entries[2].crc ^= 1U;
    require(!app::install(zip_of(entries), card.root(), true).done && card.all() == before, "a broken file");
    entries = package();
    entries.erase(entries.begin() + 1);
    require(!app::install(zip_of(entries), card.root(), true).done && card.all() == before, "a package with no plugin");
    Bytes half = zip_of(package());
    half.resize(half.size() / 2U);
    require(!app::install(half, card.root(), true).done && card.all() == before, "half a download");
    // A folder where a file goes: that one cannot be replaced.
    std::filesystem::create_directories(card.root() + saltynx_core + "/inside");
    const app::Installed stuck = app::install(zip_of(package()), card.root(), true);
    require(!stuck.done, "a file that cannot be replaced");
    require(card.all() == before, "and all go back");
}

void test_options() {
    const Card card;
    constexpr std::uint64_t id = 0x0100000000001000ULL;
    unsigned options = 0;
    for (const app::Group& group : app::groups()) {
        for (const app::Option& option : group.options) {
            ++options;
            const app::Values first;
            for (std::size_t index = 0; index < option.names(first).size(); ++index) {
                app::Values values;
                option.set(values, index);
                const std::string what = std::string(group.name) + " / " + option.name + " / " + std::to_string(index);
                require(option.get(values) == index, what + " is what was chosen");
                require(profiles::save(card.root(), id, values), what + " is saved");
                const profiles::Loaded loaded = profiles::load(card.root(), id);
                require(loaded.readable && option.get(loaded.values) == option.get(values)
                        && option.names(loaded.values) == option.names(values),
                    what + " comes back");
            }
        }
    }
    require(options > 20U, "all the options are there");
}

void test_profiles() {
    const Card card;
    constexpr std::uint64_t id = 0x0100000000001000ULL;
    profiles::Loaded loaded = profiles::load(card.root(), id);
    require(!loaded.there && loaded.readable, "a game with no profile has the usual settings");

    // What is not a setting stays.
    card.put(game_profile, "; by hand\n[title]\nname = A game\ntitle_id = 0100000000001000\n[presentation]\nreserve_mb = 12\n");
    loaded = profiles::load(card.root(), id);
    require(loaded.there && loaded.readable && loaded.name == "A game" && loaded.values.reserve_mb == 12, "one written by hand");
    app::Values values = loaded.values;
    values.control.enabled = 1;
    require(profiles::save(card.root(), id, values), "it is saved");
    const std::string text = card.get(game_profile);
    require(text.find("; by hand") != std::string::npos && text.find("name = A game") != std::string::npos,
        "with what was written by hand");
    loaded = profiles::load(card.root(), id);
    require(loaded.values.control.enabled == 1 && loaded.values.reserve_mb == 12, "and its memory as it was");

    card.put(game_profile, "[title\nthis is no profile = = =\n");
    const std::string broken = card.get(game_profile);
    loaded = profiles::load(card.root(), id);
    require(!loaded.readable && !profiles::save(card.root(), id, values) && card.get(game_profile) == broken,
        "one that cannot be read is not written over");
    require(profiles::forget(card.root(), id) && card.get(game_profile) == "(none)", "until the player starts over");
    require(profiles::forget(card.root(), id), "which can be asked twice");
}

// What one shares is what another gets.
void test_shared_settings() {
    constexpr std::uint64_t id = 0x0100000000001000ULL;
    require(shared::pack_profile("").empty(), "the usual settings have nothing to share");
    require(shared::pack_profile("[title\n= =\n").empty(), "nor a profile that cannot be read");
    const Card card;
    app::Values values;
    unsigned changed = 0;
    for (const app::Group& group : app::groups()) {
        for (const app::Option& option : group.options) {
            const std::size_t count = option.names(values).size();
            option.set(values, (option.get(values) + 1U) % count);
            ++changed;
            require(profiles::save(card.root(), id, values), "it is saved");
            const std::string packed = shared::pack_profile(profiles::text(card.root(), id));
            const std::optional<app::Values> back = app::read_values(shared::unpack_profile(packed, id, "A game", 60));
            require(back.has_value(), std::string(option.name) + " can be read by who gets it");
            for (const app::Group& all : app::groups()) {
                for (const app::Option& each : all.options) {
                    require(back && each.get(*back) == each.get(values), std::string(each.name) + " is the same after changing " + option.name);
                }
            }
        }
    }
    require(changed > 20U, "all the options were changed");
    // The most the service takes (service/share).
    require(shared::pack_profile(profiles::text(card.root(), id)).size() <= 1500U, "all of it changed can be sent");

    const std::string one = shared::unpack_profile("enabled=true height_docked=720 reserve_mb=28 ask_game=true filter_docked=fsr1 opt_later=true",
        id, "A game\n[lsfg]", 120);
    require(one.find("title_id = 0100000000001000") != std::string::npos && one.find("name = A game [lsfg]\n") != std::string::npos,
        "with its game's name in one line");
    require(one.find("height_docked = 720") != std::string::npos && one.find("reserve_mb = 28") != std::string::npos
            && one.find("filter_docked = fsr1") != std::string::npos && one.find("docked_refresh = 120") != std::string::npos,
        "and the player's own refresh");
    for (const char* const wrong : {"enabled", "enabled=maybe", "enabled=true;x=1", "enabled=true\nmode=x4_30", "height_docked=99999",
             "[title]=1", "memory_mb=8", "=true", "enabled="}) {
        require(shared::unpack_profile(wrong, id, "A game", 60).empty(), std::string("not taken: ") + wrong);
    }
    require(shared::unpack_profile(std::string(4000, 'a') + "=1", id, "A game", 60).empty(), "nor one that is too long");
    const std::string mode = shared::unpack_profile("mode=x4_30 enabled=true", id, "A game", 60);
    require(mode.find("x4_30") == std::string::npos && mode.find("mode = x2_60") != std::string::npos, "never more than one frame generated");
}

void test_shared_list() {
    using shared::Trust;
    // As scripts/community-profiles.py writes it.
    const shared::List list = shared::read_list(R"({"format": 1, "old_before": "0.1.4", "profiles": [
 {"number": 3, "game": "0100000000001000", "name": "A\ngame", "date": "2027-01-02", "version": "0.1.6", "verified": "", "docked": true,
  "real": 301, "made": 296, "cost_us": 7512, "gpu_mhz": 768, "settings": "enabled=true"},
 {"number": 9, "game": "0100000000001000", "name": "A game", "date": "2027-02-01", "version": "0.1.6", "verified": "", "docked": false,
  "real": 604, "made": 0, "settings": "antialiasing=fxaa"},
 {"number": 1, "game": "0100000000001000", "name": "", "date": "2026-12-30", "version": "0.1.3", "verified": "0.1.4", "settings": "enabled=true flow=2"},
 {"number": 2, "game": "0100000000001000", "name": "A game", "date": "2027-03-01", "version": "0.1.3", "verified": "", "real": -5,
  "gpu_mhz": "x", "settings": "enabled=true"},
 {"number": 8, "game": "0100000000001000", "name": "A game", "date": "2027-03-01", "version": "0.1.2", "verified": "0.1.3", "settings": "enabled=true"},
 {"number": 4, "game": "0100", "name": "No game", "settings": "enabled=true"},
 {"number": 5, "game": "0100000000001000", "name": "A game", "settings": "enabled=perhaps"},
 {"number": 6, "game": "0100000000001000", "name": "A game"}, 7, null]})");
    require(list.known && list.old_before == "0.1.4" && list.profiles.size() == 5U, "only those that can be used");
    std::string order;
    for (const shared::Shared& one : list.profiles) {
        order += std::to_string(one.number) + shared::trust_name(shared::trust_of(one, list.old_before))[0];
    }
    // Verified with a newer version than it was made with, it is as old as that.
    require(order == "1V9U3U8V2V", "the verified first, the very old last, and the newest of each before: " + order);
    if (list.profiles.size() == 5U) {
        const shared::Shared& measured = list.profiles[2];
        require(shared::rate_text(measured) == "30 + 30 fps" && measured.cost_us == 7512 && measured.gpu_mhz == 768 && measured.docked
                && measured.game_name == "A game",
            "with what it measured");
        require(shared::rate_text(list.profiles[1]) == "60 fps" && shared::rate_text(list.profiles[4]).empty(), "or nothing of it");
        require(list.profiles[0].game_name == "0100000000001000", "and a name");
        require(shared::trust_of(list.profiles[4], "0.1.4") == Trust::very_old && shared::trust_of(list.profiles[3], "0.1.4") == Trust::very_old
                && shared::trust_of(list.profiles[3], "0.1.3") == Trust::verified && shared::trust_of(list.profiles[4], "") == Trust::unverified,
            "the three labels");
    }
    for (const char* const wrong : {"", "{", "[]", R"({"format": 2, "profiles": []})", R"({"format": 1})", "404: Not Found"}) {
        require(!shared::read_list(wrong).known, std::string("not a list: ") + wrong);
    }
    const shared::List none = shared::read_list(R"({"format": 1, "profiles": []})");
    require(none.known && none.profiles.empty(), "an empty one is one");

    shared::Shared mine;
    mine.game = 0x01007EF00011E000ULL;
    mine.game_name = "Pok\u00e9mon\n\"x\\\"";
    mine.version = "0.1.6";
    mine.settings = "enabled=true flow=2";
    mine.docked = true;
    mine.real = 300;
    mine.made = 299;
    mine.cost_us = 7512;
    mine.gpu_mhz = 768;
    const std::string sent = shared::share_text(mine);
    require(sent == "{\"format\":1,\"game\":\"01007EF00011E000\",\"name\":\"Pok\u00e9mon x\",\"version\":\"0.1.6\","
                    "\"settings\":\"enabled=true flow=2\",\"real\":300,\"made\":299,\"cost_us\":7512,\"gpu_mhz\":768,\"docked\":true}",
        "what is sent: " + sent);
    using shared::Source;
    require(shared::game_address(Source::branch, mine.game)
                == "https://raw.githubusercontent.com/lemasterxar5/leaven_nx/community/games/01007EF00011E000.json"
            && shared::game_address(Source::service, 0x0100000000001000ULL)
                == "https://leaven-nx-share.lemasterxar5.workers.dev/games/0100000000001000.json"
            && shared::list_address(Source::service) == "https://leaven-nx-share.lemasterxar5.workers.dev/index.json",
        "the game's own list, and all of them");
    const char* const answer = R"({"format": 1, "profiles": [{"number": 1, "game": "01007EF00011E000", "date": "2027-01-01", "version": "0.1.5",
 "verified": "0.1.5", "docked": true, "settings": "enabled=true"}]})";
    shared::List sent_to = shared::read_answer(Source::service, 200, answer);
    require(sent_to.known && sent_to.profiles.size() == 1U, "what the service answers");
    require(!shared::read_answer(Source::service, 404, answer).known && !shared::read_answer(Source::service, 429, answer).known
            && !shared::read_answer(Source::service, 0, "").known && !shared::read_answer(Source::service, 200, "<html>").known
            && !shared::read_answer(Source::branch, 500, "").known,
        "or nothing that is a list: the branch is next");
    require(shared::read_answer(Source::branch, 404, "404: Not Found").known, "where a game with none has no file");
    const shared::List before = sent_to;
    shared::add_sent(sent_to, mine, R"({"message": "Sent.", "number": 7})");
    require(sent_to.profiles.size() == 2U && sent_to.profiles[1].number == 7U && sent_to.profiles[1].settings == mine.settings
            && sent_to.profiles[1].verified.empty() && shared::trust_of(sent_to.profiles[1], sent_to.old_before) == shared::Trust::unverified,
        "the player's own is there as soon as it is sent, unverified");
    require(!shared::same_list(before, sent_to) && shared::same_list(sent_to, sent_to), "which is another list");
    shared::add_sent(sent_to, mine, R"({"message": "Sent.", "number": 7})");
    require(sent_to.profiles.size() == 2U, "once");
    shared::List first;
    shared::add_sent(first, mine, "Sent.");
    require(first.known && first.profiles.size() == 1U && first.profiles[0].number == 0U, "also with no answer to read");
    require(shared::read_service(R"({"share": "https://a.b/share"})") == "https://a.b/share" && shared::read_service(R"({"share": "http://a.b"})").empty()
            && shared::read_service("").empty(),
        "where to send it, encrypted");
    require(shared::read_sent(201) == shared::Sent::done && shared::read_sent(400) == shared::Sent::refused
            && shared::read_sent(429) == shared::Sent::again_later && shared::read_sent(502) == shared::Sent::again_later
            && shared::read_sent(0) == shared::Sent::again_later,
        "what came of it");
}

void test_use_shared() {
    const Card card;
    constexpr std::uint64_t id = 0x0100000000001000ULL;
    shared::Shared one;
    one.number = 12;
    one.game = id;
    one.game_name = "A game";
    one.settings = "enabled=true height_docked=720";
    const std::string own = "; by hand\n[title]\nname = Mine\ntitle_id = 0100000000001000\n[lsfg]\nheight_docked = 540\ndocked_refresh = 120\n";
    card.put(game_profile, own);
    require(!profiles::kept_aside(card.root(), id) && profiles::use(card.root(), id, one), "it is used");
    app::Values now = profiles::load(card.root(), id).values;
    require(now.control.enabled == 1 && now.control.height_docked == 720 && now.control.docked_refresh_hz == 120, "with the player's refresh");
    require(card.get(game_profile).starts_with("; A profile of the community: number 12\n") && shared::in_use(card.get(game_profile)) == 12U
            && !shared::in_use(own),
        "and says which it is");
    one.settings = "enabled=true height_docked=900";
    require(profiles::use(card.root(), id, one) && profiles::load(card.root(), id).values.control.height_docked == 900, "another after it");
    require(profiles::kept_aside(card.root(), id) && profiles::bring_back(card.root(), id) && card.get(game_profile) == own,
        "what comes back is the player's own, not the first of the community's");
    require(!profiles::kept_aside(card.root(), id) && !profiles::bring_back(card.root(), id), "once");

    one.settings = "enabled=perhaps";
    require(!profiles::use(card.root(), id, one) && card.get(game_profile) == own, "one that cannot be read changes nothing");
    require(profiles::forget(card.root(), id), "with none of its own");
    one.settings = "enabled=true";
    require(profiles::use(card.root(), id, one) && profiles::bring_back(card.root(), id) && card.get(game_profile) == "(none)",
        "none comes back");
}

void test_kept_out() {
    namespace guard = lsfg::start_guard;
    const Card card;
    constexpr std::uint64_t id = 0x0100000000001000ULL;
    const std::string folder = std::string(game_profile).substr(0, std::string_view(game_profile).rfind('/') + 1U);
    card.put(game_profile, "[title]\ntitle_id = 0100000000001000\n");
    require(profiles::kept(card.root(), id).out == app::Kept::no && profiles::kept(card.root(), id).grown == 0, "nothing known of it");
    guard::Record record;
    record.profile = guard::digest(profiles::text(card.root(), id));
    record.kept = guard::Kept::crashed;
    std::array<char, 128> line{};
    card.put(folder + "start.txt", std::string(line.data(), guard::write(record, line)));
    require(profiles::kept(card.root(), id).out == app::Kept::crashed, "the plugin stays out of it");
    app::Values values = profiles::load(card.root(), id).values;
    values.control.height_docked = 540;
    require(profiles::save(card.root(), id, values) && profiles::kept(card.root(), id).out == app::Kept::no, "until something changes");
    record.profile = guard::digest(profiles::text(card.root(), id));
    card.put(folder + "start.txt", std::string(line.data(), guard::write(record, line)));
    require(profiles::kept(card.root(), id).out == app::Kept::crashed && profiles::try_again(card.root(), id)
            && profiles::kept(card.root(), id).out == app::Kept::no && profiles::try_again(card.root(), id),
        "or it is asked for");

    std::string grown;
    for (int part = 0; part < 600; ++part) {
        grown += "+3600\n";
    }
    card.put(folder + "grown.txt", grown + "+36");
    require(profiles::kept(card.root(), id).grown == 2160000U, "what has grown");
    require(card.get(folder + "grown.txt") == "+2160000\n" && profiles::kept(card.root(), id).grown == 2160000U, "and in one line");
}

void test_culture() {
    require(app::add_grown("") == 0 && app::add_grown("+5\n+7\nno\n+x\n-3\n+8 \n+1") == 12U, "only whole lines");
    require(app::grouped(0) == "0" && app::grouped(999) == "999" && app::grouped(1000) == "1 000" && app::grouped(1234567) == "1 234 567",
        "a number in threes");
    int before = 0;
    for (std::uint64_t frames = 1; frames < 1'000'000'000U; frames *= 3U) {
        const int cells = app::cells_of(frames);
        require(cells >= before && cells >= 1 && cells <= app::most_cells, "it only grows");
        before = cells;
    }
    require(app::cells_of(0) == 0 && before == app::most_cells, "from nothing to full");
    for (const std::size_t games : {1U, 2U, 9U, 60U}) {
        std::vector<float> radii;
        for (std::size_t game = 0; game < games; ++game) {
            radii.push_back(app::colony_radius(static_cast<int>(40U * (games - game) / games)));
        }
        const app::Dish dish = app::place_colonies(radii, 250.0F);
        require(dish.middles.size() == games && dish.scale > 0.0F && dish.scale <= 1.0F, "each has its place");
        for (std::size_t a = 0; a < games; ++a) {
            require((std::hypot(dish.middles[a].x, dish.middles[a].y) + radii[a]) * dish.scale <= 250.5F, "inside the dish");
            for (std::size_t b = 0; b < a; ++b) {
                require(std::hypot(dish.middles[a].x - dish.middles[b].x, dish.middles[a].y - dish.middles[b].y) >= radii[a] + radii[b],
                    "and over no other");
            }
        }
    }
}

} // namespace

int main() {
    test_versions();
    test_newest();
    test_places();
    test_packed();
    test_first_install();
    test_update();
    test_plugin_off();
    test_nothing_changes();
    test_options();
    test_profiles();
    test_shared_settings();
    test_shared_list();
    test_use_shared();
    test_kept_out();
    test_culture();
    if (g_failures != 0) {
        std::printf("app_tests: %d failures\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("app_tests: OK\n");
    return EXIT_SUCCESS;
}
