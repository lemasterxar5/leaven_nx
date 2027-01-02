// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "virtual_window.hpp"

#include "../game_heap.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace lsfg::plugin::framegen::virtual_window {
namespace {

// NVN's values.
constexpr int pool_cpu_no_access = 0x1;
constexpr int pool_cpu_uncached = 0x2;
constexpr int pool_gpu_cached = 0x20;
constexpr int pool_compressible = 0x80;
constexpr std::uint32_t texture_flags_compressible = 0x8;
constexpr std::uint32_t texture_flags_linear = 0x10;

constexpr std::size_t page = 0x1000;
constexpr std::size_t asked_room = 1U << 20;  // extend, asking the game
constexpr std::size_t pool_alignment = 0x10000;
constexpr std::size_t command_memory = 0x4000;
constexpr std::size_t control_memory = 0x4000;

struct CopyRegion {
    int x;
    int y;
    int z;
    int width;
    int height;
    int depth;
};

using PoolBuilderDefaults = void (*)(void*);
using PoolBuilderDevice = void (*)(void*, nvn::Device*);
using PoolBuilderStorage = void (*)(void*, void*, std::size_t);
using PoolBuilderFlags = void (*)(void*, int);
using PoolInitialize = int (*)(void*, const void*);
using PoolFinalize = void (*)(void*);
using TexBuilderDefaults = void (*)(void*);
using TexBuilderDevice = void (*)(void*, nvn::Device*);
using TexBuilderInt = void (*)(void*, int);
using TexBuilderSize2D = void (*)(void*, int, int);
using TexBuilderStride = void (*)(void*, std::ptrdiff_t);
using TexBuilderStorage = void (*)(void*, const void*, std::ptrdiff_t);
using TexInitialize = int (*)(void*, const void*);
using TexFinalize = void (*)(void*);
using CmdInitialize = int (*)(void*, nvn::Device*);
using CmdFinalize = void (*)(void*);
using CmdAddCommandMemory = void (*)(void*, const void*, std::ptrdiff_t, std::size_t);
using CmdAddControlMemory = void (*)(void*, void*, std::size_t);
using CmdBegin = void (*)(void*);
using CmdEnd = std::uint64_t (*)(void*);
using CmdCopy = void (*)(void*, const void*, const void*, const CopyRegion*, const void*, const void*,
    const CopyRegion*, int);

template <typename T>
[[nodiscard]] T fn(void* const address) noexcept {
    return reinterpret_cast<T>(address);
}

[[nodiscard]] std::size_t align_up(const std::size_t value, const std::size_t alignment) noexcept {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

struct State {
    NvnProcs procs{};
    const nvn::WindowBuilder* builder{};
    const nvn::Window* window{};
    bool bound{};

    std::array<nvn::Texture*, max_game_textures> game{};
    std::uint32_t game_count{};

    instrument::TextureRecord layout{};
    std::array<NvnObject, max_textures> own{};
    std::array<bool, max_textures> own_ready{};
    std::uint32_t made{};
    // The window's: those, or first the game's that it does not draw into.
    std::array<nvn::Texture*, max_textures> textures{};
    std::uint32_t count{};
    Kind kind{};

    // Each texture in a pool of its own: five 1080p textures were one block
    // of 44 MiB the plugin's pool could not have in one piece.
    std::array<void*, max_textures> storage{};
    std::array<NvnObject, max_textures> pools{};
    std::array<bool, max_textures> pool_ready{};
    void* command_storage{};
    NvnObject command_pool;
    bool command_pool_ready{};
    NvnObject commands;
    bool commands_ready{};
    void* control{};

    std::array<std::array<std::uint64_t, max_textures>, max_game_textures> copies{};
    std::array<int, max_game_textures> real{-1, -1, -1};
    std::uint32_t next{};
};

State g_state;
Failure g_failure = Failure::none;

void destroy() noexcept {
    State& s = g_state;
    if (s.commands_ready) {
        fn<CmdFinalize>(s.procs.command_buffer_finalize)(s.commands.bytes.data());
        s.commands_ready = false;
    }
    for (std::uint32_t index = 0; index < max_textures; ++index) {
        if (s.own_ready[index]) {
            fn<TexFinalize>(s.procs.texture_finalize)(s.own[index].bytes.data());
            s.own_ready[index] = false;
        }
    }
    for (std::uint32_t index = 0; index < max_textures; ++index) {
        if (s.pool_ready[index]) {
            fn<PoolFinalize>(s.procs.memory_pool_finalize)(s.pools[index].bytes.data());
            s.pool_ready[index] = false;
        }
        std::free(s.storage[index]);
        s.storage[index] = nullptr;
    }
    if (s.command_pool_ready) {
        fn<PoolFinalize>(s.procs.memory_pool_finalize)(s.command_pool.bytes.data());
        s.command_pool_ready = false;
    }
    std::free(s.command_storage);
    std::free(s.control);
    s.command_storage = nullptr;
    s.control = nullptr;
    s.made = 0;
    s.count = 0;
    s.copies = {};
    s.bound = false;
    s.window = nullptr;
}

[[nodiscard]] bool make_pool(NvnObject& pool, void* const storage, const std::size_t size, const int flags) noexcept {
    const State& s = g_state;
    NvnObject builder;
    fn<PoolBuilderDefaults>(s.procs.memory_pool_builder_set_defaults)(builder.bytes.data());
    fn<PoolBuilderDevice>(s.procs.memory_pool_builder_set_device)(builder.bytes.data(), s.procs.device);
    fn<PoolBuilderStorage>(s.procs.memory_pool_builder_set_storage)(builder.bytes.data(), storage, size);
    fn<PoolBuilderFlags>(s.procs.memory_pool_builder_set_flags)(builder.bytes.data(), flags);
    return fn<PoolInitialize>(s.procs.memory_pool_initialize)(pool.bytes.data(), builder.bytes.data()) != 0;
}

[[nodiscard]] bool create(const std::uint32_t wanted) noexcept {
    State& s = g_state;
    const instrument::TextureRecord& layout = s.layout;
    const std::size_t alignment = std::max<std::size_t>(page, layout.storage_alignment);
    const std::size_t slot = align_up(layout.storage_size, alignment);
    const std::size_t size = align_up(slot, page);

    s.command_storage = std::aligned_alloc(page, command_memory);
    s.control = std::aligned_alloc(16, control_memory);
    if (s.command_storage == nullptr || s.control == nullptr) {
        g_failure = Failure::memory;
        return false;
    }

    // The game's pool flags when NVN told them, else what a display texture
    // of these flags needs.
    int flags = static_cast<int>(layout.pool_flags);
    if (flags == 0) {
        flags = pool_cpu_no_access | pool_gpu_cached
            | ((layout.flags & texture_flags_compressible) != 0 ? pool_compressible : 0);
    }
    s.command_pool_ready
        = make_pool(s.command_pool, s.command_storage, command_memory, pool_cpu_uncached | pool_gpu_cached);
    if (!s.command_pool_ready) {
        g_failure = Failure::pool;
        return false;
    }

    for (std::uint32_t index = 0; index < wanted; ++index) {
        // The layout and flags one shared pool gave them, each at the start
        // of its own.
        s.storage[index] = std::aligned_alloc(std::max(alignment, pool_alignment), size);
        if (s.storage[index] == nullptr) {
            g_failure = Failure::memory;
            return false;
        }
        s.pool_ready[index] = make_pool(s.pools[index], s.storage[index], size, flags);
        if (!s.pool_ready[index]) {
            g_failure = Failure::pool;
            return false;
        }
        NvnObject texture_builder;
        void* const tb = texture_builder.bytes.data();
        fn<TexBuilderDefaults>(s.procs.texture_builder_set_defaults)(tb);
        fn<TexBuilderDevice>(s.procs.texture_builder_set_device)(tb, s.procs.device);
        fn<TexBuilderInt>(s.procs.texture_builder_set_flags)(tb, static_cast<int>(layout.flags));
        fn<TexBuilderInt>(s.procs.texture_builder_set_target)(tb, static_cast<int>(layout.target));
        fn<TexBuilderInt>(s.procs.texture_builder_set_format)(tb, static_cast<int>(layout.format));
        fn<TexBuilderSize2D>(s.procs.texture_builder_set_size_2d)(
            tb, static_cast<int>(layout.width), static_cast<int>(layout.height));
        if ((layout.flags & texture_flags_linear) != 0 && layout.stride != 0) {
            fn<TexBuilderStride>(s.procs.texture_builder_set_stride)(tb, static_cast<std::ptrdiff_t>(layout.stride));
        }
        fn<TexBuilderStorage>(s.procs.texture_builder_set_storage)(tb, s.pools[index].bytes.data(), 0);
        s.own_ready[index] = fn<TexInitialize>(s.procs.texture_initialize)(s.own[index].bytes.data(), tb) != 0;
        if (!s.own_ready[index]) {
            g_failure = Failure::texture;
            return false;
        }
    }
    s.made = wanted;
    return true;
}

[[nodiscard]] bool record() noexcept {
    State& s = g_state;
    if (s.commands_ready) {
        fn<CmdFinalize>(s.procs.command_buffer_finalize)(s.commands.bytes.data());
        s.commands_ready = false;
    }
    void* const commands = s.commands.bytes.data();
    s.commands_ready = fn<CmdInitialize>(s.procs.command_buffer_initialize)(commands, s.procs.device) != 0;
    if (!s.commands_ready) {
        g_failure = Failure::commands;
        return false;
    }
    fn<CmdAddCommandMemory>(s.procs.command_buffer_add_command_memory)(
        commands, s.command_pool.bytes.data(), 0, command_memory);
    fn<CmdAddControlMemory>(s.procs.command_buffer_add_control_memory)(commands, s.control, control_memory);
    const CopyRegion whole{
        0, 0, 0, static_cast<int>(s.layout.width), static_cast<int>(s.layout.height), 1};
    const auto copy = fn<CmdCopy>(s.procs.command_buffer_copy_texture_to_texture);
    for (std::uint32_t game = 0; game < s.game_count; ++game) {
        for (std::uint32_t real = 0; real < s.count; ++real) {
            fn<CmdBegin>(s.procs.command_buffer_begin_recording)(commands);
            copy(commands, s.game[game], nullptr, &whole, s.textures[real], nullptr, &whole, 0);
            s.copies[game][real] = fn<CmdEnd>(s.procs.command_buffer_end_recording)(commands);
        }
    }
    return true;
}

[[nodiscard]] bool same_layout(const instrument::TextureRecord& a, const instrument::TextureRecord& b) noexcept {
    return a.width == b.width && a.height == b.height && a.format == b.format && a.flags == b.flags
        && a.target == b.target && a.stride == b.stride && a.pool_flags == b.pool_flags
        && a.storage_size == b.storage_size && a.storage_alignment == b.storage_alignment;
}

} // namespace

Failure last_failure() noexcept {
    return g_failure;
}

std::size_t bytes_for(const instrument::TextureRecord& layout, const std::uint32_t count) noexcept {
    const std::size_t alignment = std::max<std::size_t>(page, layout.storage_alignment);
    const std::size_t slot = align_up(align_up(layout.storage_size, alignment), page);
    // Each texture's block aligned as create() asks, the commands and control.
    return (slot + std::max(alignment, pool_alignment)) * count + command_memory + control_memory;
}

bool keeps(const instrument::TextureRecord& layout, bool& shared) noexcept {
    if (g_state.made == 0 || !same_layout(g_state.layout, layout)) {
        return false;
    }
    shared = g_state.kind == Kind::shared;
    return true;
}

void release() noexcept {
    destroy();
}

std::size_t bytes_now() noexcept {
    return g_state.made != 0 ? bytes_for(g_state.layout, g_state.made) : 0U;
}

std::size_t bytes_if_shared() noexcept {
    const std::uint32_t kept = std::min(g_state.game_count > 1U ? g_state.game_count - 1U : 0U, shared_textures - 1U);
    return g_state.made != 0 ? bytes_for(g_state.layout, shared_textures - kept) : 0U;
}

bool extend(const NvnProcs& procs, const nvn::WindowBuilder* const builder, nvn::Texture* const* const game,
    const std::uint32_t game_count, std::uint32_t wanted, const instrument::TextureRecord& layout,
    nvn::Texture* const*& textures, std::uint32_t& count, const std::size_t leave, const Kind kind) noexcept {
    State& s = g_state;
    g_failure = Failure::none;
    const bool exact = kind != Kind::own;
    wanted = kind == Kind::shared ? shared_textures : exact ? pair_textures : std::min(wanted, max_textures);
    if (!procs.complete()) {
        g_failure = Failure::procs;
        return false;
    }
    // The game's it draws into, and those after them, which stay in the window.
    const std::uint32_t drawn = kind == Kind::own ? game_count : std::min(game_count, kind == Kind::pair ? 2U : 1U);
    const std::uint32_t kept = game_count - drawn;
    if (game == nullptr || game_count == 0 || game_count > max_game_textures
        || (kind == Kind::single ? kept > wanted : (exact ? kept : game_count) >= wanted)) {
        g_failure = Failure::game_textures;
        return false;
    }
    if (!layout.valid() || layout.storage_size == 0 || layout.samples > 1 || layout.depth > 1 || layout.width == 0
        || layout.height == 0) {
        g_failure = Failure::layout;
        return false;
    }
    // A rebuilt window of the same layout keeps the textures; the old window
    // is finalized by then. A game with little memory to spare gets fewer,
    // down to what x2 needs (three plus one generated). One with textures of
    // the game's gets exactly those it lacks.
    const std::uint32_t own = wanted - kept;
    if (own == 0) {
        // The game's own are enough: only the copies between them.
        destroy();
        s.procs = procs;
        s.layout = layout;
        if (!create(0)) {
            destroy();
            return false;
        }
    } else if (s.made == 0 || s.kind != kind || (exact ? s.made != own : s.made > own)
        || !same_layout(s.layout, layout)) {
        const std::uint32_t fewest = exact ? own : std::max(game_count + 1U, min_textures);
        // The most that leave the build its memory; failing that, the fewest
        // that could be made (the estimate is on the safe side, and the build
        // then says memory is short, not that the window has too few
        // textures).
        std::uint32_t least = 0;
        bool made = false;
        for (std::uint32_t trying = own; trying >= fewest && !made; --trying) {
            destroy();
            s.procs = procs;
            s.layout = layout;
            // Memory mapped while the game runs (reserve_when = running): the
            // textures' and the build's asked for in one piece, as what is
            // set aside before the start is, not a texture at a time. Asked
            // of the game (ask_game), now too, while it has used little of
            // its own yet, and not seconds later, ahead of the build: with
            // room for the pool's headers, as a build a few KiB short would
            // have to ask again then.
            if (game_heap::maps_while_running() || game_heap::asks_game()) {
                static_cast<void>(game_heap::reserve(
                    bytes_for(layout, trying) + leave + (game_heap::asks_game() ? asked_room : 0U)));
            }
            if (!create(trying)) {
                continue;
            }
            least = trying;
            made = !game_heap::ready() || game_heap::free_bytes() >= leave;
        }
        if (!made && least != 0) {
            made = s.made == least;
            if (!made) {
                destroy();
                s.procs = procs;
                s.layout = layout;
                made = create(least);
            }
        }
        if (!made) {
            destroy();
            return false;
        }
    }
    // The textures the game draws into, and those the window shows.
    s.kind = kind;
    s.game_count = drawn;
    for (std::uint32_t index = 0; index < s.game_count; ++index) {
        s.game[index] = game[index];
    }
    s.count = 0;
    for (std::uint32_t index = drawn; index < game_count; ++index) {
        s.textures[s.count++] = game[index];
    }
    for (std::uint32_t index = 0; index < s.made; ++index) {
        s.textures[s.count++] = s.own[index].as<nvn::Texture>();
    }
    if (!record()) {
        destroy();
        return false;
    }
    s.builder = builder;
    s.bound = false;
    s.window = nullptr;
    s.real = {-1, -1, -1};
    s.next = 0;
    textures = s.textures.data();
    count = s.count;
    return true;
}

void on_builder_copied(const nvn::WindowBuilder* const from, const nvn::WindowBuilder* const to) noexcept {
    if (g_state.count != 0 && g_state.builder == from) {
        g_state.builder = to;
    }
}

void on_window(const nvn::WindowBuilder* const builder, const nvn::Window* const window, const bool initialized) noexcept {
    State& s = g_state;
    if (s.count == 0 || builder != s.builder) {
        return;
    }
    s.bound = initialized;
    s.window = initialized ? window : nullptr;
}

bool owns(const nvn::Window* const window) noexcept {
    return g_state.bound && window != nullptr && window == g_state.window;
}

bool shared() noexcept {
    return g_state.bound && g_state.kind == Kind::shared;
}

bool reused() noexcept {
    return g_state.bound && (g_state.kind == Kind::shared || g_state.kind == Kind::single);
}

std::uint32_t window_texture_count() noexcept {
    return g_state.count;
}

std::uint32_t game_texture_count() noexcept {
    return g_state.game_count;
}

const nvn::Texture* game_texture(const std::uint32_t index) noexcept {
    return index < g_state.game_count ? g_state.game[index] : nullptr;
}

int on_acquire(const int real) noexcept {
    State& s = g_state;
    if (real < 0 || static_cast<std::uint32_t>(real) >= s.count || s.game_count == 0) {
        return real;
    }
    // The game's textures in turn: the copy out of the one drawn last frame
    // is ahead in the queue of anything the game draws next.
    const std::uint32_t game = s.next;
    s.next = (s.next + 1U) % s.game_count;
    s.real[game] = real;
    return static_cast<int>(game);
}

int acquire_virtual(const int real) noexcept {
    State& s = g_state;
    if (s.game_count == 0) {
        return -1;
    }
    const std::uint32_t game = s.next;
    s.next = (s.next + 1U) % s.game_count;
    s.real[game] = real;
    return static_cast<int>(game);
}

int next_game() noexcept {
    return g_state.game_count == 0 ? -1 : static_cast<int>(g_state.next);
}

int real_of(const int game) noexcept {
    const State& s = g_state;
    if (game < 0 || static_cast<std::uint32_t>(game) >= s.game_count) {
        return -1;
    }
    return s.real[static_cast<std::uint32_t>(game)];
}

std::uint64_t copy(const int game, const int real) noexcept {
    const State& s = g_state;
    if (game < 0 || real < 0 || static_cast<std::uint32_t>(game) >= s.game_count
        || static_cast<std::uint32_t>(real) >= s.count) {
        return 0;
    }
    return s.copies[static_cast<std::uint32_t>(game)][static_cast<std::uint32_t>(real)];
}

} // namespace lsfg::plugin::framegen::virtual_window
