// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "preload.hpp"

#include <switch.h>

#include <saltysd_core.h>
#include <useful.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/iosupport.h>

#include <lsfg/common/policy.hpp>

// In SaltyNX's core (1.x and later) but not in the header the plugin builds
// against: weak, so an older core leaves them null.
extern "C" {
__attribute__((weak)) bool SaltySDCore_ReserveMemory(size_t size);
__attribute__((weak)) uintptr_t SaltySDCore_GetReservedMemory(size_t* size);
}

namespace lsfg::plugin::preload {
namespace {

constexpr std::size_t max_files = 640;
constexpr std::size_t max_path = 160;
constexpr std::size_t max_name = 96;
constexpr std::size_t max_dirs = 48;

// By its directory's place in g_dirs: the whole path of each took 100 KiB of
// the 1 MiB a plugin may load as.
struct File {
    char name[max_name];
    std::uint32_t directory;
    std::uint32_t offset;
    std::uint32_t size;
};

File g_files[max_files];
std::size_t g_file_count = 0;
char g_dirs[max_dirs][max_path];  // without the "sdmc:" prefix
std::size_t g_dir_count = 0;

std::uint8_t* g_data = nullptr;
std::size_t g_capacity = 0;
std::size_t g_used = 0;
std::size_t g_extra_wanted = 0;
std::uint8_t* g_extra = nullptr;
std::size_t g_extra_size = 0;
std::size_t g_reserved = 0;

const char* strip(const char* path) noexcept {
    const char* const colon = std::strchr(path, ':');
    return colon != nullptr ? colon + 1 : path;
}

// A file of the directory, whole, at the end of the data. False if it does
// not fit (nothing kept then).
bool read_file(const char* const directory, const char* const name) noexcept {
    if (g_file_count == max_files) {
        return false;
    }
    File& file = g_files[g_file_count];
    char full[max_path];
    const std::size_t length = std::strlen(name);
    if (length >= max_name
        || std::snprintf(full, sizeof(full), "%s/%s", directory, name) >= static_cast<int>(sizeof(full))) {
        return false;
    }
    FILE* const handle = SaltySDCore_fopen(full, "rb");
    if (handle == nullptr) {
        return false;
    }
    std::size_t size = 0;
    for (;;) {
        if (g_used + size == g_capacity) {
            SaltySDCore_fclose(handle);
            return false;
        }
        const std::size_t room = g_capacity - g_used - size;
        const std::size_t got = SaltySDCore_fread(g_data + g_used + size, 1, room < 0x10000 ? room : 0x10000, handle);
        if (got == 0) {
            break;
        }
        size += got;
    }
    SaltySDCore_fclose(handle);
    std::memcpy(file.name, name, length + 1);
    file.directory = static_cast<std::uint32_t>(g_dir_count);  // read_directory's next
    file.offset = static_cast<std::uint32_t>(g_used);
    file.size = static_cast<std::uint32_t>(size);
    // The caches share most modules (one network at every flow and in both
    // the shared and leaven_nx's folders: 51 different files of 200, 510
    // KiB of 1.9 MiB): a file read before with the same bytes is served from
    // there, and what it took goes back to the pool.
    for (std::size_t index = 0; index < g_file_count; ++index) {
        const File& before = g_files[index];
        if (before.size == size && std::memcmp(g_data + before.offset, g_data + g_used, size) == 0) {
            file.offset = before.offset;
            ++g_file_count;
            return true;
        }
    }
    g_used = (g_used + size + 15U) & ~std::size_t{15};
    if (g_used > g_capacity) {
        g_used = g_capacity;
    }
    ++g_file_count;
    return true;
}

[[nodiscard]] bool is_directory(const struct dirent* const entry) noexcept {
    if (entry->d_type == DT_DIR) {
        return true;
    }
    // SaltySD may not fill d_type: cache directories have no extension.
    return entry->d_type == DT_UNKNOWN && std::strchr(entry->d_name, '.') == nullptr;
}

// Every file of one cache directory, or none of them.
void read_directory(const char* const directory) noexcept {
    if (g_dir_count == max_dirs) {
        return;
    }
    DIR* const dir = SaltySDCore_opendir(directory);
    if (dir == nullptr) {
        return;
    }
    const std::size_t files_before = g_file_count;
    const std::size_t used_before = g_used;
    bool complete = true;
    bool manifest = false;
    while (const struct dirent* const entry = SaltySDCore_readdir(dir)) {
        if (entry->d_name[0] == '.' || is_directory(entry)) {
            continue;
        }
        if (!read_file(directory, entry->d_name)) {
            complete = false;
            break;
        }
        manifest = manifest || std::strcmp(entry->d_name, "manifest.bin") == 0;
    }
    SaltySDCore_closedir(dir);
    if (!complete || !manifest) {
        g_file_count = files_before;
        g_used = used_before;
        return;
    }
    std::snprintf(g_dirs[g_dir_count], max_path, "%s", strip(directory));
    ++g_dir_count;
}

// Each directory under root that holds a cache.
void read_root(const char* const root) noexcept {
    DIR* const dir = SaltySDCore_opendir(root);
    if (dir == nullptr) {
        return;
    }
    // The names first: one directory listing open at a time.
    char names[max_dirs][72];
    std::size_t count = 0;
    while (const struct dirent* const entry = SaltySDCore_readdir(dir)) {
        const std::size_t length = std::strlen(entry->d_name);
        if (entry->d_name[0] != '.' && is_directory(entry) && count < max_dirs && length < sizeof(names[0])) {
            std::memcpy(names[count++], entry->d_name, length + 1);
        }
    }
    SaltySDCore_closedir(dir);
    for (std::size_t index = 0; index < count; ++index) {
        char path[max_path];
        if (std::snprintf(path, sizeof(path), "%s/%s", root, names[index]) < static_cast<int>(sizeof(path))) {
            read_directory(path);
        }
    }
}

[[nodiscard]] const File* find(const char* const path) noexcept {
    const char* const wanted = strip(path);
    const char* const slash = std::strrchr(wanted, '/');
    if (slash == nullptr) {
        return nullptr;
    }
    const auto length = static_cast<std::size_t>(slash - wanted);
    for (std::size_t index = 0; index < g_file_count; ++index) {
        const File& file = g_files[index];
        const char* const directory = g_dirs[file.directory];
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
    *static_cast<Open*>(file_struct) = Open{static_cast<std::uint32_t>(file - g_files), 0};
    return 0;
}

int close_file(struct _reent*, void*) {
    return 0;
}

ssize_t read_file_op(struct _reent*, void* fd, char* ptr, size_t len) {
    Open& open = *static_cast<Open*>(fd);
    const File& file = g_files[open.file];
    const std::size_t left = file.size - open.position;
    const std::size_t count = len < left ? len : left;
    std::memcpy(ptr, g_data + file.offset + open.position, count);
    open.position += static_cast<std::uint32_t>(count);
    return static_cast<ssize_t>(count);
}

off_t seek_file(struct _reent* r, void* fd, off_t position, int origin) {
    Open& open = *static_cast<Open*>(fd);
    const File& file = g_files[open.file];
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
        SaltySDCore_printf("leaven_nx: reserved %lu KiB (%lu KiB asked for the plugin's pool)\n",
            static_cast<unsigned long>(size >> 10), static_cast<unsigned long>(both ? g_extra_wanted >> 10 : 0U));
    }
    if (g_data == nullptr) {
        return 0;
    }
    for (const bool performance : {false, true}) {
        const std::string_view mode = performance ? "/Performance" : "/Quality";
        for (const std::string_view root : {policy::shared_cache_root, policy::own_cache_root}) {
            char path[max_path];
            std::snprintf(path, sizeof(path), "%.*s%.*s", static_cast<int>(root.size()), root.data(),
                static_cast<int>(mode.size()), mode.data());
            read_directory(path);
        }
    }
    read_root("sdmc:/switch/leaven_nx/cache");
    read_root("sdmc:/switch/lsfg-nx/cache");
    // What the caches left of their room (most of it, with one network
    // prepared) and the profile's part go to the plugin's pool together.
    const std::size_t end = (g_used + 0xFFFU) & ~std::size_t{0xFFF};
    if (g_reserved > end) {
        g_extra = g_data + end;
        g_extra_size = g_reserved - end;
        g_capacity = g_used;
    }
    return static_cast<unsigned>(g_file_count);
}

std::size_t bytes() noexcept {
    return g_used;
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
    SaltySDCore_printf("leaven_nx: reserved %lu KiB for the plugin's pool\n", static_cast<unsigned long>(size >> 10));
}

void* take_extra(std::size_t& size) noexcept {
    size = g_extra_size;
    void* const extra = g_extra;
    g_extra = nullptr;
    g_extra_size = 0;
    return extra;
}

bool loaded() noexcept {
    return g_dir_count != 0;
}

std::vector<std::string> directories(const char* const root) {
    std::vector<std::string> names;
    const char* const wanted = strip(root);
    const std::size_t length = std::strlen(wanted);
    for (std::size_t index = 0; index < g_dir_count; ++index) {
        const char* const dir = g_dirs[index];
        if (std::strncmp(dir, wanted, length) == 0 && dir[length] == '/' && std::strchr(dir + length + 1, '/') == nullptr) {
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
