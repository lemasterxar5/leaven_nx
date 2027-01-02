// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The single file of the caches: what it gives is what the folders hold, it
// takes few calls to the card, and it is never believed when it is damaged
// or its folders are others.

#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/cache_pack.hpp>
#include <lsfg/common/policy.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace pack = lsfg::cache_pack;
using Bytes = std::vector<std::uint8_t>;

void require(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

unsigned g_calls = 0;
bool g_full_card = false;

// The C library's, counted: each is a service call from a game.
const pack::Card& counted() {
    static const pack::Card card{
        [](const char* const path, const char* const mode) {
            ++g_calls;
            return g_full_card && mode[0] == 'w' ? nullptr : pack::plain_card().open(path, mode);
        },
        [](void* const to, const std::size_t size, FILE* const file) { return ++g_calls, pack::plain_card().read(to, size, file); },
        [](const void* const from, const std::size_t size, FILE* const file) {
            return ++g_calls, pack::plain_card().write(from, size, file);
        },
        [](FILE* const file) { ++g_calls, pack::plain_card().close(file); },
        [](const char* const path) { return ++g_calls, pack::plain_card().open_folder(path); },
        [](DIR* const folder) { return ++g_calls, pack::plain_card().next(folder); },
        [](DIR* const folder) { ++g_calls, pack::plain_card().close_folder(folder); },
    };
    return card;
}

void put(const fs::path& path, const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

[[nodiscard]] Bytes get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// A card with the app's eight configurations: two networks, four flows. Or
// fewer, where it is read many times.
struct Card {
    fs::path root;
    std::vector<std::string> kept;
    std::array<const char*, 2> folders{};
    std::array<const char*, 2> roots{};
    std::string pack_path;
    std::mt19937 random{7};

    explicit Card(const char* const name, const int flows = 4, const int count = 25) : root(fs::temp_directory_path() / name) {
        fs::remove_all(root);
        kept = {(root / "shared/Quality").generic_string(), (root / "shared/Performance").generic_string(),
            (root / "cache").generic_string(), (root / "other").generic_string()};
        folders = {kept[0].c_str(), kept[1].c_str()};
        roots = {kept[2].c_str(), kept[3].c_str()};
        pack_path = (root / "cache/start.pack").generic_string();
        for (int network = 0; network < 2; ++network) {
            std::vector<Bytes> modules;
            for (int index = 0; index < count; ++index) {
                modules.push_back(any(3000 + static_cast<std::size_t>(index) * 700));
            }
            for (int flow = 0; flow < flows; ++flow) {
                cache(root / "cache" / (std::string(40, static_cast<char>('a' + network)) + std::to_string(flow)), modules);
            }
        }
    }
    ~Card() {
        fs::remove_all(root);
    }
    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;

    [[nodiscard]] Bytes any(const std::size_t size) {
        Bytes out(size);
        for (std::uint8_t& byte : out) {
            byte = static_cast<std::uint8_t>(random());
        }
        return out;
    }
    void cache(const fs::path& folder, const std::vector<Bytes>& modules) {
        for (std::size_t index = 0; index < modules.size(); ++index) {
            put(folder / ((index < 10 ? "0" : "") + std::to_string(index) + ".dksh"), modules[index]);
        }
        put(folder / "manifest.bin", any(5000));
    }
    [[nodiscard]] pack::Places places() const {
        return {folders, roots, pack_path.c_str()};
    }
};

struct Read {
    pack::Loaded how;
    std::map<std::string, Bytes> files;  // by their whole path
    std::size_t used{};
    std::size_t empty{};  // folders with no cache
    unsigned calls{};
};

[[nodiscard]] Read load(const Card& card, const std::size_t room = 4U << 20U) {
    const auto index = std::make_unique<pack::Index>();
    std::memset(static_cast<void*>(index.get()), 0xA5, sizeof(pack::Index));
    Bytes data(room, 0x5A);
    Read out;
    g_calls = 0;
    out.how = pack::load(counted(), card.places(), *index, data);
    out.calls = g_calls;
    out.used = index->used;
    for (std::uint32_t at = 0; at < index->folder_count; ++at) {
        out.empty += index->folders[at].files == 0 ? 1U : 0U;
    }
    for (std::uint32_t at = 0; at < index->file_count; ++at) {
        const pack::File& file = index->files[at];
        require(file.offset % 16 == 0 && file.offset + file.size <= index->used, "every file is inside the data");
        const auto* const first = data.data() + file.offset;
        out.files[std::string(index->folders[file.folder].path) + "/" + file.name] = Bytes(first, first + file.size);
    }
    return out;
}

[[nodiscard]] std::map<std::string, Bytes> on_card(const Card& card) {
    std::map<std::string, Bytes> out;
    for (const auto& entry : fs::recursive_directory_iterator(card.root)) {
        if (entry.is_regular_file() && (entry.path().extension() == ".dksh" || entry.path().filename() == "manifest.bin")) {
            out[entry.path().generic_string()] = get(entry.path());
        }
    }
    return out;
}

void test_the_same_as_the_folders() {
    const Card card("leaven-pack-same");
    const Read first = load(card);
    require(!first.how.from_pack && first.how.written, "the first time it is made");
    require(first.files == on_card(card) && first.files.size() == 208, "all of the folders' files");
    const Read second = load(card);
    require(second.how.from_pack && !second.how.written, "and then read");
    require(second.files == first.files && second.used == first.used, "with the same in it");
    require(second.calls < 30 && first.calls > 800, "in few calls to the card");
    std::cout << "208 files: " << first.calls << " calls from their folders, " << second.calls << " from the pack\n";
}

void test_changed_folders() {
    Card card("leaven-pack-changed", 1, 4);
    static_cast<void>(load(card));
    const auto again = [&card](const char* const what) {
        const Read read = load(card);
        require(!read.how.from_pack && read.how.written && read.files == on_card(card), what);
        require(load(card).how.from_pack, "and the new one is good");
    };
    const std::vector<Bytes> modules{card.any(900), card.any(1000)};
    card.cache(card.root / "cache/new", modules);
    again("another configuration prepared");
    fs::remove_all(card.root / "cache/new");
    again("one deleted");
    card.cache(card.root / "other/first", modules);
    again("another app's");
    card.cache(card.root / "shared/Performance", modules);
    again("the shared folder's, new");
    card.cache(card.root / "shared/Performance", {card.any(900), card.any(1000)});
    again("the shared folder's, changed");
    fs::remove_all(card.root / "shared/Performance");
    again("the shared folder's, deleted");
    // Stopped halfway: with no manifest there is no cache in it.
    put(card.root / "cache/half/00.dksh", card.any(800));
    Read read = load(card);
    require(!read.how.from_pack && read.how.written && read.empty == 1 && read.files.size() == 2 * 5 + 3, "one not finished is left out");
    read = load(card);
    require(read.how.from_pack && read.empty == 1, "without looking into it each time");
    put(card.root / "cache/half/manifest.bin", card.any(5000));
    again("until it is finished");
    fs::remove(card.pack_path);
    again("with no pack");
    // Other files are nobody's.
    put(card.root / "cache/new.txt", card.any(10));
    put(card.root / "cache/half/notes.txt", card.any(10));
    require(load(card).how.from_pack, "other files change nothing");
}

void test_damage() {
    Card card("leaven-pack-damage", 1, 3);
    const Read good = load(card);
    const Bytes whole = get(card.pack_path);
    const auto survives = [&](const Bytes& bytes, const char* const what) {
        put(card.pack_path, bytes);
        const Read read = load(card);
        require(!read.how.from_pack && read.how.written && read.files == good.files, what);
        require(get(card.pack_path) == whole, "and it is put right");
    };
    for (int round = 0; round < 60; ++round) {
        Bytes bytes = whole;
        // The header and the lists too, not only the large part.
        const std::size_t limit = round % 3 == 0 ? 32U : round % 3 == 1 ? 500U : bytes.size();
        bytes[card.random() % limit] ^= static_cast<std::uint8_t>(1U << (card.random() % 8U));
        survives(bytes, "a changed bit is seen");
    }
    for (const std::size_t size : {std::size_t{0}, std::size_t{31}, std::size_t{400}, whole.size() / 2, whole.size() - 1}) {
        survives(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)), "one cut short is seen");
    }
    survives(card.any(whole.size()), "and one of anything");
}

void test_no_room() {
    Card card("leaven-pack-room");
    g_full_card = true;
    Read read = load(card);
    require(!read.how.from_pack && !read.how.written && read.files.size() == 208, "a full card: from the folders, every time");
    g_full_card = false;
    const Read whole = load(card);
    // Less memory than they take: what fits, and the pack is left as it was.
    const Bytes before = get(card.pack_path);
    read = load(card, whole.used / 2);
    require(!read.how.from_pack && !read.how.written && !read.files.empty() && read.files.size() < 208, "what fits");
    require(read.files.size() % 26 == 0 && get(card.pack_path) == before, "in whole caches, and no pack of them");
    fs::remove_all(card.root);
    read = load(card);
    require(!read.how.from_pack && !read.how.written && read.files.empty(), "nothing prepared, nothing written");
    // More caches than it has places for.
    for (int index = 0; index < 60; ++index) {
        card.cache(card.root / "cache" / ("c" + std::to_string(index)), {card.any(100)});
    }
    read = load(card);
    require(!read.how.written && read.files.size() == 2U * pack::max_folders, "the first ones");
}

void test_console_places() {
    const pack::Places& places = pack::console_places();
    std::vector<std::string> wanted;
    for (const bool performance : {false, true}) {
        for (const std::string& path : lsfg::policy::cache_directories(performance)) {
            wanted.push_back(path);
        }
    }
    require(std::vector<std::string>(places.folders.begin(), places.folders.end()) == wanted, "the folders the generator looks in");
    const std::string path = places.pack;
    require(path.starts_with(places.roots[0]) && path.substr(path.rfind('/')).find('.') != std::string::npos,
        "the updater leaves it alone, and no version takes it for a folder");
}

void test_checksum() {
    const std::array<std::uint8_t, 9> digits{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    const std::span<const std::uint8_t> all{digits};
    require(lsfg::cache::crc32(all) == 0xCBF43926U, "the checksum of the standard's example");
    require(lsfg::cache::crc32(all.subspan(4), lsfg::cache::crc32(all.first(4))) == 0xCBF43926U, "and in two parts");
}

} // namespace

int main() {
    test_checksum();
    test_console_places();
    test_the_same_as_the_folders();
    test_changed_folders();
    test_damage();
    test_no_room();
    return 0;
}
