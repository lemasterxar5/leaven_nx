// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The plugin's allocations come from memory the game's allocator gives up.
// lsfg-nx kept a fixed 4 KiB arena so the plugin could not perturb the game's
// heap; generation needs the shader cache (around a megabyte), the chain's
// tables and deko3d's objects, which only the game's allocator can supply
// without reserving that memory in every title.
//
// The game's allocator (nn::mem::StandardAllocator) only works on the SDK's
// own threads: called from the plugin's libnx threads (the presenter's
// worker, deko3d's device on it) it aborts in its thread cache. So the
// plugin never hands it its own allocations: it takes chunks of the game's
// memory, only on the game's threads, and serves every allocation, on any
// thread, from them with a small allocator of its own under a spinlock. A
// libnx thread can only use what is there; the game's threads grow it, and
// reserve() lets the present thread grow it ahead of a build.
//
// The plugin's main runs before the game has set up its heap, so until
// enable() (the game's first NVN call) newlib's own malloc on the 4 KiB arena
// serves as before.

#include "game_heap.hpp"

#include "symbols.hpp"

#include <lsfg/common/policy.hpp>
#include <lsfg/common/protocol.hpp>

#include "startup_heap.hpp"

#include <saltysd_core.h>
#include <saltysd_dynamic.h>
#include <switch.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <reent.h>
#include <span>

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
using AlignedAlloc = void* (*)(std::size_t, std::size_t);

Malloc g_malloc{};
Free g_free{};
AlignedAlloc g_aligned{};
std::atomic<bool> g_ready{false};
// The game's aligned_alloc ends the game when it has nothing to give.
bool g_aligned_aborts{};
// It is the game's own, not nnSdk's.
bool g_aligned_own{};
// The profile's ask_game: it is asked with memory set aside too.
bool g_ask_game{};

// nn::os's virtual address memory: a region of addresses from the SDK, which
// then puts none of the game's there, and pages the kernel maps into it out
// of what the process has left. Like the game's allocator, only on the SDK's
// own threads (its lock is of theirs), and only in a game whose npdm declares
// system resource: in the others the SDK keeps no regions to give one from.
using AllocateRegion = std::uint32_t (*)(std::uintptr_t*, std::size_t);
using FreeRegion = void (*)(std::uintptr_t);

AllocateRegion g_allocate_region{};
FreeRegion g_free_region{};
// What the profile allows of it (0: none of it is used), and what is out.
std::size_t g_mapped_most{};
std::size_t g_mapped_bytes{};
std::uint32_t g_mapped_refused{};
// The memory comes out of the game's heap as it sets it up (startup_heap).
bool g_startup{};
std::size_t g_startup_want{};

// Pokemon Sword's aligned_alloc, its own in main.nss, asserts when it cannot
// give what is asked (OnAssertionFailure from aligned_alloc+0x38, under
// virtual_window's textures, testers' report): there a request too large, or
// the game_margin probe, ends the game. nnSdk's returns nullptr. A game's own
// aligned_alloc that calls nn::diag's assert or abort close to its start is
// taken for one that ends the game.
constexpr std::size_t aborts_window = 32;  // instructions
constexpr std::array<const char*, 6> abort_symbols{
    "_ZN2nn4diag6detail18OnAssertionFailureENS0_13AssertionTypeEPKcS4_S4_iS4_z",
    "_ZN2nn4diag6detail18OnAssertionFailureEPKcS3_S3_iS3_z",
    "_ZN2nn4diag6detail9AbortImplERKNS0_14MetaLogContextEPKNS_6ResultEPKcz",
    "_ZN2nn4diag6detail5AbortEPKNS_6ResultE",
    "_ZN2nn4diag6detail9AbortImplEPKcS3_S3_iPKNS_6ResultES3_z",
    "abort",
};

[[nodiscard]] bool aborts_when_empty(const std::uintptr_t aligned) noexcept {
    std::array<std::uintptr_t, abort_symbols.size()> targets{};
    for (std::size_t index = 0; index < abort_symbols.size(); ++index) {
        targets[index] = reinterpret_cast<std::uintptr_t>(symbols::function(abort_symbols[index]));
    }
    return symbols::calls_any(aligned, aborts_window, targets.data(), abort_symbols.data(), targets.size());
}

// What the arena handed out before the pool took over: freeing or growing
// one of those must go back to newlib.
extern "C" char* fake_heap_start;
extern "C" char* fake_heap_end;

[[nodiscard]] bool from_arena(const void* const pointer) noexcept {
    const auto* const p = static_cast<const char*>(pointer);
    return p >= fake_heap_start && p < fake_heap_end;
}

// libnx marks its threads' TLS (ThreadVars at 0x1e0); the SDK's do not.
[[nodiscard]] bool on_sdk_thread() noexcept {
    const auto* const vars = reinterpret_cast<const std::uint32_t*>(static_cast<std::byte*>(armGetTls()) + 0x1e0);
    return *vars != 0x21545624U;
}

// ---- the pool --------------------------------------------------------------

constexpr std::size_t granule = 16;
// Grown by at least this from the game's allocator: 8 MiB took up to 6 MiB
// more of a game's memory than the plugin asked for; 2 MiB chunks (more of
// them allowed) take what is asked within 2 MiB.
constexpr std::size_t min_chunk = 2U << 20;
constexpr std::size_t max_chunks = 128;
// What the game keeps free of its own heap whenever the plugin grows: a
// chunk that would leave it less goes back at once. With none kept, a
// window's textures in Sifu (no memory set aside) took its heap to the last
// byte, its sound engine could not start and the game crashed; and what
// the attempts took stayed with the plugin. What the plugin cannot have
// within this, the memory set aside (reserve_mb) gives, and the overlay's
// "Plugin asks for" says how much.
constexpr std::size_t game_margin = 16U << 20;
// The same when what is asked for only makes things better (reserve_spare).
constexpr std::size_t spare_margin = 24U << 20;
// The same with the overlay's memory bar: the player says how much the plugin
// may take, and with game_margin kept as well most of the bar did nothing
// (Sonic Frontiers gives 15 MiB with it). Never to the last byte.
constexpr std::size_t bar_margin = 4U << 20;
constexpr std::uint64_t used_magic = 0x6c73666775736564ULL;

// A block: its header, then what it serves. Free blocks link in address order.
struct Block {
    std::size_t size;  // whole block, header included, multiple of granule
    Block* next;       // free blocks only
};
static_assert(sizeof(Block) == granule);

// Before every pointer handed out: its block.
struct Back {
    Block* block;
    std::uint64_t magic;
};
static_assert(sizeof(Back) == granule);

std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
Block* g_free_list{};
std::size_t g_chunks{};
std::size_t g_free_bytes{};
std::size_t g_total_bytes{};
// The memory bar, 0 for none, and why the pool could not grow last.
std::size_t g_limit{};
std::uint32_t g_refused{};

// The chunks the game's allocator gave, for trim() to give back.
struct GameChunk {
    std::byte* base;
    std::size_t size;
};
std::array<GameChunk, max_chunks> g_from_game{};
std::size_t g_from_game_count{};

[[nodiscard]] std::size_t kept_for_game() noexcept {
    // An allocator that serves a game with a heap of a fixed size is small.
    return g_limit != 0 && !g_startup ? bar_margin : game_margin;
}

struct Lock {
    Lock() noexcept {
        for (std::uint32_t spin = 0; g_lock.test_and_set(std::memory_order_acquire); ++spin) {
            // A lower priority holder on this core needs the core back.
            svcSleepThread(spin < 64 ? 0 : 100'000);
        }
    }
    ~Lock() {
        g_lock.clear(std::memory_order_release);
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

[[nodiscard]] constexpr std::size_t round_up(const std::size_t value, const std::size_t to) noexcept {
    return (value + to - 1) & ~(to - 1);
}

// Into the free list in address order, merged with its neighbours. Locked.
void insert_free(Block* const block) noexcept {
    g_free_bytes += block->size;
    Block* previous = nullptr;
    Block* current = g_free_list;
    while (current != nullptr && current < block) {
        previous = current;
        current = current->next;
    }
    block->next = current;
    if (current != nullptr && reinterpret_cast<std::byte*>(block) + block->size == reinterpret_cast<std::byte*>(current)) {
        block->size += current->size;
        block->next = current->next;
    }
    if (previous != nullptr) {
        previous->next = block;
        if (reinterpret_cast<std::byte*>(previous) + previous->size == reinterpret_cast<std::byte*>(block)) {
            previous->size += block->size;
            previous->next = block->next;
        }
    } else {
        g_free_list = block;
    }
}

// What the process has left to map, as the kernel counts it.
[[nodiscard]] std::size_t left_to_map() noexcept {
    u64 total = 0;
    u64 used = 0;
    if (R_FAILED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0))
        || R_FAILED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0))) {
        return 0;
    }
    return total > used ? static_cast<std::size_t>(total - used) : 0U;
}

// Whether the SDK keeps regions in this game, asked of the kernel as its own
// IsVirtualAddressMemoryEnabled does.
[[nodiscard]] bool keeps_regions() noexcept {
    u64 resource = 0;
    return R_SUCCEEDED(svcGetInfo(&resource, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0))
        && resource != 0;
}

// Pages mapped while the game runs into the pool, for a profile that takes
// its memory then (map_while_running). Locked, on an SDK thread.
[[nodiscard]] bool add_mapped(const std::size_t at_least, const std::size_t left_to_game) noexcept {
    if (g_mapped_most == 0) {
        return false;
    }
    if (!keeps_regions()) {
        g_mapped_refused = protocol::mapped_unavailable;
        return false;
    }
    // With the memory bar, its amount and not the profile's; the game is left
    // as much as without it, as it maps all it plays with out of the same.
    const std::size_t others = g_total_bytes - g_mapped_bytes;
    const std::size_t most = g_limit == 0 ? g_mapped_most : g_limit > others ? g_limit - others : 0U;
    const std::size_t left = left_to_game > game_margin ? left_to_game : game_margin;
    const std::size_t size = policy::mapped_chunk(at_least, most, g_mapped_bytes, left_to_map(), left);
    if (size == 0) {
        g_mapped_refused = most < g_mapped_bytes || at_least > most - g_mapped_bytes ? protocol::mapped_over_amount
                                                                                     : protocol::mapped_game_keeps;
        return false;
    }
    std::uintptr_t address = 0;
    std::uint32_t result = g_allocate_region(&address, size);
    if (result == 0) {
        result = svcMapPhysicalMemory(reinterpret_cast<void*>(address), size);
        if (result != 0 && g_free_region != nullptr) {
            g_free_region(address);
        }
    }
    if (result != 0) {
        g_mapped_refused = result;
        return false;
    }
    g_mapped_bytes += size;
    ++g_chunks;
    g_total_bytes += size;
    auto* const block = reinterpret_cast<Block*>(address);
    block->size = size;
    block->next = nullptr;
    insert_free(block);
    return true;
}

// A chunk of the game's memory into the pool: on an SDK thread only, and
// never from an aligned_alloc that ends the game instead of failing. Locked.
[[nodiscard]] bool add_chunk(
    const std::size_t at_least, const std::size_t left_to_game = kept_for_game()) noexcept {
    if (g_chunks == max_chunks || !on_sdk_thread()) {
        return false;
    }
    std::size_t room = SIZE_MAX;
    if (g_limit != 0) {
        room = (g_limit > g_total_bytes ? g_limit - g_total_bytes : 0U) & ~std::size_t{0xFFF};
        if (round_up(at_least, 0x1000) > room) {
            g_refused = protocol::memory_over_bar;
            return false;
        }
    }
    if (add_mapped(at_least, left_to_game)) {
        return true;
    }
    if (g_aligned == nullptr || g_aligned_aborts) {
        g_refused = protocol::memory_not_asked;
        return false;
    }
    std::size_t size = round_up(at_least > min_chunk ? at_least : min_chunk, 0x1000);
    size = size < room ? size : room;
    void* memory = nullptr;
    // Less when the game has not that much to spare, down to what is needed,
    // and only while the game keeps left_to_game besides.
    while (memory == nullptr) {
        memory = g_aligned(0x1000, size);
        if (memory != nullptr) {
            void* const margin = g_aligned(0x1000, left_to_game);
            if (margin != nullptr) {
                g_free(margin);
            } else {
                g_free(memory);
                memory = nullptr;
            }
        }
        if (memory != nullptr || size <= round_up(at_least, 0x1000)) {
            break;
        }
        size = round_up(size / 2 > at_least ? size / 2 : at_least, 0x1000);
    }
    if (memory == nullptr) {
        g_refused = protocol::memory_game_keeps;
        return false;
    }
    ++g_chunks;
    g_total_bytes += size;
    g_from_game[g_from_game_count++] = GameChunk{static_cast<std::byte*>(memory), size};
    auto* const block = static_cast<Block*>(memory);
    block->size = size;
    block->next = nullptr;
    insert_free(block);
    return true;
}

// What a block takes: header, back pointer, the bytes, and room to align them.
[[nodiscard]] constexpr std::size_t block_bytes(const std::size_t size, const std::size_t alignment) noexcept {
    return sizeof(Block) + sizeof(Back) + round_up(size == 0 ? 1 : size, granule) + (alignment > granule ? alignment : 0);
}

[[nodiscard]] void* take(const std::size_t size, std::size_t alignment, const bool grow = true) noexcept {
    if (alignment < granule) {
        alignment = granule;
    }
    const std::size_t need = block_bytes(size, alignment);
    const Lock lock;
    for (int attempt = 0; attempt < 2; ++attempt) {
        Block* previous = nullptr;
        Block* found = nullptr;
        for (Block *before = nullptr, *block = g_free_list; block != nullptr; before = block, block = block->next) {
            if (block->size >= need && (found == nullptr || block->size < found->size)) {
                found = block;
                previous = before;
                // The first that serves. With the memory bar the tightest:
                // little is left over then, and the small blocks taken out of
                // the largest one left the generator's images no room.
                if (g_limit == 0) {
                    break;
                }
            }
        }
        if (Block* const block = found; block != nullptr) {
            // Off the list; what is left past need goes back to it.
            Block* const rest_next = block->next;
            if (previous != nullptr) {
                previous->next = rest_next;
            } else {
                g_free_list = rest_next;
            }
            g_free_bytes -= block->size;
            if (block->size - need >= 4 * granule) {
                auto* const rest = reinterpret_cast<Block*>(reinterpret_cast<std::byte*>(block) + need);
                rest->size = block->size - need;
                rest->next = nullptr;
                block->size = need;
                insert_free(rest);
            }
            const auto base = reinterpret_cast<std::uintptr_t>(block) + sizeof(Block) + sizeof(Back);
            const std::uintptr_t user = round_up(base, alignment);
            auto* const back = reinterpret_cast<Back*>(user - sizeof(Back));
            back->block = block;
            back->magic = used_magic;
            return reinterpret_cast<void*>(user);
        }
        if (!grow || (attempt == 0 && !add_chunk(need + sizeof(Block)))) {
            break;
        }
    }
    return nullptr;
}

[[nodiscard]] Back* back_of(void* const pointer) noexcept {
    auto* const back = reinterpret_cast<Back*>(static_cast<std::byte*>(pointer) - sizeof(Back));
    return back->magic == used_magic ? back : nullptr;
}

void give(void* const pointer) noexcept {
    Back* const back = back_of(pointer);
    if (back == nullptr) {
        return;
    }
    back->magic = 0;
    const Lock lock;
    insert_free(back->block);
}

// The largest free block, counting the one behind `reused` as free too, with
// its free neighbours. Locked.
[[nodiscard]] std::size_t largest_free(void* const reused) noexcept {
    Back* const back = reused != nullptr ? back_of(reused) : nullptr;
    const Block* const own = back != nullptr ? back->block : nullptr;
    std::size_t merged = own != nullptr ? own->size : 0;
    std::size_t largest = 0;
    const auto end = [](const Block* const block) noexcept {
        return reinterpret_cast<const std::byte*>(block) + block->size;
    };
    for (const Block* block = g_free_list; block != nullptr; block = block->next) {
        largest = block->size > largest ? block->size : largest;
        if (own != nullptr
            && (end(block) == reinterpret_cast<const std::byte*>(own)
                || end(own) == reinterpret_cast<const std::byte*>(block))) {
            merged += block->size;
        }
    }
    return merged > largest ? merged : largest;
}

// A chunk whose every byte is free, out of the free list; what the block it was
// merged into has before and after it stays there. False when some of it is
// in use. Locked.
[[nodiscard]] bool cut_out(const GameChunk& chunk) noexcept {
    Block* previous = nullptr;
    for (Block* block = g_free_list; block != nullptr; previous = block, block = block->next) {
        auto* const begin = reinterpret_cast<std::byte*>(block);
        std::byte* const end = begin + block->size;
        std::byte* const chunk_end = chunk.base + chunk.size;
        if (begin > chunk.base) {
            return false;
        }
        if (end < chunk_end) {
            continue;
        }
        if (previous != nullptr) {
            previous->next = block->next;
        } else {
            g_free_list = block->next;
        }
        g_free_bytes -= block->size;
        const auto put_back = [](std::byte* const at, const std::size_t size) noexcept {
            if (size == 0) {
                return;
            }
            auto* const rest = reinterpret_cast<Block*>(at);
            rest->size = size;
            rest->next = nullptr;
            insert_free(rest);
        };
        const auto before = static_cast<std::size_t>(chunk.base - begin);
        const auto after = static_cast<std::size_t>(end - chunk_end);
        put_back(begin, before);
        put_back(chunk_end, after);
        return true;
    }
    return false;
}

[[nodiscard]] std::size_t usable(void* const pointer) noexcept {
    Back* const back = back_of(pointer);
    if (back == nullptr) {
        return 0;
    }
    return static_cast<std::size_t>(
        reinterpret_cast<std::byte*>(back->block) + back->block->size - static_cast<std::byte*>(pointer));
}

} // namespace

bool resolve() noexcept {
    g_malloc = reinterpret_cast<Malloc>(symbols::function("malloc"));
    g_free = reinterpret_cast<Free>(symbols::function("free"));
    g_aligned = reinterpret_cast<AlignedAlloc>(symbols::function("aligned_alloc"));
    g_aligned_own = g_aligned != nullptr && !symbols::in_module(reinterpret_cast<std::uintptr_t>(g_aligned), "nnSdk");
    g_aligned_aborts = g_aligned_own && aborts_when_empty(reinterpret_cast<std::uintptr_t>(g_aligned));
    return g_malloc != nullptr && g_free != nullptr && g_aligned != nullptr;
}

bool only_set_aside() noexcept {
    return g_aligned_aborts;
}

void enable() noexcept {
    if (g_aligned != nullptr) {
        g_ready.store(true, std::memory_order_release);
    }
}

bool ready() noexcept {
    return g_ready.load(std::memory_order_acquire);
}

bool reserve(const std::size_t bytes) noexcept {
    if (!ready()) {
        return false;
    }
    const Lock lock;
    if (g_free_bytes >= bytes) {
        return true;
    }
    return add_chunk(bytes - g_free_bytes);
}

void set_limit(const std::size_t most) noexcept {
    const Lock lock;
    g_limit = most;
}

std::size_t limit() noexcept {
    return g_limit;
}

std::size_t usable_bytes() noexcept {
    const Lock lock;
    if (g_limit == 0) {
        return g_free_bytes;
    }
    const std::size_t used = g_total_bytes - g_free_bytes;
    const std::size_t room = g_limit > used ? g_limit - used : 0U;
    return room < g_free_bytes ? room : g_free_bytes;
}

std::uint32_t refused() noexcept {
    return g_refused;
}

bool prepare(const std::span<const std::size_t> pieces, const bool grow_pool) noexcept {
    if (!ready() || pieces.size() > max_pieces) {
        return false;
    }
    std::array<void*, max_pieces> held{};
    // Each in turn, as the build will take them: what did not fit, in bytes.
    const auto hold = [&](const bool grow) noexcept {
        std::size_t lacking = 0;
        for (std::size_t index = 0; index < pieces.size(); ++index) {
            held[index] = take(pieces[index], granule, grow);
            if (held[index] == nullptr) {
                lacking += block_bytes(pieces[index], granule) + sizeof(Block);
                if (grow) {
                    break;
                }
            }
        }
        return lacking;
    };
    const auto let_go = [&]() noexcept {
        for (void*& piece : held) {
            if (piece != nullptr) {
                give(piece);
                piece = nullptr;
            }
        }
    };
    const std::size_t lacking = hold(false);
    let_go();
    if (lacking == 0 || !grow_pool) {
        return lacking == 0;
    }
    {
        const Lock lock;
        static_cast<void>(add_chunk(lacking));
    }
    const bool fits = hold(true) == 0;
    let_go();
    return fits;
}

void trim() noexcept {
    if (g_free == nullptr || !on_sdk_thread()) {
        return;
    }
    const Lock lock;
    for (std::size_t index = 0; index < g_from_game_count;) {
        const GameChunk chunk = g_from_game[index];
        if (!cut_out(chunk)) {
            ++index;
            continue;
        }
        g_from_game[index] = g_from_game[--g_from_game_count];
        --g_chunks;
        g_total_bytes -= chunk.size;
        g_free(chunk.base);
    }
}

bool reserve_spare(const std::size_t bytes, const std::size_t block, void* const reused) noexcept {
    if (!ready()) {
        return false;
    }
    const Lock lock;
    const std::size_t missing = g_free_bytes >= bytes ? 0 : bytes - g_free_bytes;
    if (largest_free(reused) >= block) {
        return missing == 0 || add_chunk(missing, spare_margin);
    }
    // Some of the build's smaller parts may land in the new chunk first.
    const std::size_t whole = block + (4U << 20);
    return add_chunk(missing > whole ? missing : whole, spare_margin);
}

std::size_t pool_bytes() noexcept {
    return g_total_bytes;
}

std::size_t free_bytes() noexcept {
    const Lock lock;
    return g_free_bytes;
}

void donate(void* const memory, const std::size_t size, const bool set_aside) noexcept {
    if (memory == nullptr || size < 0x1000 || reinterpret_cast<std::uintptr_t>(memory) % granule != 0) {
        return;
    }
    const Lock lock;
    if (g_chunks == max_chunks) {
        return;
    }
    // With memory set aside, a game's own allocator is not asked for more,
    // seen to abort or not: Pokemon Sword's was missed twice, and ended the
    // game when the generator went to 900 lines. Not for what the shader
    // caches left of their 4 MiB, which comes here in every game: with those
    // 3 MiB for all its memory, one with an allocator of its own and no
    // reserve_mb would never generate. Nor where the profile says the game's
    // was seen to refuse and go on (ask_game).
    g_aligned_aborts = g_aligned_aborts || (set_aside && g_aligned_own && !g_ask_game);
    ++g_chunks;
    g_total_bytes += size & ~(granule - 1);
    auto* const block = static_cast<Block*>(memory);
    block->size = size & ~(granule - 1);
    block->next = nullptr;
    insert_free(block);
}

void ask_game() noexcept {
    g_ask_game = true;
}

bool asks_game() noexcept {
    return g_ask_game;
}

bool can_map_while_running() noexcept {
    return symbols::function("_ZN2nn2os21AllocateAddressRegionEPmm") != nullptr && keeps_regions();
}

bool map_while_running(const std::size_t most) noexcept {
    // As with memory set aside (donate): an allocator of the game's own is
    // not asked for more, though nothing can be mapped.
    g_aligned_aborts = g_aligned_aborts || (g_aligned_own && !g_ask_game);
    if (!can_map_while_running()) {
        g_startup = startup_heap::arm(most);
        g_startup_want = most;
        return g_startup;
    }
    g_allocate_region
        = reinterpret_cast<AllocateRegion>(symbols::function("_ZN2nn2os21AllocateAddressRegionEPmm"));
    g_free_region = reinterpret_cast<FreeRegion>(symbols::function("_ZN2nn2os17FreeAddressRegionEm"));
    g_mapped_most = most;
    return true;
}

void take_startup_block() noexcept {
    if (!g_startup) {
        return;
    }
    std::size_t size = 0;
    void* const memory = startup_heap::take(size);
    if (memory != nullptr) {
        donate(memory, size, false);
        const Lock lock;
        g_mapped_bytes += size;
    }
    // Less than the profile's amount: the game's own heaps took the rest.
    if (size < g_startup_want) {
        g_mapped_refused = protocol::mapped_game_keeps;
    }
}

bool takes_startup_block() noexcept {
    return g_startup;
}

bool maps_while_running() noexcept {
    return g_mapped_most != 0;
}

Mapped mapped() noexcept {
    Mapped out;
    out.left = left_to_map();
    const Lock lock;
    out.bytes = g_mapped_bytes;
    out.refused = g_mapped_refused;
    return out;
}

} // namespace lsfg::plugin::game_heap

namespace heap = lsfg::plugin::game_heap;

extern "C" {

void* __wrap__malloc_r(struct _reent* r, const size_t size) {
    if (!heap::ready()) {
        return __real__malloc_r(r, size);
    }
    return heap::take(size, heap::granule);
}

void __wrap__free_r(struct _reent* r, void* const pointer) {
    if (pointer == nullptr) {
        return;
    }
    if (heap::from_arena(pointer)) {
        __real__free_r(r, pointer);
        return;
    }
    heap::give(pointer);
}

void* __wrap__realloc_r(struct _reent* r, void* const pointer, const size_t size) {
    if (!heap::ready() || (pointer != nullptr && heap::from_arena(pointer))) {
        if (pointer == nullptr || !heap::ready()) {
            return __real__realloc_r(r, pointer, size);
        }
        // Out of the arena into the pool.
        void* const moved = heap::take(size, heap::granule);
        if (moved != nullptr) {
            std::memcpy(moved, pointer, size);
            __real__free_r(r, pointer);
        }
        return moved;
    }
    if (pointer == nullptr) {
        return heap::take(size, heap::granule);
    }
    const std::size_t have = heap::usable(pointer);
    if (have >= size) {
        return pointer;
    }
    void* const moved = heap::take(size, heap::granule);
    if (moved != nullptr) {
        std::memcpy(moved, pointer, have);
        heap::give(pointer);
    }
    return moved;
}

void* __wrap__calloc_r(struct _reent* r, const size_t count, const size_t size) {
    if (!heap::ready()) {
        return __real__calloc_r(r, count, size);
    }
    if (size != 0 && count > SIZE_MAX / size) {
        return nullptr;
    }
    void* const memory = heap::take(count * size, heap::granule);
    if (memory != nullptr) {
        __builtin_memset(memory, 0, count * size);
    }
    return memory;
}

void* __wrap__memalign_r(struct _reent* r, const size_t alignment, const size_t size) {
    if (!heap::ready()) {
        return __real__memalign_r(r, alignment, size);
    }
    return heap::take(size, alignment);
}

} // extern "C"
