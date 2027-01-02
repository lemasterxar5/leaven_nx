// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "preload.hpp"

#include "start_log.hpp"

#include <switch.h>

#include <saltysd_core.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/iosupport.h>

#include <lsfg/common/cache_pack.hpp>

// Weak: a core before 1.x leaves them null. Called through the address that
// is looked at: SaltyNX writes a line of its log for each way to reach one.
extern "C" {
__attribute__((weak, noplt)) bool SaltySDCore_ReserveMemory(size_t size);
__attribute__((weak, noplt)) uintptr_t SaltySDCore_GetReservedMemory(size_t* size);
}

namespace lsfg::plugin::preload {
namespace {

using cache_pack::File;

cache_pack::Index g_index{};
bool g_from_pack = false;
std::uint32_t g_milliseconds = 0;

std::uint8_t* g_data = nullptr;
std::size_t g_capacity = 0;
std::size_t g_extra_wanted = 0;
std::uint8_t* g_extra = nullptr;
std::size_t g_extra_size = 0;
std::size_t g_reserved = 0;

const char* strip(const char* path) noexcept {
    const char* const colon = std::strchr(path, ':');
    return colon != nullptr ? colon + 1 : path;
}

// Through SaltyNX's core, before the game runs.
constexpr cache_pack::Card core_card{
    [](const char* const path, const char* const mode) { return SaltySDCore_fopen(path, mode); },
    [](void* const to, const std::size_t size, FILE* const file) { return SaltySDCore_fread(to, 1, size, file); },
    [](const void* const from, const std::size_t size, FILE* const file) { return SaltySDCore_fwrite(from, 1, size, file); },
    [](FILE* const file) { static_cast<void>(SaltySDCore_fclose(file)); },
    [](const char* const path) { return SaltySDCore_opendir(path); },
    [](DIR* const folder) -> const dirent* { return SaltySDCore_readdir(folder); },
    [](DIR* const folder) { static_cast<void>(SaltySDCore_closedir(folder)); },
};

[[nodiscard]] const File* find(const char* const path) noexcept {
    const char* const wanted = strip(path);
    const char* const slash = std::strrchr(wanted, '/');
    if (slash == nullptr) {
        return nullptr;
    }
    const auto length = static_cast<std::size_t>(slash - wanted);
    for (std::size_t index = 0; index < g_index.file_count; ++index) {
        const File& file = g_index.files[index];
        const char* const directory = strip(g_index.folders[file.folder].path);
        if (std::strcmp(file.name, slash + 1) == 0 && std::strncmp(directory, wanted, length) == 0
            && directory[length] == '\0') {
            return &file;
        }
    }
    return nullptr;
}

struct Open {
    std::uint32_t file;
    std::uint32_t position;
};

int open_file(struct _reent* r, void* file_struct, const char* path, int flags, int) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        r->_errno = EROFS;
        return -1;
    }
    const File* const file = find(path);
    if (file == nullptr) {
        r->_errno = ENOENT;
        return -1;
    }
    *static_cast<Open*>(file_struct) = Open{static_cast<std::uint32_t>(file - g_index.files), 0};
    return 0;
}

int close_file(struct _reent*, void*) {
    return 0;
}

ssize_t read_file_op(struct _reent*, void* fd, char* ptr, size_t len) {
    Open& open = *static_cast<Open*>(fd);
    const File& file = g_index.files[open.file];
    const std::size_t left = file.size - open.position;
    const std::size_t count = len < left ? len : left;
    std::memcpy(ptr, g_data + file.offset + open.position, count);
    open.position += static_cast<std::uint32_t>(count);
    return static_cast<ssize_t>(count);
}

off_t seek_file(struct _reent* r, void* fd, off_t position, int origin) {
    Open& open = *static_cast<Open*>(fd);
    const File& file = g_index.files[open.file];
    off_t at = position;
    if (origin == SEEK_CUR) {
        at += open.position;
    } else if (origin == SEEK_END) {
        at += file.size;
    }
    if (at < 0 || at > static_cast<off_t>(file.size)) {
        r->_errno = EINVAL;
        return -1;
    }
    open.position = static_cast<std::uint32_t>(at);
    return at;
}

const devoptab_t g_devoptab = [] {
    devoptab_t device{};
    device.name = "sdmc";
    device.structSize = sizeof(Open);
    device.open_r = &open_file;
    device.close_r = &close_file;
    device.read_r = &read_file_op;
    device.seek_r = &seek_file;
    return device;
}();

Mutex g_lock = 0;

} // namespace

unsigned load(const std::size_t room) noexcept {
    if (g_data == nullptr) {
        // Memory of the process's heap set aside before the game sizes its
        // own; NX-FPS's triple buffering takes it too when that is on.
        if (SaltySDCore_ReserveMemory == nullptr || SaltySDCore_GetReservedMemory == nullptr) {
            return 0;
        }
        // The caches' part first, then the window's: one reservation, as
        // SaltyNX allows only one. Without room for both, the caches alone.
        const bool both = g_extra_wanted != 0 && SaltySDCore_ReserveMemory(room + g_extra_wanted);
        if (!both && !SaltySDCore_ReserveMemory(room)) {
            return 0;
        }
        std::size_t size = 0;
        g_data = reinterpret_cast<std::uint8_t*>(SaltySDCore_GetReservedMemory(&size));
        g_capacity = g_data != nullptr ? std::min(size, room) : 0;
        g_reserved = g_data != nullptr ? size : 0;
        start_log::line("leaven_nx: reserved %lu KiB (%lu KiB asked for the plugin's pool)\n",
            static_cast<unsigned long>(size >> 10), static_cast<unsigned long>(both ? g_extra_wanted >> 10 : 0U));
    }
    if (g_data == nullptr) {
        return 0;
    }
    const std::uint64_t start = armGetSystemTick();
    g_from_pack = cache_pack::load(core_card, cache_pack::console_places(), g_index, {g_data, g_capacity}).from_pack;
    g_milliseconds = static_cast<std::uint32_t>(armTicksToNs(armGetSystemTick() - start) / 1'000'000U);
    // What the caches left of their room (most of it, with one network
    // prepared) and the profile's part go to the plugin's pool together.
    const std::size_t end = (g_index.used + 0xFFFU) & ~std::size_t{0xFFF};
    if (g_reserved > end) {
        g_extra = g_data + end;
        g_extra_size = g_reserved - end;
        g_capacity = g_index.used;
    }
    return g_index.file_count;
}

std::size_t bytes() noexcept {
    return g_index.used;
}

bool from_pack() noexcept {
    return g_from_pack;
}

std::uint32_t milliseconds() noexcept {
    return g_milliseconds;
}

void set_extra(const std::size_t bytes) noexcept {
    g_extra_wanted = bytes;
}

void reserve_extra() noexcept {
    if (g_extra_wanted == 0 || g_data != nullptr || g_extra != nullptr || SaltySDCore_ReserveMemory == nullptr
        || SaltySDCore_GetReservedMemory == nullptr || !SaltySDCore_ReserveMemory(g_extra_wanted)) {
        return;
    }
    std::size_t size = 0;
    g_extra = reinterpret_cast<std::uint8_t*>(SaltySDCore_GetReservedMemory(&size));
    g_extra_size = g_extra != nullptr ? size : 0;
    start_log::line("leaven_nx: reserved %lu KiB for the plugin's pool\n", static_cast<unsigned long>(size >> 10));
}

void* take_extra(std::size_t& size) noexcept {
    size = g_extra_size;
    void* const extra = g_extra;
    g_extra = nullptr;
    g_extra_size = 0;
    return extra;
}

bool loaded() noexcept {
    return g_index.file_count != 0;
}

std::vector<std::string> directories(const char* const root) {
    std::vector<std::string> names;
    const char* const wanted = strip(root);
    const std::size_t length = std::strlen(wanted);
    for (std::size_t index = 0; index < g_index.folder_count; ++index) {
        const char* const dir = strip(g_index.folders[index].path);
        if (g_index.folders[index].files != 0 && std::strncmp(dir, wanted, length) == 0 && dir[length] == '/' && std::strchr(dir + length + 1, '/') == nullptr) {
            names.emplace_back(dir + length + 1);
        }
    }
    return names;
}

Scope::Scope() noexcept {
    mutexLock(&g_lock);
    ready_ = loaded() && AddDevice(&g_devoptab) >= 0;
}

Scope::~Scope() {
    if (ready_) {
        RemoveDevice("sdmc:");
    }
    mutexUnlock(&g_lock);
}

} // namespace lsfg::plugin::preload
