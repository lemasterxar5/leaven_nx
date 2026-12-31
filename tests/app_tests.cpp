// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the app does to the card: which release it takes, what an update
// writes and what it leaves alone, and each option through a profile.

#include "app/install.hpp"
#include "app/options.hpp"
#include "app/packed.hpp"
#include "app/release.hpp"
#include "console/profiles.hpp"

#include <lsfg/common/cache_format.hpp>

#include <algorithm>
#include <array>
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
    if (g_failures != 0) {
        std::printf("app_tests: %d failures\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("app_tests: OK\n");
    return EXIT_SUCCESS;
}
