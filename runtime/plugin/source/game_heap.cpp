// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The plugin's allocations go to the game's own allocator once it is
// resolved. lsfg-nx kept a fixed 4 KiB arena so the plugin could not perturb
// the game's heap; generation needs the shader cache (around a megabyte), the
// chain's tables and deko3d's objects, which only the game's allocator can
// supply without reserving that memory in every title. The plugin's main
// runs before the game has set up its heap, so until enable() (the deferred
// install point, once the game runs) newlib's own malloc on the arena serves
// as before.

#include "game_heap.hpp"

#include <saltysd_core.h>
#include <saltysd_dynamic.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <reent.h>

extern "C" {
void* __real__malloc_r(struct _reent* r, size_t size);
void __real__free_r(struct _reent* r, void* pointer);
void* __real__realloc_r(struct _reent* r, void* pointer, size_t size);
void* __real__calloc_r(struct _reent* r, size_t count, size_t size);
void* __real__memalign_r(struct _reent* r, size_t alignment, size_t size);
}

namespace lsfg::plugin::game_heap {
namespace {

using Malloc = void* (*)(std::size_t);
using Free = void (*)(void*);
using Realloc = void* (*)(void*, std::size_t);
using AlignedAlloc = void* (*)(std::size_t, std::size_t);

Malloc g_malloc{};
Free g_free{};
Realloc g_realloc{};
AlignedAlloc g_aligned{};
std::atomic<bool> g_ready{false};

// What the arena handed out before the game's allocator took over: freeing
// or growing one of those must go back to newlib.
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;

[[nodiscard]] bool from_arena(const void* const pointer) noexcept {
    const auto* const p = static_cast<const char*>(pointer);
    return p >= fake_heap_start && p < fake_heap_end;
}

} // namespace

bool resolve() noexcept {
    g_malloc = reinterpret_cast<Malloc>(SaltySDCore_FindSymbol("malloc"));
    g_free = reinterpret_cast<Free>(SaltySDCore_FindSymbol("free"));
    g_realloc = reinterpret_cast<Realloc>(SaltySDCore_FindSymbol("realloc"));
    g_aligned = reinterpret_cast<AlignedAlloc>(SaltySDCore_FindSymbol("aligned_alloc"));
    return g_malloc != nullptr && g_free != nullptr && g_realloc != nullptr && g_aligned != nullptr;
}

void enable() noexcept {
    if (g_malloc != nullptr && g_free != nullptr && g_realloc != nullptr && g_aligned != nullptr) {
        g_ready.store(true, std::memory_order_release);
    }
}

bool ready() noexcept {
    return g_ready.load(std::memory_order_acquire);
}

} // namespace lsfg::plugin::game_heap

namespace heap = lsfg::plugin::game_heap;

extern "C" {

void* __wrap__malloc_r(struct _reent* r, const size_t size) {
    if (!heap::ready()) {
        return __real__malloc_r(r, size);
    }
    return heap::g_malloc(size);
}

void __wrap__free_r(struct _reent* r, void* const pointer) {
    if (pointer == nullptr) {
        return;
    }
    if (!heap::ready() || heap::from_arena(pointer)) {
        __real__free_r(r, pointer);
        return;
    }
    heap::g_free(pointer);
}

void* __wrap__realloc_r(struct _reent* r, void* const pointer, const size_t size) {
    if (!heap::ready() || (pointer != nullptr && heap::from_arena(pointer))) {
        return __real__realloc_r(r, pointer, size);
    }
    return heap::g_realloc(pointer, size);
}

void* __wrap__calloc_r(struct _reent* r, const size_t count, const size_t size) {
    if (!heap::ready()) {
        return __real__calloc_r(r, count, size);
    }
    if (size != 0 && count > SIZE_MAX / size) {
        return nullptr;
    }
    void* const memory = heap::g_malloc(count * size);
    if (memory != nullptr) {
        __builtin_memset(memory, 0, count * size);
    }
    return memory;
}

void* __wrap__memalign_r(struct _reent* r, const size_t alignment, const size_t size) {
    if (!heap::ready()) {
        return __real__memalign_r(r, alignment, size);
    }
    // aligned_alloc wants a size that is a multiple of the alignment.
    const size_t rounded = (size + alignment - 1) & ~(alignment - 1);
    return heap::g_aligned(alignment, rounded);
}

} // extern "C"
