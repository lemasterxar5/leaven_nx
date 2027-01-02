// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/cache_pack.hpp>

#include <lsfg/common/cache_format.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace lsfg::cache_pack {
namespace {

constexpr std::uint32_t pack_magic = 0x50584E4C;  // "LNXP"
constexpr std::uint32_t pack_version = 1;
constexpr const char* manifest = "manifest.bin";
// What goes in one call to the card.
constexpr std::size_t step = 0x40000;

struct Header {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t folder_size;  // of each, as they are kept
    std::uint32_t file_size;
    std::uint32_t folder_count;
    std::uint32_t file_count;
    std::uint32_t used;
    std::uint32_t crc;  // of all of it, this field as zero
};
static_assert(sizeof(Header) == 32);

[[nodiscard]] bool join(std::span<char> out, const char* const folder, const char* const name) noexcept {
    const int length = std::snprintf(out.data(), out.size(), "%s/%s", folder, name);
    return length > 0 && static_cast<std::size_t>(length) < out.size();
}

// As much as there is, up to size.
[[nodiscard]] std::size_t read_all(const Card& card, FILE* const file, void* const to, const std::size_t size) noexcept {
    std::size_t done = 0;
    while (done < size) {
        const std::size_t asked = std::min(step, size - done);
        const std::size_t got = card.read(static_cast<std::uint8_t*>(to) + done, asked, file);
        done += got;
        if (got < asked) {
            break;  // its end
        }
    }
    return done;
}

[[nodiscard]] bool write_all(const Card& card, FILE* const file, const void* const from, const std::size_t size) noexcept {
    for (std::size_t done = 0; done < size;) {
        const std::size_t put
            = card.write(static_cast<const std::uint8_t*>(from) + done, std::min(step, size - done), file);
        if (put == 0) {
            return false;
        }
        done += put;
    }
    return true;
}

template <class T>
[[nodiscard]] std::span<const std::uint8_t> bytes_of(const T* const first, const std::size_t count) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(first), count * sizeof(T)};
}

[[nodiscard]] std::uint32_t crc_of(Header header, const Index& index, const std::uint8_t* const data) noexcept {
    header.crc = 0;
    std::uint32_t crc = cache::crc32(bytes_of(&header, 1));
    crc = cache::crc32(bytes_of(index.folders, index.folder_count), crc);
    crc = cache::crc32(bytes_of(index.files, index.file_count), crc);
    return cache::crc32({data, index.used}, crc);
}

[[nodiscard]] Header header_of(const Index& index) noexcept {
    return {pack_magic, pack_version, sizeof(Folder), sizeof(File), index.folder_count, index.file_count, index.used, 0};
}

void clear(Index& index) noexcept {
    index.folder_count = 0;
    index.file_count = 0;
    index.used = 0;
}

[[nodiscard]] bool a_folder(const dirent& entry) noexcept {
    if (entry.d_name[0] == '.') {
        return false;
    }
#ifdef DT_DIR
    if (entry.d_type != DT_UNKNOWN) {
        return entry.d_type == DT_DIR;
    }
#endif
    // Without its kind: the caches' folders have no extension.
    return std::strchr(entry.d_name, '.') == nullptr;
}

[[nodiscard]] bool of_a_cache(const char* const name) noexcept {
    const std::size_t length = std::strlen(name);
    return std::strcmp(name, manifest) == 0 || (length > 5 && std::strcmp(name + length - 5, ".dksh") == 0);
}

// Each folder in root, by name: called with its whole path until told false.
// False when one was left out.
template <class Each>
[[nodiscard]] bool each_folder(const Card& card, const char* const root, const Each& each) noexcept {
    DIR* const folder = card.open_folder(root);
    if (folder == nullptr) {
        return true;
    }
    bool all = true;
    while (const dirent* const entry = card.next(folder)) {
        if (!a_folder(*entry)) {
            continue;
        }
        std::array<char, max_path> path;
        if (!join(path, root, entry->d_name) || !each(path.data())) {
            all = false;
            break;
        }
    }
    card.close_folder(folder);
    return all;
}

// ---- from the folders ---------------------------------------------------------

enum class Took { all, none, no_room };

// A file whole, at the end of the data.
[[nodiscard]] bool take_file(const Card& card, const Folder& folder, const char* const name, Index& index,
    const std::span<std::uint8_t> data) noexcept {
    std::array<char, max_path + max_name> path;
    if (index.file_count == max_files || std::strlen(name) >= max_name || !join(path, folder.path, name)) {
        return false;
    }
    FILE* const from = card.open(path.data(), "rb");
    if (from == nullptr) {
        return false;
    }
    std::uint8_t* const to = data.data() + index.used;
    const std::size_t room = data.size() - index.used;
    const std::size_t size = read_all(card, from, to, room);
    card.close(from);
    if (size == room) {
        return false;  // there may be more of it
    }
    File& file = index.files[index.file_count];
    file = {};
    std::memcpy(file.name, name, std::strlen(name));
    file.folder = static_cast<std::uint32_t>(&folder - index.folders);
    file.offset = index.used;
    file.size = static_cast<std::uint32_t>(size);
    // The caches share most modules (one network at every flow, and in both
    // the shared and leaven_nx's folders): one with the same bytes as another
    // before takes no more of the data.
    for (std::uint32_t at = 0; at < index.file_count; ++at) {
        const File& before = index.files[at];
        if (before.size == size && std::memcmp(data.data() + before.offset, to, size) == 0) {
            file.offset = before.offset;
            ++index.file_count;
            return true;
        }
    }
    const std::size_t end = (index.used + size + 15U) & ~std::size_t{15};
    std::memset(to + size, 0, std::min(end, data.size()) - index.used - size);
    index.used = static_cast<std::uint32_t>(std::min(end, data.size()));
    ++index.file_count;
    return true;
}

// Every file of a folder's cache, or none of them.
[[nodiscard]] Took take_folder(const Card& card, const char* const path, Index& index,
    const std::span<std::uint8_t> data) noexcept {
    if (index.folder_count == max_folders || std::strlen(path) >= max_path) {
        return Took::no_room;
    }
    Folder& folder = index.folders[index.folder_count];
    folder = {};
    std::memcpy(folder.path, path, std::strlen(path));
    DIR* const open = card.open_folder(path);
    if (open == nullptr) {
        return Took::none;
    }
    const std::uint32_t files = index.file_count;
    const std::uint32_t used = index.used;
    bool all = true;
    bool whole = false;
    while (const dirent* const entry = card.next(open)) {
        if (!of_a_cache(entry->d_name)) {
            continue;
        }
        if (!take_file(card, folder, entry->d_name, index, data)) {
            all = false;
            break;
        }
        whole = whole || std::strcmp(entry->d_name, manifest) == 0;
    }
    card.close_folder(open);
    if (!all || !whole) {
        index.file_count = files;
        index.used = used;
        return all ? Took::none : Took::no_room;
    }
    folder.files = index.file_count - files;
    ++index.folder_count;
    return Took::all;
}

// Whether nothing was left out.
[[nodiscard]] bool gather(const Card& card, const Places& places, Index& index, const std::span<std::uint8_t> data) noexcept {
    clear(index);
    bool all = true;
    for (const char* const path : places.folders) {
        all = take_folder(card, path, index, data) != Took::no_room && all;
    }
    for (const char* const root : places.roots) {
        // The names first, each in its place: one folder open at a time.
        const std::uint32_t first = index.folder_count;
        std::uint32_t end = first;
        all = each_folder(card, root, [&index, &end](const char* const path) {
            if (end == max_folders) {
                return false;
            }
            std::memcpy(index.folders[end++].path, path, std::strlen(path) + 1);
            return true;
        }) && all;
        for (std::uint32_t at = first; at < end; ++at) {
            std::array<char, max_path> path;
            std::memcpy(path.data(), index.folders[at].path, path.size());
            const Took took = take_folder(card, path.data(), index, data);
            // One with no whole cache is noted too, with no files: the pack
            // is made from it as well.
            index.folder_count = at + 1U;
            all = took != Took::no_room && all;
        }
    }
    return all;
}

[[nodiscard]] bool write(const Card& card, const char* const path, const Index& index, const std::uint8_t* const data) noexcept {
    Header header = header_of(index);
    header.crc = crc_of(header, index, data);
    FILE* const file = card.open(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const bool done = write_all(card, file, &header, sizeof(header))
        && write_all(card, file, index.folders, index.folder_count * sizeof(Folder))
        && write_all(card, file, index.files, index.file_count * sizeof(File)) && write_all(card, file, data, index.used);
    card.close(file);
    return done;
}

// ---- from the pack --------------------------------------------------------------

[[nodiscard]] bool sound(const Index& index) noexcept {
    for (std::uint32_t at = 0; at < index.folder_count; ++at) {
        if (std::memchr(index.folders[at].path, 0, max_path) == nullptr) {
            return false;
        }
    }
    for (std::uint32_t at = 0; at < index.file_count; ++at) {
        const File& file = index.files[at];
        if (std::memchr(file.name, 0, max_name) == nullptr || file.folder >= index.folder_count || file.size > index.used
            || file.offset > index.used - file.size) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool read(const Card& card, const char* const path, Index& index, const std::span<std::uint8_t> data) noexcept {
    clear(index);
    FILE* const file = card.open(path, "rb");
    if (file == nullptr) {
        return false;
    }
    const auto take = [&card, file](void* const to, const std::size_t size) {
        return read_all(card, file, to, size) == size;
    };
    Header header{};
    bool good = take(&header, sizeof(header)) && header.magic == pack_magic && header.version == pack_version
        && header.folder_size == sizeof(Folder) && header.file_size == sizeof(File) && header.folder_count <= max_folders
        && header.file_count <= max_files && header.used <= data.size();
    if (good) {
        good = take(index.folders, header.folder_count * sizeof(Folder))
            && take(index.files, header.file_count * sizeof(File)) && take(data.data(), header.used);
    }
    card.close(file);
    if (good) {
        index.folder_count = header.folder_count;
        index.file_count = header.file_count;
        index.used = header.used;
        good = crc_of(header, index, data.data()) == header.crc && sound(index);
    }
    if (!good) {
        clear(index);
    }
    return good;
}

[[nodiscard]] const File* manifest_of(const Index& index, const std::uint32_t folder) noexcept {
    const File* const end = index.files + index.file_count;
    const File* const found = std::find_if(index.files, end, [folder](const File& file) {
        return file.folder == folder && std::strcmp(file.name, manifest) == 0;
    });
    return found != end ? found : nullptr;
}

// Whether the folders are still those it was made from. What a folder in the
// roots holds is in its name (the DLL's hash and the options'); the others
// keep theirs, and their manifests' headers, which have the checksum of the
// rest, are compared.
[[nodiscard]] bool current(const Card& card, const Places& places, const Index& index, const std::uint8_t* const data) noexcept {
    std::uint32_t next = 0;
    const auto is_next = [&index, &next](const char* const path) {
        return next < index.folder_count && std::strcmp(index.folders[next].path, path) == 0;
    };
    const auto open_manifest = [&card](const char* const folder) -> FILE* {
        std::array<char, max_path + max_name> path;
        return join(path, folder, manifest) ? card.open(path.data(), "rb") : nullptr;
    };
    for (const char* const path : places.folders) {
        FILE* const file = open_manifest(path);
        if (file == nullptr) {
            if (is_next(path)) {
                return false;
            }
            continue;
        }
        std::array<std::uint8_t, sizeof(cache::ManifestHeader)> now{};
        const std::size_t size = read_all(card, file, now.data(), now.size());
        card.close(file);
        const File* const then = is_next(path) ? manifest_of(index, next) : nullptr;
        if (then == nullptr || size != now.size() || then->size < size || std::memcmp(data + then->offset, now.data(), size) != 0) {
            return false;
        }
        ++next;
    }
    for (const char* const root : places.roots) {
        if (!each_folder(card, root, [&](const char* const path) {
                if (!is_next(path)) {
                    return false;
                }
                ++next;
                return true;
            })) {
            return false;
        }
    }
    if (next != index.folder_count) {
        return false;
    }
    // One that held no whole cache may have been finished since.
    for (std::uint32_t at = 0; at < index.folder_count; ++at) {
        if (index.folders[at].files == 0) {
            if (FILE* const file = open_manifest(index.folders[at].path); file != nullptr) {
                card.close(file);
                return false;
            }
        }
    }
    return true;
}

} // namespace

const Card& plain_card() noexcept {
    static constexpr Card card{
        [](const char* const path, const char* const mode) { return std::fopen(path, mode); },
        [](void* const to, const std::size_t size, FILE* const file) { return std::fread(to, 1, size, file); },
        [](const void* const from, const std::size_t size, FILE* const file) { return std::fwrite(from, 1, size, file); },
        [](FILE* const file) { static_cast<void>(std::fclose(file)); },
        [](const char* const path) { return opendir(path); },
        [](DIR* const folder) -> const dirent* { return readdir(folder); },
        [](DIR* const folder) { static_cast<void>(closedir(folder)); },
    };
    return card;
}

const Places& console_places() noexcept {
    static constexpr std::array<const char*, 4> folders{
        "sdmc:/config/lsfg/Cache/Deko3D/Quality",
        "sdmc:/switch/leaven_nx/Cache/Quality",
        "sdmc:/config/lsfg/Cache/Deko3D/Performance",
        "sdmc:/switch/leaven_nx/Cache/Performance",
    };
    static constexpr std::array<const char*, 2> roots{"sdmc:/switch/leaven_nx/cache", "sdmc:/switch/lsfg-nx/cache"};
    // With a dot: for a version that looks for folders here, a file.
    static constexpr Places places{folders, roots, "sdmc:/switch/leaven_nx/cache/start.pack"};
    return places;
}

Loaded load(const Card& card, const Places& places, Index& index, const std::span<std::uint8_t> data) noexcept {
    Loaded out;
    if (read(card, places.pack, index, data) && current(card, places, index, data.data())) {
        out.from_pack = true;
        return out;
    }
    if (gather(card, places, index, data) && index.file_count != 0) {
        out.written = write(card, places.pack, index, data.data());
    }
    return out;
}

} // namespace lsfg::cache_pack
