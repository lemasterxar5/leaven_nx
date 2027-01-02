// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "startup_heap.hpp"

#include "imports.hpp"
#include "runtime_log.hpp"
#include "start_log.hpp"

#include <switch.h>

#include <saltysd_core.h>
#include <saltysd_dynamic.h>

#include <atomic>
#include <cstdint>

namespace lsfg::plugin::startup_heap {
namespace {

using SetHeapSize = std::uint32_t (*)(std::size_t);
using AllocateBlock = std::uint32_t (*)(std::uintptr_t*, std::size_t);
using FreeBlock = void (*)(std::uintptr_t, std::size_t);
using HeapSize = std::size_t (*)();

// What the kernel's heap and the SDK's blocks are made of.
constexpr std::size_t unit = 2U << 20;
// Left unmapped however much is wanted.
constexpr std::size_t left_over = 512U << 10;

SetHeapSize g_set_heap_size{};
AllocateBlock g_allocate{};
FreeBlock g_free{};
HeapSize g_heap_size{};

std::size_t g_want{};
std::uintptr_t g_held{};
std::size_t g_held_size{};
// The plugin uses its block: it stays where it is.
bool g_taken{};
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;

struct Lock {
    Lock() noexcept {
        while (g_lock.test_and_set(std::memory_order_acquire)) {
            svcSleepThread(100'000);
        }
    }
    ~Lock() {
        g_lock.clear(std::memory_order_release);
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

[[nodiscard]] unsigned kib(const std::size_t bytes) noexcept {
    return static_cast<unsigned>(bytes >> 10U);
}

void let_go() noexcept {
    if (g_held != 0) {
        g_free(g_held, g_held_size);
        g_held = 0;
        g_held_size = 0;
    }
}

// The largest block there is, up to what is wanted.
void hold() noexcept {
    for (std::size_t size = g_want; size >= unit; size -= unit) {
        std::uintptr_t address = 0;
        if (g_allocate(&address, size) == 0 && address != 0) {
            g_held = address;
            g_held_size = size;
            return;
        }
    }
}

// How much larger than size the heap can be.
[[nodiscard]] std::size_t spare(const std::size_t size) noexcept {
    u64 total = 0;
    u64 used = 0;
    if (R_FAILED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0))
        || R_FAILED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))
        || total < used + size + left_over) {
        return 0;
    }
    const std::size_t left = (total - used - size - left_over) & ~(unit - 1U);
    return left < g_want ? left : g_want;
}

std::uint32_t on_set_heap_size(const std::size_t size) {
    const Lock lock;
    if (g_taken || size == 0) {
        return g_set_heap_size(size);
    }
    let_go();
    std::size_t more = spare(size);
    std::uint32_t result = g_set_heap_size(size + more);
    while (result != 0 && more != 0) {
        more -= unit;
        result = g_set_heap_size(size + more);
    }
    if (result == 0) {
        hold();
    }
    runtime_log::line("leaven_nx: the game's heap: %u KiB asked for, %u more made, result 0x%x, %u held", kib(size),
        kib(more), static_cast<unsigned>(result), kib(g_held_size));
    return result;
}

std::uint32_t on_allocate(std::uintptr_t* const address, const std::size_t size) {
    const Lock lock;
    if (g_taken) {
        return g_allocate(address, size);
    }
    let_go();
    const std::uint32_t result = g_allocate(address, size);
    hold();
    runtime_log::line("leaven_nx: the game takes a block of %u KiB, result 0x%x, %u held", kib(size),
        static_cast<unsigned>(result), kib(g_held_size));
    return result;
}

// For a game that sizes its own heaps from it: without what the plugin holds.
std::size_t on_heap_size() {
    const Lock lock;
    const std::size_t size = g_heap_size();
    runtime_log::line("leaven_nx: the game reads its heap's size: %u KiB, %u held", kib(size), kib(g_held_size));
    return size > g_held_size ? size - g_held_size : size;
}

[[nodiscard]] bool hook(const char* const symbol, void* const original, void* const replacement) noexcept {
    const imports::Sites sites = imports::find(symbol);
    const bool done = original != nullptr && imports::replace(sites, original, replacement);
    start_log::line("leaven_nx: %s: %u import sites, %s\n", symbol, static_cast<unsigned>(sites.count),
        done ? "watched" : "not watched");
    return done;
}

constexpr const char* set_name = "_ZN2nn2os17SetMemoryHeapSizeEm";
constexpr const char* allocate_name = "_ZN2nn2os19AllocateMemoryBlockEPmm";

} // namespace

bool possible() noexcept {
    return !imports::find(set_name).empty() && !imports::find(allocate_name).empty();
}

bool arm(const std::size_t want) noexcept {
    constexpr const char* free_name = "_ZN2nn2os15FreeMemoryBlockEmm";
    constexpr const char* size_name = "_ZN2nn2os17GetMemoryHeapSizeEv";
    g_set_heap_size = reinterpret_cast<SetHeapSize>(SaltySDCore_FindSymbolBuiltin(set_name));
    g_allocate = reinterpret_cast<AllocateBlock>(SaltySDCore_FindSymbolBuiltin(allocate_name));
    g_free = reinterpret_cast<FreeBlock>(SaltySDCore_FindSymbolBuiltin(free_name));
    g_heap_size = reinterpret_cast<HeapSize>(SaltySDCore_FindSymbolBuiltin(size_name));
    g_want = want & ~(unit - 1U);
    if (g_set_heap_size == nullptr || g_allocate == nullptr || g_free == nullptr || g_want == 0) {
        return false;
    }
    // The blocks first: a block is only held once the heap's size went
    // through here, so without that one nothing changes for the game.
    if (!hook(allocate_name, reinterpret_cast<void*>(g_allocate), reinterpret_cast<void*>(&on_allocate))) {
        return false;
    }
    if (!hook(set_name, reinterpret_cast<void*>(g_set_heap_size), reinterpret_cast<void*>(&on_set_heap_size))) {
        g_taken = true;
        return false;
    }
    static_cast<void>(hook(size_name, reinterpret_cast<void*>(g_heap_size), reinterpret_cast<void*>(&on_heap_size)));
    return true;
}

void* take(std::size_t& size) noexcept {
    size = 0;
    if (g_want == 0) {
        return nullptr;
    }
    const Lock lock;
    if (g_taken) {
        return nullptr;
    }
    g_taken = true;
    size = g_held_size;
    return reinterpret_cast<void*>(g_held);
}

} // namespace lsfg::plugin::startup_heap
