// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Every prepared cache in one file. A game waits while the plugin reads the
// caches, and each call to the card from there costs what a whole service
// call does: eight caches are 208 files and a thousand calls, this file is a
// dozen. It is only a copy. It is checked whole and against the folders it
// was made from, and made again from them when it is missing, old or damaged.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <dirent.h>
#include <span>

namespace lsfg::cache_pack {

inline constexpr std::size_t max_files = 640;
inline constexpr std::size_t max_folders = 48;
inline constexpr std::size_t max_path = 160;
inline constexpr std::size_t max_name = 16;  // "manifest.bin", "24.dksh"

struct File {
    char name[max_name];
    std::uint32_t folder;
    std::uint32_t offset;  // in the data
    std::uint32_t size;
};

struct Folder {
    char path[max_path];
    std::uint32_t files;  // none: it holds no whole cache
};

// Plain arrays: the plugin has no heap of its own where it reads them.
struct Index {
    std::uint32_t folder_count;
    std::uint32_t file_count;
    std::uint32_t used;  // bytes of the data
    Folder folders[max_folders];
    File files[max_files];
};

// The card, as whoever asks reaches it: SaltyNX's calls before a game starts,
// the C library's in the app.
struct Card {
    FILE* (*open)(const char* path, const char* mode);
    std::size_t (*read)(void* to, std::size_t size, FILE* file);
    std::size_t (*write)(const void* from, std::size_t size, FILE* file);
    void (*close)(FILE* file);
    DIR* (*open_folder)(const char* path);
    const dirent* (*next)(DIR* folder);
    void (*close_folder)(DIR* folder);
};

// The C library's.
[[nodiscard]] const Card& plain_card() noexcept;

struct Places {
    std::span<const char* const> folders;  // each a cache
    std::span<const char* const> roots;    // each folder in them a cache
    const char* pack;
};

// The console's, in the order the generator looks for its cache.
[[nodiscard]] const Places& console_places() noexcept;

struct Loaded {
    bool from_pack{};
    bool written{};  // made again
};

// The caches into data, from the pack or else from their folders, and then
// the pack is written for the next time. What does not fit in data is left
// out, and no pack is written.
Loaded load(const Card& card, const Places& places, Index& index, std::span<std::uint8_t> data) noexcept;

} // namespace lsfg::cache_pack
