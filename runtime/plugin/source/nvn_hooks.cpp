// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nvn_hooks.hpp"

#include "coexistence.hpp"
#include "framegen/presenter.hpp"
#include "framegen/virtual_window.hpp"
#include "game_heap.hpp"
#include "imports.hpp"
#include "link.hpp"
#include "runtime_log.hpp"
#include "nvn_api.hpp"
#include "observations.hpp"
#include "report.hpp"
#include "symbols.hpp"

#include <lsfg/common/policy.hpp>
#include <lsfg/instrument/presentation.hpp>

#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <sys/reent.h>

namespace lsfg::plugin::nvn {
namespace {

using instrument::EventKind;

// The entry point every game reaches this API through.
constexpr const char* bootstrap_symbol = "nvnBootstrapLoader";
constexpr const char* proc_address_name = "nvnDeviceGetProcAddress";

constexpr std::uint32_t vblank_us = 16'667;
constexpr std::uint32_t default_tolerance_us = 4000;

constexpr std::uint16_t trace_per_kind = 16;

enum class Fn : std::size_t {
    memory_pool_initialize,
    texture_initialize,
    window_builder_set_textures,
    window_initialize,
    window_finalize,
    window_set_present_interval,
    window_set_num_active_textures,
    window_acquire_texture,
    queue_present_texture,
    queue_submit_commands,
    queue_fence_sync,
    queue_finish,
    sync_wait,
    queue_flush,
    window_set_crop,
    device_initialize,
    count,
};

std::array<void*, static_cast<std::size_t>(Fn::count)> g_chain{};

template <typename T>
[[nodiscard]] T chained(const Fn function) noexcept {
    return reinterpret_cast<T>(g_chain[static_cast<std::size_t>(function)]);
}

struct Queries {
    TextureBuilderGetPool pool{};
    TextureBuilderGetOffset offset{};
    TextureBuilderGetSize size{};
    TextureBuilderGetInt width{};
    TextureBuilderGetInt height{};
    TextureBuilderGetInt depth{};
    TextureBuilderGetInt levels{};
    TextureBuilderGetInt samples{};
    TextureBuilderGetInt format{};
    TextureBuilderGetInt flags{};
    TextureBuilderGetInt target{};
    TextureBuilderGetStride stride{};
    TextureBuilderGetSize alignment{};
    TextureBuilderGetInt storage_class{};
    TextureGetAddress texture_address{};
    MemoryPoolGetBufferAddress pool_address{};
    MemoryPoolMap pool_map{};
    MemoryPoolGetSize pool_size{};
    MemoryPoolGetFlags pool_flags{};
    MemoryPoolBuilderGetMemory pool_memory{};
    TextureBuilderSetFlags set_flags{};
    WindowGetPresentInterval present_interval{};
    WindowGetNumActiveTextures active_textures{};
    WindowBuilderSetNumActiveTextures builder_active{};
    // Which of the above the game's own copy of the API does not export.
    std::uint32_t missing{};
    bool attempted{};
};

Options g_options{};
Queries g_queries{};
BootstrapLoader g_bootstrap{};
DeviceGetProcAddress g_proc_address{};
std::atomic<bool> g_engaged{false};
std::atomic<bool> g_coexistence_ran{false};

constexpr std::size_t coexistence_stack_size = 128U * 1024U;
constexpr std::size_t newlib_reent_tls_offset = 0x1f0;
constexpr std::int64_t coexistence_start_delay_ns = 1'000'000'000LL;

Thread g_coexistence_thread{};
// The game's heap's, once the probe starts (see coexistence.cpp's arena).
std::byte* g_coexistence_stack{};

void report_coexistence_progress(const coexistence::Stage stage) noexcept {
    report::on_coexistence_progress(coexistence::stage_name(stage));
}

[[nodiscard]] coexistence::ExternalLayout current_external_layout() noexcept {
    const Observe observe;
    const instrument::SwapchainMap& map = observe->swapchain;
    if (!map.complete() || !map.uniform) {
        return {};
    }

    const instrument::TextureRecord& texture = map.textures[0];
    return coexistence::ExternalLayout{
        texture.storage_offset,
        texture.storage_size,
        texture.pool_size,
        texture.storage_alignment,
        texture.width,
        texture.height,
        texture.depth,
        texture.levels,
        texture.samples,
        texture.format,
        texture.flags,
        texture.target,
        texture.stride,
        texture.pool_flags,
        texture.storage_class,
    };
}

void coexistence_worker(void*) {
    report::on_coexistence_started();
    svcSleepThread(coexistence_start_delay_ns);
    const coexistence::Result result
        = coexistence::run(current_external_layout(), &report_coexistence_progress);
    report::on_coexistence_finished(coexistence::stage_name(result.stage),
        result.passed,
        result.value,
        result.arena_bytes,
        result.layout_passed,
        result.layout_result,
        result.layout_size,
        result.layout_alignment,
        result.layout_kind);
}

[[nodiscard]] ::Result start_coexistence_worker() noexcept {
    if (g_coexistence_stack == nullptr) {
        g_coexistence_stack = static_cast<std::byte*>(std::aligned_alloc(0x1000, coexistence_stack_size));
        if (g_coexistence_stack == nullptr) {
            return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        }
    }
    auto** const reent_slot = reinterpret_cast<_reent**>(
        static_cast<std::byte*>(armGetTls()) + newlib_reent_tls_offset);
    _reent* const saved_reent = *reent_slot;

    *reent_slot = _impure_ptr != nullptr ? _impure_ptr : &_impure_data;
    const ::Result created = threadCreate(&g_coexistence_thread,
        &coexistence_worker,
        nullptr,
        g_coexistence_stack,
        coexistence_stack_size,
        0x2f,
        -2);
    *reent_slot = saved_reent;
    if (R_FAILED(created)) {
        return created;
    }

    const ::Result started = threadStart(&g_coexistence_thread);
    if (R_FAILED(started)) {
        threadClose(&g_coexistence_thread);
    }
    return started;
}

struct StagedTextures {
    const WindowBuilder* builder{};
    std::array<std::uint64_t, instrument::SwapchainMap::capacity> handles{};
    std::uint32_t count{};
    bool overflowed{};
};

StagedTextures g_staged{};
std::array<std::uint16_t, 16> g_traced{};

[[nodiscard]] std::uint64_t handle_of(const void* const object) noexcept {
    return reinterpret_cast<std::uintptr_t>(object);
}

// Callers hold the observation lock.
[[nodiscard]] bool should_trace(const EventKind kind) noexcept {
    const auto index = static_cast<std::size_t>(kind);
    if (index >= g_traced.size() || g_traced[index] >= trace_per_kind) {
        return false;
    }
    ++g_traced[index];
    return true;
}

void trace(const EventKind kind, const std::uint64_t object, const std::uint64_t detail) noexcept {
    const Observe observe;
    if (should_trace(kind)) {
        observe->trace.push(kind, now(), object, detail);
    }
}

// The memory the game's pools were made over: NVN says it while the builder
// is there, and of a pool the CPU may not touch never again. Only those with
// room for a window's texture, and the last ones of them.
struct PoolMemory {
    const MemoryPool* pool{};
    std::uint64_t memory{};
};
constexpr std::size_t pools_known = 256;
constexpr std::size_t pool_least = std::size_t{1} << 20U;
std::array<PoolMemory, pools_known> g_pools{};
std::atomic<std::uint32_t> g_pools_next{0};

// Any of four places, by the pool's address.
[[nodiscard]] std::size_t pool_place(const MemoryPool* const pool) noexcept {
    const std::uint64_t mixed = (handle_of(pool) >> 3U) * 0x9E3779B97F4A7C15ULL;
    return static_cast<std::size_t>((mixed >> 32U) % (pools_known / 4U)) * 4U;
}

int memory_pool_initialize(MemoryPool* const pool, const void* const builder) noexcept {
    const int result = chained<MemoryPoolInitialize>(Fn::memory_pool_initialize)(pool, builder);
    if (result == 0 || builder == nullptr || g_queries.pool_memory == nullptr) {
        return result;
    }
    const bool big = g_queries.pool_size == nullptr || g_queries.pool_size(pool) >= pool_least;
    const std::uint64_t memory = big ? handle_of(g_queries.pool_memory(builder)) : 0U;
    const Observe observe;
    PoolMemory* const places = &g_pools[pool_place(pool)];
    std::size_t at = 4;
    for (std::size_t index = 0; index < 4; ++index) {
        if (places[index].pool == pool) {
            at = index;
            break;
        }
        if (at == 4 && places[index].pool == nullptr) {
            at = index;
        }
    }
    if (!big) {
        // Made where a big one was.
        if (at != 4 && places[at].pool == pool) {
            places[at] = {};
        }
        return result;
    }
    places[at != 4 ? at : g_pools_next.fetch_add(1, std::memory_order_relaxed) % 4U] = PoolMemory{pool, memory};
    return result;
}

// Callers hold the observation lock.
[[nodiscard]] std::uint64_t memory_of(const MemoryPool* const pool) noexcept {
    const PoolMemory* const places = &g_pools[pool_place(pool)];
    const PoolMemory* const found
        = std::find_if(places, places + 4, [pool](const PoolMemory& place) { return place.pool == pool; });
    return found != places + 4 ? found->memory : 0U;
}

// A texture for the window, without compression while the antialiasing, or the
// upscaler by itself, is on: they work in the game's own
// (framegen::plain_textures). The builder is the game's again after.
class PlainForWindow {
public:
    explicit PlainForWindow(const TextureBuilder* const builder) noexcept {
        constexpr int display = 0x1;
        constexpr int compressible = 0x8;
        if (builder == nullptr || g_queries.flags == nullptr || g_queries.set_flags == nullptr) {
            return;
        }
        flags_ = g_queries.flags(builder);
        if ((flags_ & display) != 0 && (flags_ & compressible) != 0 && framegen::plain_textures()) {
            builder_ = const_cast<TextureBuilder*>(builder);
            g_queries.set_flags(builder_, flags_ & ~compressible);
        }
    }
    ~PlainForWindow() {
        if (builder_ != nullptr) {
            g_queries.set_flags(builder_, flags_);
        }
    }
    PlainForWindow(const PlainForWindow&) = delete;
    PlainForWindow& operator=(const PlainForWindow&) = delete;

private:
    TextureBuilder* builder_{};
    int flags_{};
};

int texture_initialize(Texture* const texture, const TextureBuilder* const builder) noexcept {
    const PlainForWindow plain{builder};
    const auto original = chained<TextureInitialize>(Fn::texture_initialize);
    const int result = original(texture, builder);
    if (result == 0 || builder == nullptr) {
        return result;
    }

    instrument::TextureRecord record{};
    record.handle = handle_of(texture);

    MemoryPool* const pool = g_queries.pool != nullptr ? g_queries.pool(builder) : nullptr;
    record.memory_pool = handle_of(pool);
    if (pool != nullptr && g_queries.pool_address != nullptr) {
        record.pool_address = g_queries.pool_address(pool);
    }
    if (pool != nullptr && g_queries.pool_map != nullptr) {
        record.pool_cpu_address = handle_of(g_queries.pool_map(pool));
    }
    if (pool != nullptr && g_queries.pool_size != nullptr) {
        record.pool_size = g_queries.pool_size(pool);
    }
    if (pool != nullptr && g_queries.pool_flags != nullptr) {
        record.pool_flags = static_cast<std::uint32_t>(g_queries.pool_flags(pool));
    }
    if (g_queries.texture_address != nullptr) {
        record.texture_address = g_queries.texture_address(texture);
    }
    if (g_queries.offset != nullptr) {
        record.storage_offset = static_cast<std::uint64_t>(g_queries.offset(builder));
    }
    if (g_queries.size != nullptr) {
        record.storage_size = g_queries.size(builder);
    }
    if (g_queries.stride != nullptr) {
        record.stride = static_cast<std::uint32_t>(g_queries.stride(builder));
    }
    if (g_queries.alignment != nullptr) {
        record.storage_alignment = g_queries.alignment(builder);
    }

    const auto read = [builder](const TextureBuilderGetInt query) noexcept {
        return query != nullptr ? static_cast<std::uint32_t>(query(builder)) : 0U;
    };
    record.width = read(g_queries.width);
    record.height = read(g_queries.height);
    record.depth = read(g_queries.depth);
    record.levels = read(g_queries.levels);
    record.samples = read(g_queries.samples);
    record.format = read(g_queries.format);
    record.flags = read(g_queries.flags);
    record.target = read(g_queries.target);
    record.storage_class = read(g_queries.storage_class);

    const Observe observe;
    if (pool != nullptr) {
        record.pool_memory = memory_of(pool);
        if (record.pool_memory == 0) {
            record.pool_memory = record.pool_cpu_address;
        }
    }
    observe->textures.record(record);
    return result;
}

// The textures a window is to be made with: from nvnWindowBuilderSetTextures,
// or found in the builder, which holds them already.
void take_textures(
    WindowBuilder* const builder, const int count, Texture* const* const textures, const bool found) noexcept {
    const auto original
        = chained<WindowBuilderSetTextures>(Fn::window_builder_set_textures);

    // Too few textures to generate with: the window gets its own, laid out as
    // the game's first (framegen/virtual_window.hpp).
    Texture* const* used = textures;
    int used_count = count;
    if (count > 0 && textures != nullptr) {
        std::array<instrument::TextureRecord, instrument::SwapchainMap::capacity> records{};
        {
            const Observe observe;
            for (std::size_t index = 0; index < std::min<std::size_t>(static_cast<std::size_t>(count), records.size());
                 ++index) {
                if (const instrument::TextureRecord* const known = observe->textures.find(handle_of(textures[index]));
                    known != nullptr) {
                    records[index] = *known;
                } else {
                    // Alike, but where it is.
                    records[index] = records[0];
                    records[index].memory_pool = 0;
                    records[index].pool_memory = 0;
                    records[index].texture_address = 0;
                }
            }
        }
        Texture* const* own = nullptr;
        std::uint32_t own_count = 0;
        if (framegen::extend_window(
                builder, textures, static_cast<std::uint32_t>(count), records.data(), own, own_count)) {
            used = own;
            used_count = static_cast<int>(own_count);
            const Observe observe;
            for (std::uint32_t index = 0; index < own_count; ++index) {
                // The game's own among them (a shared window) are known.
                if (std::find(textures, textures + count, own[index]) != textures + count
                    && observe->textures.find(handle_of(own[index])) != nullptr) {
                    continue;
                }
                instrument::TextureRecord record = records[0];
                record.handle = handle_of(own[index]);
                record.memory_pool = 0;
                record.pool_memory = 0;
                record.texture_address = 0;
                observe->textures.record(record);
            }
        }
    }
    if (!found || used != textures) {
        original(builder, used_count, used);
    }
    if (found && used != textures && g_queries.builder_active != nullptr) {
        // The builder says how many of the game's are in use, not of these.
        g_queries.builder_active(builder, used_count);
    }

    const Observe observe;
    g_staged = StagedTextures{};
    g_staged.builder = builder;
    if (used_count > 0 && used != nullptr) {
        const auto requested = static_cast<std::uint32_t>(used_count);
        g_staged.overflowed = requested > instrument::SwapchainMap::capacity;
        g_staged.count = g_staged.overflowed
            ? static_cast<std::uint32_t>(instrument::SwapchainMap::capacity)
            : requested;
        for (std::uint32_t index = 0; index < g_staged.count; ++index) {
            g_staged.handles[index] = handle_of(used[index]);
        }
    }

    if (should_trace(EventKind::window_builder_set_textures)) {
        observe->trace.push(EventKind::window_builder_set_textures, now(), handle_of(builder),
            static_cast<std::uint64_t>(count));
    }
}

void window_builder_set_textures(
    WindowBuilder* const builder, const int count, Texture* const* const textures) noexcept {
    take_textures(builder, count, textures, false);
}

// The builder a window is made from need not be the one last given textures:
// the game may copy it, or fill it in without nvnWindowBuilderSetTextures
// (Red Dead Redemption: its window made, its textures never known). What the
// builder holds is what the window gets.
void read_builder(WindowBuilder* const builder) noexcept {
    instrument::WindowBuilderWords words{};
    const auto address = reinterpret_cast<std::uintptr_t>(builder);
    if (builder == nullptr || g_chain[static_cast<std::size_t>(Fn::window_builder_set_textures)] == nullptr
        || !symbols::readable(address, sizeof(words))) {
        return;
    }
    std::memcpy(words.data(), builder, sizeof(words));

    instrument::TextureList held{};
    {
        const Observe observe;
        held = instrument::textures_in_builder(words, observe->textures, &symbols::readable);
    }
    const bool seen = g_staged.builder == builder && g_staged.count != 0;
    if (held.count == 0) {
        if (!seen) {
            runtime_log::line("leaven_nx: a window made from a builder not seen, its textures not found (%u given to "
                "another): %llx %llx %llx %llx %llx %llx %llx %llx", g_staged.count,
                static_cast<unsigned long long>(words[0]), static_cast<unsigned long long>(words[1]),
                static_cast<unsigned long long>(words[2]), static_cast<unsigned long long>(words[3]),
                static_cast<unsigned long long>(words[4]), static_cast<unsigned long long>(words[5]),
                static_cast<unsigned long long>(words[6]), static_cast<unsigned long long>(words[7]));
        }
        return;
    }
    auto* const list = reinterpret_cast<Texture* const*>(static_cast<std::uintptr_t>(held.address));
    // NX-FPS may have put fewer in it than the game gave.
    const bool given = held.count <= g_staged.count
        && std::equal(list, list + held.count, g_staged.handles.begin(),
            [](const Texture* const texture, const std::uint64_t handle) { return handle_of(texture) == handle; });
    if (given) {
        if (!seen) {
            framegen::virtual_window::on_builder_copied(g_staged.builder, builder);
            g_staged.builder = builder;
            runtime_log::line("leaven_nx: a window made from a copy of the builder, %u textures", held.count);
        }
        return;
    }
    take_textures(builder, static_cast<int>(held.count), list, true);
    runtime_log::line("leaven_nx: a window made from a builder not seen: %u textures found in it, %u in the window",
        held.count, g_staged.count);
}

int window_initialize(Window* const window, const WindowBuilder* const builder) noexcept {
    // A swapchain rebuild: nothing of the runtime's may be in flight.
    framegen::drain();
    framegen::let_go_of_window(nullptr);
    // The game's own object, which nvnWindowBuilderSetTextures writes too.
    read_builder(const_cast<WindowBuilder*>(builder));
    const auto original = chained<WindowInitialize>(Fn::window_initialize);
    const int result = original(window, builder);
    framegen::virtual_window::on_window(builder, window, result != 0);
    link::count(lsfg::protocol::diag_window_inits);

    trace(EventKind::window_initialize, handle_of(window), static_cast<std::uint64_t>(result));
    if (result == 0) {
        return result;
    }

    instrument::SwapchainMap adopted{};
    bool mapped = false;
    {
        const Observe observe;
        ++observe->window_initializations;

        if (g_staged.builder != builder || g_staged.count == 0 || g_staged.overflowed) {
            return result;
        }

        if (observe->swapchain.window != 0) {
            ++observe->swapchain_replacements;
        }

        mapped = observe->swapchain.adopt(
            handle_of(window), {g_staged.handles.data(), g_staged.count}, observe->textures);
        if (mapped) {
            if (g_queries.present_interval != nullptr) {
                observe->swapchain.present_interval
                    = static_cast<std::uint8_t>(g_queries.present_interval(window));
            }
            if (g_queries.active_textures != nullptr) {
                observe->swapchain.active_textures
                    = static_cast<std::uint8_t>(g_queries.active_textures(window));
            }
            observe->timeline.reset_intervals();
            adopted = observe->swapchain;
        }
    }

    if (mapped) {
        framegen::on_swapchain(adopted);
        report::on_swapchain(adopted);
    }
    return result;
}

// Nothing of the runtime's is presented to a window that is gone.
void window_finalize(Window* const window) noexcept {
    framegen::settle();
    framegen::let_go_of_window(window);
    chained<WindowFinalize>(Fn::window_finalize)(window);
}

void window_set_present_interval(Window* const window, const int interval) noexcept {
    const auto original
        = chained<WindowSetPresentInterval>(Fn::window_set_present_interval);
    // While the runtime presents it keeps interval 1; the game's is put back after.
    if (!framegen::on_interval(window, interval)) {
        original(window, interval);
    }

    const Observe observe;
    ++observe->interval_changes;
    if (observe->swapchain.window == handle_of(window) || observe->swapchain.window == 0) {
        observe->swapchain.present_interval = static_cast<std::uint8_t>(interval);
    }

    if (g_options.expected_interval_us == 0 && interval > 0) {
        observe->timeline.set_expected_interval_us(
            static_cast<std::uint32_t>(interval) * vblank_us,
            g_options.interval_tolerance_us != 0 ? g_options.interval_tolerance_us
                                                 : default_tolerance_us);
    }
    observe->timeline.reset_intervals();

    if (should_trace(EventKind::window_set_present_interval)) {
        observe->trace.push(EventKind::window_set_present_interval, now(), handle_of(window),
            static_cast<std::uint64_t>(interval));
    }
}

void window_set_num_active_textures(Window* const window, const int count) noexcept {
    const auto original
        = chained<WindowSetNumActiveTextures>(Fn::window_set_num_active_textures);
    // A virtual window keeps all its textures: the game counts only its own.
    original(window,
        framegen::virtual_window::owns(window)
            ? static_cast<int>(framegen::virtual_window::window_texture_count())
            : count);

    const Observe observe;
    ++observe->active_texture_changes;
    if (observe->swapchain.window == handle_of(window) || observe->swapchain.window == 0) {
        observe->swapchain.active_textures = static_cast<std::uint8_t>(count);
    }
    if (should_trace(EventKind::window_set_num_active_textures)) {
        observe->trace.push(EventKind::window_set_num_active_textures, now(), handle_of(window),
            static_cast<std::uint64_t>(count));
    }
}

int window_acquire_texture(
    Window* const window, Sync* const sync, int* const texture_index) noexcept {
    const std::uint64_t begin = now();
    {
        const Observe observe;
        observe->timeline.on_acquire_begin(begin);
    }

    framegen::take_back(sync);
    // While frames run the window is the runtime's: the game gets its own
    // next texture at once, whatever the last frame's presents are doing (in
    // a shared window, its only one: once they are out).
    if (texture_index != nullptr && framegen::owns_acquire(window)) {
        const int game = framegen::acquire_for_game(sync);
        if (game >= 0) {
            *texture_index = game;
            const std::uint64_t end = now();
            framegen::note_acquire_hook(armTicksToNs(end - begin));
            const Observe observe;
            observe->timeline.on_acquire_end(end, game);
            return 0;
        }
    }
    // renut's BeforeDraw: the present thread finishes with the window first.
    framegen::before_draw();
    const auto original = chained<WindowAcquireTexture>(Fn::window_acquire_texture);
    const std::uint64_t asked = now();
    const int result = original(window, sync, texture_index);
    {
        static std::uint64_t window_start = 0;
        static std::uint32_t worst = 0;
        const std::uint64_t got = now();
        worst = std::max(worst, static_cast<std::uint32_t>((got - asked) / 1000U));
        if (got - window_start > 1'000'000'000ULL) {
            link::set(protocol::diag_game_acquire_max_us, worst);
            worst = 0;
            window_start = got;
        }
    }
    // The game draws in one of its own textures; the window's waits for its present.
    if (result == 0 && texture_index != nullptr && framegen::virtual_window::owns(window)) {
        *texture_index = framegen::virtual_window::on_acquire(*texture_index);
    }

    const std::int32_t index
        = (result == 0 && texture_index != nullptr) ? *texture_index : -1;

    const std::uint64_t end = now();
    framegen::note_acquire_hook(armTicksToNs(end - begin));
    const Observe observe;
    observe->timeline.on_acquire_end(end, index);
    if (should_trace(EventKind::window_acquire_texture)) {
        observe->trace.push(EventKind::window_acquire_texture, begin, handle_of(window),
            static_cast<std::uint64_t>(static_cast<std::int64_t>(index)));
    }
    return result;
}

void queue_present_texture(
    Queue* const queue, Window* const window, const int asked_index) noexcept {
    framegen::settle();
    const int texture_index = framegen::held_instead(window, asked_index);
    if (texture_index < 0) {
        return;
    }
    link::count(lsfg::protocol::diag_present_calls);
    const std::uint64_t tick = now();
    {
        const Observe observe;
        if (observe->swapchain.window != 0 && observe->swapchain.window != handle_of(window)) {
            ++observe->foreign_window_presents;
        } else {
            observe->timeline.on_present(tick, texture_index);
        }
        if (should_trace(EventKind::queue_present_texture)) {
            observe->trace.push(EventKind::queue_present_texture, tick, handle_of(window),
                static_cast<std::uint64_t>(texture_index));
        }
    }

    const bool virtual_window = framegen::virtual_window::owns(window);
    if (framegen::planned(window)) {
        framegen::submit_frame(queue, window, texture_index);
    } else if (virtual_window && framegen::virtual_window::real_of(texture_index) < 0) {
        framegen::present_virtual(queue, window, texture_index);
    } else if (virtual_window) {
        // The game's texture into the window texture its acquire was given.
        const int real = framegen::virtual_window::real_of(texture_index);
        const std::uint64_t copy = framegen::virtual_window::copy(texture_index, real);
        const auto original = chained<QueuePresentTexture>(Fn::queue_present_texture);
        const auto submit = chained<QueueSubmitCommands>(Fn::queue_submit_commands);
        framegen::lock_queue();
        if (copy != 0) {
            submit(queue, 1, &copy);
        }
        original(queue, window, real >= 0 ? real : texture_index);
        framegen::unlock_queue();
    } else {
        const auto original = chained<QueuePresentTexture>(Fn::queue_present_texture);
        framegen::lock_queue();
        original(queue, window, texture_index);
        framegen::unlock_queue();
    }

    if (g_options.run_coexistence_probe
        && !g_coexistence_ran.exchange(true, std::memory_order_relaxed)) {
        const ::Result result = start_coexistence_worker();
        if (R_FAILED(result)) {
            report::on_coexistence_finished("worker_start",
                false,
                static_cast<std::uint32_t>(result),
                0,
                false,
                DkResult_Fail,
                0,
                0,
                0);
        }
    }

    report::on_present();
}

void queue_submit_commands(
    Queue* const queue, const int count, const std::uint64_t* const handles) noexcept {
    const std::uint64_t begin = now();
    const auto original = chained<QueueSubmitCommands>(Fn::queue_submit_commands);
    // A pair whose real frame is still in the texture these may draw into.
    framegen::settle(queue);
    framegen::before_commands(queue);
    framegen::lock_queue();
    original(queue, count, handles);
    framegen::note_commands(queue);
    framegen::unlock_queue();
    framegen::poll();
    framegen::note_submit_hook(armTicksToNs(now() - begin));

    const Observe observe;
    observe->timeline.on_submit(now());
    if (should_trace(EventKind::queue_submit_commands)) {
        observe->trace.push(EventKind::queue_submit_commands, now(), handle_of(queue),
            static_cast<std::uint64_t>(count));
    }
}

void queue_fence_sync(
    Queue* const queue, Sync* const sync, const int condition, const int flags) noexcept {
    const auto original = chained<QueueFenceSync>(Fn::queue_fence_sync);
    framegen::settle();
    framegen::take_back(sync);
    framegen::lock_queue();
    original(queue, sync, condition, flags);
    framegen::unlock_queue();

    const Observe observe;
    observe->timeline.on_fence(now());
    if (should_trace(EventKind::queue_fence_sync)) {
        observe->trace.push(EventKind::queue_fence_sync, now(), handle_of(sync),
            static_cast<std::uint64_t>(condition));
    }
}

void queue_finish(Queue* const queue) noexcept {
    const auto original = chained<QueueFinish>(Fn::queue_finish);
    framegen::settle();
    framegen::lock_queue();
    const std::uint64_t begin = now();
    original(queue);
    framegen::note_queue_finish(armTicksToNs(now() - begin));
    framegen::unlock_queue();
    trace(EventKind::queue_finish, handle_of(queue), 0);
}

void queue_flush(Queue* const queue) noexcept {
    const auto original = chained<QueueFlush>(Fn::queue_flush);
    framegen::lock_queue();
    original(queue);
    framegen::unlock_queue();
    framegen::poll();
}

void window_set_crop(Window* const window, const int x, const int y, const int width, const int height) noexcept {
    framegen::on_crop(window, framegen::CropRect{x, y, width, height});
    // While the upscaler is on, the runtime's crop stays.
    if (!framegen::owns_crop(window)) {
        chained<WindowSetCrop>(Fn::window_set_crop)(window, x, y, width, height);
    }
}

int sync_wait(Sync* const sync, const std::uint64_t timeout_ns) noexcept {
    const std::uint64_t begin = now();
    int result = 0;
    // The sync of the game's acquire while the runtime presents: free with
    // its texture, not with its whole last frame.
    const bool ours = framegen::acquire_wait(sync, timeout_ns, result);
    if (!ours) {
        const auto original = chained<SyncWait>(Fn::sync_wait);
        result = original(sync, timeout_ns);
    }
    const std::uint64_t end = now();
    if (!ours) {
        framegen::note_game_wait(armTicksToNs(end - begin));
        framegen::after_wait(armTicksToNs(end - begin));
    }

    const Observe observe;
    observe->timeline.on_sync_wait(begin, end);
    if (should_trace(EventKind::sync_wait)) {
        observe->trace.push(
            EventKind::sync_wait, begin, handle_of(sync), static_cast<std::uint64_t>(result));
    }
    return result;
}

using DeviceInitialize = int (*)(Device*, const void*);

// Games often look NVN's functions up without a device: the present path is
// set up once the device exists.
int device_initialize(Device* const device, const void* const builder) noexcept;

struct Binding {
    const char* name;
    Fn function;
    void* hook;
};

const std::array<Binding, static_cast<std::size_t>(Fn::count)> g_bindings{
    Binding{"nvnMemoryPoolInitialize", Fn::memory_pool_initialize,
        reinterpret_cast<void*>(&memory_pool_initialize)},
    Binding{"nvnTextureInitialize", Fn::texture_initialize,
        reinterpret_cast<void*>(&texture_initialize)},
    Binding{"nvnWindowBuilderSetTextures", Fn::window_builder_set_textures,
        reinterpret_cast<void*>(&window_builder_set_textures)},
    Binding{"nvnWindowInitialize", Fn::window_initialize,
        reinterpret_cast<void*>(&window_initialize)},
    Binding{"nvnWindowFinalize", Fn::window_finalize, reinterpret_cast<void*>(&window_finalize)},
    Binding{"nvnWindowSetPresentInterval", Fn::window_set_present_interval,
        reinterpret_cast<void*>(&window_set_present_interval)},
    Binding{"nvnWindowSetNumActiveTextures", Fn::window_set_num_active_textures,
        reinterpret_cast<void*>(&window_set_num_active_textures)},
    Binding{"nvnWindowAcquireTexture", Fn::window_acquire_texture,
        reinterpret_cast<void*>(&window_acquire_texture)},
    Binding{"nvnQueuePresentTexture", Fn::queue_present_texture,
        reinterpret_cast<void*>(&queue_present_texture)},
    Binding{"nvnQueueSubmitCommands", Fn::queue_submit_commands,
        reinterpret_cast<void*>(&queue_submit_commands)},
    Binding{"nvnQueueFenceSync", Fn::queue_fence_sync,
        reinterpret_cast<void*>(&queue_fence_sync)},
    Binding{"nvnQueueFinish", Fn::queue_finish, reinterpret_cast<void*>(&queue_finish)},
    Binding{"nvnSyncWait", Fn::sync_wait, reinterpret_cast<void*>(&sync_wait)},
    Binding{"nvnQueueFlush", Fn::queue_flush, reinterpret_cast<void*>(&queue_flush)},
    Binding{"nvnWindowSetCrop", Fn::window_set_crop, reinterpret_cast<void*>(&window_set_crop)},
    Binding{"nvnDeviceInitialize", Fn::device_initialize, reinterpret_cast<void*>(&device_initialize)},
};

// Generation was off when the game started (and nobody asked for lsfg-nx's
// reports): the plugin only watches the game's window for the overlay.
[[nodiscard]] bool only_watching() noexcept {
    return framegen::started_off() && !g_options.reporting_enabled;
}

template <typename T>
void resolve(Device* const device, const char* const name, T& out) noexcept {
    void* const address = g_proc_address(device, name);
    if (address == nullptr) {
        ++g_queries.missing;
        return;
    }
    out = reinterpret_cast<T>(address);
}

// The present path calls the game's functions as the hooks would chain to
// them: what the device hands out behind this plugin (NX-FPS's hooks when
// FPSLocker is installed, then the driver).
void configure_present_path(Device* const device) noexcept {
    link::count(lsfg::protocol::diag_present_path_set);
    const auto get = [device](const char* const name) noexcept { return g_proc_address(device, name); };
    framegen::NvnProcs procs;
    procs.device = device;
    procs.memory_pool_builder_set_defaults = get("nvnMemoryPoolBuilderSetDefaults");
    procs.memory_pool_builder_set_device = get("nvnMemoryPoolBuilderSetDevice");
    procs.memory_pool_builder_set_storage = get("nvnMemoryPoolBuilderSetStorage");
    procs.memory_pool_builder_set_flags = get("nvnMemoryPoolBuilderSetFlags");
    procs.memory_pool_initialize = get("nvnMemoryPoolInitialize");
    procs.memory_pool_finalize = get("nvnMemoryPoolFinalize");
    procs.texture_builder_set_defaults = get("nvnTextureBuilderSetDefaults");
    procs.texture_builder_set_device = get("nvnTextureBuilderSetDevice");
    procs.texture_builder_set_flags = get("nvnTextureBuilderSetFlags");
    procs.texture_builder_set_target = get("nvnTextureBuilderSetTarget");
    procs.texture_builder_set_format = get("nvnTextureBuilderSetFormat");
    procs.texture_builder_set_size_2d = get("nvnTextureBuilderSetSize2D");
    procs.texture_builder_set_stride = get("nvnTextureBuilderSetStride");
    procs.texture_builder_set_storage = get("nvnTextureBuilderSetStorage");
    procs.texture_initialize = get("nvnTextureInitialize");
    procs.texture_finalize = get("nvnTextureFinalize");
    procs.command_buffer_initialize = get("nvnCommandBufferInitialize");
    procs.command_buffer_finalize = get("nvnCommandBufferFinalize");
    procs.command_buffer_add_command_memory = get("nvnCommandBufferAddCommandMemory");
    procs.command_buffer_add_control_memory = get("nvnCommandBufferAddControlMemory");
    procs.command_buffer_begin_recording = get("nvnCommandBufferBeginRecording");
    procs.command_buffer_end_recording = get("nvnCommandBufferEndRecording");
    procs.command_buffer_copy_texture_to_texture = get("nvnCommandBufferCopyTextureToTexture");
    procs.command_buffer_barrier = get("nvnCommandBufferBarrier");
    procs.texture_builder_get_storage_size = get("nvnTextureBuilderGetStorageSize");
    procs.texture_write_texels = get("nvnTextureWriteTexels");
    procs.sync_initialize = get("nvnSyncInitialize");
    procs.sync_finalize = get("nvnSyncFinalize");
    procs.window_set_crop = get("nvnWindowSetCrop");

    framegen::NvnChain chain;
    chain.acquire = reinterpret_cast<WindowAcquireTexture>(get("nvnWindowAcquireTexture"));
    chain.present = reinterpret_cast<QueuePresentTexture>(get("nvnQueuePresentTexture"));
    chain.submit = reinterpret_cast<QueueSubmitCommands>(get("nvnQueueSubmitCommands"));
    chain.fence_sync = reinterpret_cast<QueueFenceSync>(get("nvnQueueFenceSync"));
    chain.sync_wait = reinterpret_cast<SyncWait>(get("nvnSyncWait"));
    chain.set_interval = reinterpret_cast<WindowSetPresentInterval>(get("nvnWindowSetPresentInterval"));
    chain.get_interval = reinterpret_cast<WindowGetPresentInterval>(get("nvnWindowGetPresentInterval"));
    chain.queue_flush = get("nvnQueueFlush");
    chain.queue_wait_sync = get("nvnQueueWaitSync");
    chain.window_set_crop = procs.window_set_crop;
    framegen::configure(procs, chain);
}

void resolve_queries(Device* const device) noexcept {
    g_queries.attempted = true;

    resolve(device, "nvnTextureBuilderGetMemoryPool", g_queries.pool);
    resolve(device, "nvnTextureBuilderGetMemoryOffset", g_queries.offset);
    resolve(device, "nvnTextureBuilderGetStorageSize", g_queries.size);
    resolve(device, "nvnTextureBuilderGetWidth", g_queries.width);
    resolve(device, "nvnTextureBuilderGetHeight", g_queries.height);
    resolve(device, "nvnTextureBuilderGetDepth", g_queries.depth);
    resolve(device, "nvnTextureBuilderGetLevels", g_queries.levels);
    resolve(device, "nvnTextureBuilderGetSamples", g_queries.samples);
    resolve(device, "nvnTextureBuilderGetFormat", g_queries.format);
    resolve(device, "nvnTextureBuilderGetFlags", g_queries.flags);
    resolve(device, "nvnTextureBuilderGetTarget", g_queries.target);
    resolve(device, "nvnTextureBuilderGetStride", g_queries.stride);
    resolve(device, "nvnTextureBuilderGetStorageAlignment", g_queries.alignment);
    resolve(device, "nvnTextureBuilderGetStorageClass", g_queries.storage_class);
    resolve(device, "nvnTextureGetTextureAddress", g_queries.texture_address);
    resolve(device, "nvnMemoryPoolGetBufferAddress", g_queries.pool_address);
    resolve(device, "nvnMemoryPoolMap", g_queries.pool_map);
    resolve(device, "nvnMemoryPoolGetSize", g_queries.pool_size);
    resolve(device, "nvnMemoryPoolGetFlags", g_queries.pool_flags);
    resolve(device, "nvnWindowGetPresentInterval", g_queries.present_interval);
    resolve(device, "nvnWindowGetNumActiveTextures", g_queries.active_textures);
    // Not in every version of the API.
    g_queries.pool_memory
        = reinterpret_cast<MemoryPoolBuilderGetMemory>(g_proc_address(device, "nvnMemoryPoolBuilderGetMemory"));
    g_queries.set_flags
        = reinterpret_cast<TextureBuilderSetFlags>(g_proc_address(device, "nvnTextureBuilderSetFlags"));
    g_queries.builder_active = reinterpret_cast<WindowBuilderSetNumActiveTextures>(
        g_proc_address(device, "nvnWindowBuilderSetNumActiveTextures"));

    report::on_queries_resolved(g_queries.missing);
    configure_present_path(device);
}

int device_initialize(Device* const device, const void* const builder) noexcept {
    const auto original = chained<DeviceInitialize>(Fn::device_initialize);
    const int result = original(device, builder);
    link::count(lsfg::protocol::diag_device_initialized);
    if (result != 0 && device != nullptr && !g_queries.attempted) {
        resolve_queries(device);
    }
    return result;
}

void* device_get_proc_address(Device* const device, const char* const name) noexcept {
    void* const address = g_proc_address(device, name);
    if (name == nullptr) {
        return address;
    }
    link::count(lsfg::protocol::diag_proc_lookups);
    if (device == nullptr) {
        link::count(lsfg::protocol::diag_null_device_lookups);
    }

    if (!g_queries.attempted && device != nullptr) {
        resolve_queries(device);
    }

    if (std::strcmp(name, proc_address_name) == 0) {
        return reinterpret_cast<void*>(&device_get_proc_address);
    }

    for (const Binding& binding : g_bindings) {
        if (std::strcmp(name, binding.name) != 0) {
            continue;
        }
        if (address == nullptr || (only_watching() && !policy::hooked_when_off(binding.name))) {
            return address;
        }

        void*& slot = g_chain[static_cast<std::size_t>(binding.function)];
        if (slot == nullptr) {
            slot = address;
        }
        trace(EventKind::device_get_proc_address, handle_of(device), handle_of(address));
        link::count(lsfg::protocol::diag_functions_hooked);
        return binding.hook;
    }

    return address;
}

void* bootstrap_loader(const char* const name) noexcept {
    // The game starts its graphics: its allocator runs by now. Nothing of its
    // memory for a plugin that builds nothing.
    if (!only_watching()) {
        game_heap::enable();
    }
    void* const address = g_bootstrap(name);
    g_engaged.store(true, std::memory_order_release);
    link::count(lsfg::protocol::diag_bootstrap_calls);
    if (name != nullptr) {
        static bool named = false;
        if (!named) {
            named = true;
            std::array<char, 16> text{};
            std::memcpy(text.data(), name, std::min(std::strlen(name), text.size()));
            for (std::uint32_t word = 0; word < 4; ++word) {
                std::uint32_t value = 0;
                std::memcpy(&value, text.data() + word * 4U, sizeof(value));
                link::set(static_cast<lsfg::protocol::DiagCounter>(lsfg::protocol::diag_bootstrap_name + word), value);
            }
        }
    }

    if (name == nullptr || address == nullptr || std::strcmp(name, proc_address_name) != 0) {
        return address;
    }

    g_proc_address = reinterpret_cast<DeviceGetProcAddress>(address);
    trace(EventKind::bootstrap_loader, 0, handle_of(address));
    runtime_log::line("leaven_nx: the game asked NVN for its functions, hooks engaged");
    link::count(lsfg::protocol::diag_proc_address_hooked);
    return reinterpret_cast<void*>(&device_get_proc_address);
}

} // namespace

ErrorCode install(const Options& options) noexcept {
    g_options = options;
    report::configure(
        options.reporting_enabled, options.verbose_trace, options.report_every);

    if (options.expected_interval_us != 0) {
        const Observe observe;
        observe->timeline.set_expected_interval_us(options.expected_interval_us,
            options.interval_tolerance_us != 0 ? options.interval_tolerance_us
                                               : default_tolerance_us);
    }

    const imports::Sites sites = imports::find(bootstrap_symbol);
    if (sites.empty() || sites.overflow != 0) {
        return ErrorCode::hook_install_failed;
    }

    // Not the slot's value: lazily bound, it is rtld's resolver.
    void* const current = imports::bound_target(bootstrap_symbol);
    if (current == nullptr) {
        return ErrorCode::hook_install_failed;
    }

    g_bootstrap = reinterpret_cast<BootstrapLoader>(current);
    imports::redirect(sites, reinterpret_cast<void*>(&bootstrap_loader));
    return ErrorCode::ok;
}

bool engaged() noexcept {
    return g_engaged.load(std::memory_order_acquire);
}

} // namespace lsfg::plugin::nvn
