// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nvn_bridge.hpp"

#include <lsfg/common/block_linear.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace lsfg::plugin::framegen {
namespace {

// NVN's values.
constexpr int pool_cpu_uncached = 0x2;
constexpr int pool_gpu_cached = 0x20;
constexpr int texture_flags_linear = 0x10;
constexpr int texture_target_2d = 1;

constexpr std::uint32_t pool_alignment = 0x1000;
constexpr std::uint32_t texture_alignment = 0x10000;
constexpr std::uint32_t stride_alignment = 0x100;
constexpr std::uint32_t command_memory = 0x10000;
constexpr std::uint32_t control_memory = 0x4000;
// Of one turn of NvnBridge::Copies: two copies for each of the window's
// textures at the most, and two more.
constexpr std::uint32_t turn_command_memory = 0x6000;
constexpr std::uint32_t turn_control_memory = 0x2000;
// in_place: the two strips, and the commands of NVN's.
constexpr std::uint32_t strips_memory = 0x10000;
constexpr std::uint32_t strip_command_memory = 0x4000;
static_assert(2U * NvnBridge::strip_row * NvnBridge::strip_height == strips_memory);
constexpr int copy_linear_filter = 1;
constexpr int barrier_invalidate_texture = 0x10;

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
using CmdBarrier = void (*)(void*, int);
using TexBuilderStorageSize = std::size_t (*)(const void*);
using TexWriteTexels = void (*)(const void*, const void*, const CopyRegion*, const void*);
using SyncInitialize = int (*)(void*, nvn::Device*);
using SyncFinalize = void (*)(void*);

template <typename T>
[[nodiscard]] T fn(void* const address) noexcept {
    return reinterpret_cast<T>(address);
}

[[nodiscard]] std::uint32_t align_up(const std::uint64_t value, const std::uint32_t alignment) noexcept {
    return static_cast<std::uint32_t>((value + alignment - 1U) & ~std::uint64_t{alignment - 1U});
}

// Whether two images of width x height, rows stride bytes apart, hold the
// same bytes (those in mask of each texel) on every row_step-th row, read by
// the CPU from uncached memory: aligned 8-byte loads (images 64 KiB and rows
// 256 bytes aligned: whole 8-byte words).
[[nodiscard]] bool same_rows(const std::uint8_t* const a, const std::uint8_t* const b, const std::uint32_t width,
    const std::uint32_t height, const std::uint32_t stride, const std::uint32_t row_step,
    const std::uint32_t mask) noexcept {
    const std::uint64_t wide = (std::uint64_t{mask} << 32U) | mask;
    const std::size_t row_words = (std::size_t{width} * 4U) / 8U;
    for (std::uint32_t y = 0; y < height; y += row_step) {
        const auto* const first = reinterpret_cast<const volatile std::uint64_t*>(a + std::size_t{y} * stride);
        const auto* const second = reinterpret_cast<const volatile std::uint64_t*>(b + std::size_t{y} * stride);
        for (std::size_t word = 0; word < row_words; ++word) {
            if (((first[word] ^ second[word]) & wide) != 0) {
                return false;
            }
        }
        // An odd width's last texel.
        if ((width & 1U) != 0) {
            const auto* const last_a = reinterpret_cast<const volatile std::uint32_t*>(a + std::size_t{y} * stride);
            const auto* const last_b = reinterpret_cast<const volatile std::uint32_t*>(b + std::size_t{y} * stride);
            if (((last_a[width - 1U] ^ last_b[width - 1U]) & mask) != 0) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

bool NvnProcs::complete() const noexcept {
    const std::array<void*, 26> all{memory_pool_builder_set_defaults, memory_pool_builder_set_device,
        memory_pool_builder_set_storage, memory_pool_builder_set_flags, memory_pool_initialize, memory_pool_finalize,
        texture_builder_set_defaults, texture_builder_set_device, texture_builder_set_flags,
        texture_builder_set_target, texture_builder_set_format, texture_builder_set_size_2d,
        texture_builder_set_stride, texture_builder_set_storage, texture_initialize, texture_finalize,
        command_buffer_initialize, command_buffer_finalize, command_buffer_add_command_memory,
        command_buffer_add_control_memory, command_buffer_begin_recording, command_buffer_end_recording,
        command_buffer_copy_texture_to_texture, sync_initialize, sync_finalize, window_set_crop};
    if (device == nullptr) {
        return false;
    }
    for (void* const address : all) {
        if (address == nullptr) {
            return false;
        }
    }
    return true;
}

NvnBridge::~NvnBridge() {
    destroy();
}

void NvnBridge::destroy() noexcept {
    valid_ = false;
    for (std::uint32_t turn = 0; turn < commands_.size(); ++turn) {
        if (commands_ready_[turn]) {
            fn<CmdFinalize>(procs_.command_buffer_finalize)(commands_[turn].bytes.data());
            commands_ready_[turn] = false;
        }
    }
    turn_ = 0;
    for (std::array<Copies, max_sources>& slot : copies_) {
        for (Copies& copies : slot) {
            for (std::uint32_t turn = 0; turn < copies.ready.size(); ++turn) {
                if (copies.ready[turn]) {
                    fn<CmdFinalize>(procs_.command_buffer_finalize)(copies.commands[turn].bytes.data());
                }
            }
            copies = Copies{};
        }
    }
    taken_ = {};
    sources_ = 0;
    if (strip_commands_ready_) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(strip_commands_.bytes.data());
        strip_commands_ready_ = false;
    }
    const auto drop = [this](Shared& shared) {
        if (shared.nvn_ready) {
            fn<TexFinalize>(procs_.texture_finalize)(shared.texture.bytes.data());
            shared.nvn_ready = false;
        }
    };
    for (Shared& capture : captures_) {
        drop(capture);
    }
    for (std::array<Shared, max_outputs>& slot : outputs_) {
        for (Shared& output : slot) {
            drop(output);
        }
    }
    for (Shared& image : scaled_) {
        drop(image);
    }
    for (Shared& image : inputs_) {
        drop(image);
    }
    drop(strip_);
    input_commands_ = {};
    scaled_ready_ = false;
    scaled_shown_ = {};
    scaled_width_ = 0;
    scaled_height_ = 0;
    scaled_commands_ = {};
    drawn_ = no_texture;
    in_place_ = false;
    for (std::uint32_t slot = 0; slot < max_slots; ++slot) {
        if (sync_ready_[slot]) {
            fn<SyncFinalize>(procs_.sync_finalize)(syncs_[slot].bytes.data());
            sync_ready_[slot] = false;
        }
    }
    if (pool_ready_) {
        fn<PoolFinalize>(procs_.memory_pool_finalize)(pool_.bytes.data());
        pool_ready_ = false;
    }
    if (dk_memory_ != nullptr) {
        dkMemBlockDestroy(dk_memory_);
        dk_memory_ = nullptr;
    }
    std::free(control_);
    control_ = nullptr;
    std::free(storage_);
    storage_ = nullptr;
    capture_commands_ = {};
    present_commands_ = {};
    restore_commands_ = {};
}

bool NvnBridge::outputs_same(const std::uint32_t slot, const std::uint32_t a, const std::uint32_t b,
    const std::uint32_t row_step, const std::uint32_t mask) const noexcept {
    if (storage_ == nullptr || slot >= slots_ || a >= output_count_ || b >= output_count_ || row_step == 0) {
        return false;
    }
    const auto* const base = static_cast<const std::uint8_t*>(storage_);
    return same_rows(base + outputs_[slot][a].offset, base + outputs_[slot][b].offset, width_, height_, stride_,
        row_step, mask);
}

bool NvnBridge::output_same_as(const std::uint32_t slot, const std::uint32_t index, const void* const other,
    const std::uint32_t row_step, const std::uint32_t mask) const noexcept {
    if (storage_ == nullptr || other == nullptr || slot >= slots_ || index >= output_count_ || row_step == 0) {
        return false;
    }
    const auto* const base = static_cast<const std::uint8_t*>(storage_);
    return same_rows(base + outputs_[slot][index].offset, static_cast<const std::uint8_t*>(other), width_, height_,
        stride_, row_step, mask);
}

std::uint32_t NvnBridge::output_bytes() const noexcept {
    return valid_ ? align_up(std::uint64_t{stride_} * height_, texture_alignment) : 0U;
}

bool NvnBridge::init_like_output(DkImageLayout& layout, DkImage& image, const DkMemBlock memory) const noexcept {
    if (!valid_ || memory == nullptr || !outputs_rgba8()) {
        return false;
    }
    // make()'s flags for an RGBA8 window's outputs.
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, dk_);
    maker.flags = DkImageFlags_PitchLinear | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine
        | DkImageFlags_UsageLoadStore;
    maker.format = DkImageFormat_RGBA8_Unorm;
    maker.dimensions[0] = width_;
    maker.dimensions[1] = height_;
    maker.pitchStride = stride_;
    dkImageLayoutInitialize(&layout, &maker);
    dkImageInitialize(&image, &layout, memory, 0);
    return true;
}

bool NvnBridge::init_capture_part(const std::uint32_t slot, const std::uint32_t width, const std::uint32_t height,
    DkImage& image) const noexcept {
    if (!valid_ || from_drawn() || slot >= slots_ || width == 0 || height == 0 || width > width_ || height > height_
        || !antialiased_format(format_)) {
        return false;
    }
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, dk_);
    maker.flags = DkImageFlags_PitchLinear | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine
        | DkImageFlags_UsageLoadStore;
    maker.format = DkImageFormat_RGBA8_Unorm;
    maker.dimensions[0] = width;
    maker.dimensions[1] = height;
    maker.pitchStride = stride_;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    dkImageInitialize(&image, &layout, dk_memory_, captures_[slot].offset);
    return true;
}

DkGpuAddr NvnBridge::free_address(const std::uint32_t slot) const noexcept {
    const bool output = first_output_ < output_count_;
    return dkMemBlockGetGpuAddr(dk_memory_) + (output ? outputs_[slot][first_output_].offset : scaled_[slot].offset);
}

std::size_t NvnBridge::free_bytes(const std::uint32_t width, const std::uint32_t height, const std::uint32_t outputs,
    const std::uint32_t scaled_width, const std::uint32_t scaled_height) noexcept {
    const std::size_t scaled = scaled_bytes(scaled_width, scaled_height);
    return images_per_slot(outputs, scaled != 0) > 1U
        ? std::size_t{align_up(std::uint64_t{width} * 4U, stride_alignment)} * height
        : scaled;
}

std::size_t NvnBridge::scaled_bytes(const std::uint32_t width, const std::uint32_t height) noexcept {
    // The tallest blocks take the most.
    return width == 0 || height == 0 ? 0U : align_up(block_linear::size(width * 4U, height, 16), texture_alignment);
}

std::size_t NvnBridge::slot_bytes(const std::uint32_t width, const std::uint32_t height, const std::uint32_t outputs,
    const std::uint32_t scaled_width, const std::uint32_t scaled_height, const bool from_drawn,
    const bool in_place, const std::uint32_t several) noexcept {
    const std::uint32_t stride = align_up(std::uint64_t{width} * 4U, stride_alignment);
    const std::uint32_t image_size = align_up(std::uint64_t{stride} * height, texture_alignment);
    const std::size_t scaled = scaled_bytes(scaled_width, scaled_height);
    if (several != 0) {
        return scaled * (several == 1U ? 1U + input_count : 1U)
            + std::size_t{max_sources} * 2U * (turn_command_memory + turn_control_memory);
    }
    const std::uint32_t images = from_drawn ? 0U : images_per_slot(outputs, scaled != 0);
    return std::size_t{image_size} * images + scaled * (from_drawn ? 1U + input_count : 1U) + command_memory
        + control_memory + (in_place ? strips_memory + 2U * strip_command_memory : 0U);
}

bool NvnBridge::create(const NvnProcs& procs, const DkDevice dk, const std::uint32_t width, const std::uint32_t height,
    const nvn::Texture* const* const window_textures, const std::uint32_t texture_count, const CropRect crop,
    const char*& why, const std::uint32_t format, const std::uint32_t outputs, const std::uint32_t slots,
    const std::uint32_t scaled_width, const std::uint32_t scaled_height, const std::uint32_t drawn,
    const bool in_place) noexcept {
    destroy();
    if (outputs > max_outputs) {
        why = "unexpected output count";
        return false;
    }
    if (slots == 0 || slots > max_slots) {
        why = "unexpected slot count";
        return false;
    }
    output_count_ = outputs;
    scaled_refused_ = false;
    first_output_ = images_per_slot(outputs, scaled_bytes(scaled_width, scaled_height) != 0) == outputs ? 1U : 0U;
    slots_ = slots;
    format_ = format != 0 ? format : nvn_format_rgba8;
    if (!procs.complete()) {
        why = "the game's NVN lacks an entry point the bridge needs";
        return false;
    }
    if (texture_count == 0 || texture_count > max_window_textures || width == 0 || height == 0) {
        why = "unexpected window";
        return false;
    }
    // Alone in the window there is nothing to scale it into, nor maybe a
    // texture of the game's own.
    const bool scales = outputs == 1U && scaled_bytes(scaled_width, scaled_height) != 0;
    const std::uint32_t sources = drawn != no_texture ? texture_count - std::min(drawn, texture_count) : 0U;
    if (drawn != no_texture
        && (sources > (scales && !in_place ? max_sources : 1U) || (sources > 1U && sources <= slots)
            || !(drawn < texture_count ? scales || (in_place && outputs == 0U) : in_place && outputs == 0U))) {
        why = "no image to scale the game's texture into";
        return false;
    }
    drawn_ = drawn;
    sources_ = sources;
    in_place_ = in_place && drawn != no_texture;
    procs_ = procs;
    dk_ = dk;
    width_ = width;
    height_ = height;
    crop_ = crop;
    back_width_ = 0;
    back_height_ = 0;
    window_count_ = texture_count;
    for (std::uint32_t index = 0; index < texture_count; ++index) {
        window_[index] = window_textures[index];
    }

    // One pool: command memory (a slot's worth per slot: each records its
    // copies for every window texture), then each slot's capture and output
    // images.
    stride_ = align_up(std::uint64_t{width} * 4U, stride_alignment);
    const std::uint32_t image_size = align_up(std::uint64_t{stride_} * height, texture_alignment);
    command_bytes_ = several() ? turn_command_memory * 2U * sources_ * slots_ : command_memory * slots_;
    control_bytes_ = several() ? turn_control_memory * 2U * sources_ * slots_
                               : control_memory * slots_ + (in_place_ ? strip_command_memory : 0U);
    const std::uint32_t per_slot = from_drawn() ? 0U : 1U + output_count_ - first_output_;
    for (std::uint32_t slot = 0; slot < slots_; ++slot) {
        captures_[slot].offset = command_bytes_ + slot * per_slot * image_size;
        for (std::uint32_t index = first_output_; index < output_count_; ++index) {
            outputs_[slot][index].offset = command_bytes_ + (slot * per_slot + 1U + index - first_output_) * image_size;
        }
    }
    scaled_width_ = scaled_width;
    scaled_height_ = scaled_height;
    const std::uint64_t images_end = std::uint64_t{command_bytes_} + std::uint64_t{image_size} * per_slot * slots_;
    const std::size_t scaled_size = scaled_bytes(scaled_width, scaled_height);
    for (std::uint32_t slot = 0; slot < slots_; ++slot) {
        scaled_[slot].offset = static_cast<std::uint32_t>(images_end + slot * scaled_size);
    }
    for (std::uint32_t index = 0; index < input_count; ++index) {
        inputs_[index].offset = static_cast<std::uint32_t>(images_end + (slots_ + index) * scaled_size);
    }
    const std::uint64_t scaled_end
        = images_end + std::uint64_t{scaled_size} * (slots_ + (has_inputs() ? input_count : 0U));
    strips_offset_ = static_cast<std::uint32_t>(scaled_end);
    strip_.offset = strips_offset_;
    storage_size_
        = align_up(scaled_end + (in_place_ ? strips_memory + strip_command_memory : 0U), pool_alignment);
    storage_ = std::aligned_alloc(texture_alignment, storage_size_);
    control_ = std::aligned_alloc(16, control_bytes_);
    if (storage_ == nullptr || control_ == nullptr) {
        why = "no memory for the shared images";
        destroy();
        return false;
    }
    std::memset(storage_, 0, storage_size_);

    NvnObject builder;
    fn<PoolBuilderDefaults>(procs_.memory_pool_builder_set_defaults)(builder.bytes.data());
    fn<PoolBuilderDevice>(procs_.memory_pool_builder_set_device)(builder.bytes.data(), procs_.device);
    fn<PoolBuilderStorage>(procs_.memory_pool_builder_set_storage)(builder.bytes.data(), storage_, storage_size_);
    fn<PoolBuilderFlags>(procs_.memory_pool_builder_set_flags)(builder.bytes.data(), pool_cpu_uncached | pool_gpu_cached);
    pool_ready_ = fn<PoolInitialize>(procs_.memory_pool_initialize)(pool_.bytes.data(), builder.bytes.data()) != 0;
    if (!pool_ready_) {
        why = "NVN refused the shared pool";
        destroy();
        return false;
    }

    // deko3d maps the same pages.
    DkMemBlockMaker block;
    dkMemBlockMakerDefaults(&block, dk_, static_cast<std::uint32_t>(storage_size_));
    block.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    block.storage = storage_;
    dk_memory_ = dkMemBlockCreate(&block);
    if (dk_memory_ == nullptr) {
        why = "deko3d could not map the shared pool";
        destroy();
        return false;
    }

    const auto make = [this, width, height](Shared& shared) {
        NvnObject texture_builder;
        void* const tb = texture_builder.bytes.data();
        fn<TexBuilderDefaults>(procs_.texture_builder_set_defaults)(tb);
        fn<TexBuilderDevice>(procs_.texture_builder_set_device)(tb, procs_.device);
        fn<TexBuilderInt>(procs_.texture_builder_set_flags)(tb, texture_flags_linear);
        fn<TexBuilderInt>(procs_.texture_builder_set_target)(tb, texture_target_2d);
        fn<TexBuilderInt>(procs_.texture_builder_set_format)(tb, static_cast<int>(format_));
        fn<TexBuilderSize2D>(procs_.texture_builder_set_size_2d)(tb, static_cast<int>(width), static_cast<int>(height));
        fn<TexBuilderStride>(procs_.texture_builder_set_stride)(tb, static_cast<std::ptrdiff_t>(stride_));
        fn<TexBuilderStorage>(procs_.texture_builder_set_storage)(tb, pool_.bytes.data(), static_cast<std::ptrdiff_t>(shared.offset));
        shared.nvn_ready = fn<TexInitialize>(procs_.texture_initialize)(shared.texture.bytes.data(), tb) != 0;
        if (!shared.nvn_ready) {
            return false;
        }
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, dk_);
        // RGBA8 outputs take Mako's stores (deko3d only checks the format can
        // take them: a pitch-linear layout is the same with the flag).
        maker.flags = DkImageFlags_PitchLinear | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine
            | (format_ == nvn_format_rgba8 ? static_cast<std::uint32_t>(DkImageFlags_UsageLoadStore) : 0U);
        // deko3d reads the same bytes in the window's channel order: NVN's
        // 154 is BGRX8 (Batman), 155 BGRA8. Read as RGBA8, red and blue
        // reached LSFG swapped, and its motion estimate suffered; renut
        // converts BGRA8 to RGBA8 before the chain for the same reason.
        maker.format = format_ == nvn_format_bgrx8 ? DkImageFormat_BGRX8_Unorm
                       : format_ == nvn_format_bgra8 ? DkImageFormat_BGRA8_Unorm
                                                     : DkImageFormat_RGBA8_Unorm;
        maker.dimensions[0] = width;
        maker.dimensions[1] = height;
        maker.pitchStride = stride_;
        dkImageLayoutInitialize(&shared.layout, &maker);
        dkImageInitialize(&shared.image, &shared.layout, dk_memory_, shared.offset);
        // BGRX8 and BGRA8: the same bytes as an RGBA8 image as well, with the
        // flags an RGBA8 window's outputs have. Mako's store of a pixel in B,
        // G, R order puts each byte where the window's format reads it.
        if (outputs_bgr()) {
            maker.flags |= DkImageFlags_UsageLoadStore;
            maker.format = DkImageFormat_RGBA8_Unorm;
            dkImageLayoutInitialize(&shared.store_layout, &maker);
            dkImageInitialize(&shared.store_image, &shared.store_layout, dk_memory_, shared.offset);
        }
        return true;
    };
    for (std::uint32_t slot = 0; slot < slots_; ++slot) {
        if (!from_drawn() && !make(captures_[slot])) {
            why = "NVN refused a capture image";
            destroy();
            return false;
        }
        for (std::uint32_t index = first_output_; index < output_count_; ++index) {
            if (!make(outputs_[slot][index])) {
                why = "NVN refused an output image";
                destroy();
                return false;
            }
        }
        sync_ready_[slot] = fn<SyncInitialize>(procs_.sync_initialize)(syncs_[slot].bytes.data(), procs_.device) != 0;
        if (!sync_ready_[slot]) {
            why = "NVN refused the bridge's sync";
            destroy();
            return false;
        }
    }
    if (scaled_size != 0 && !make_scaled()) {
        why = "NVN lays the scaled image out in another way";
        scaled_refused_ = true;
        destroy();
        return false;
    }
    scaled_ready_ = scaled_size != 0;
    if (in_place_ && !make_strip()) {
        why = "NVN refused the strip of the window's texture";
        destroy();
        return false;
    }
    // Of several textures', each frame's are as it comes (take).
    if (!several() && !record()) {
        why = "the bridge's copies could not be recorded";
        destroy();
        return false;
    }
    valid_ = true;
    return true;
}

bool NvnBridge::make_strip() noexcept {
    NvnObject builder;
    void* const tb = builder.bytes.data();
    fn<TexBuilderDefaults>(procs_.texture_builder_set_defaults)(tb);
    fn<TexBuilderDevice>(procs_.texture_builder_set_device)(tb, procs_.device);
    fn<TexBuilderInt>(procs_.texture_builder_set_flags)(tb, texture_flags_linear);
    fn<TexBuilderInt>(procs_.texture_builder_set_target)(tb, texture_target_2d);
    fn<TexBuilderInt>(procs_.texture_builder_set_format)(tb, static_cast<int>(format_));
    fn<TexBuilderSize2D>(procs_.texture_builder_set_size_2d)(
        tb, static_cast<int>(strip_width), static_cast<int>(strip_height));
    fn<TexBuilderStride>(procs_.texture_builder_set_stride)(tb, static_cast<std::ptrdiff_t>(strip_row));
    fn<TexBuilderStorage>(procs_.texture_builder_set_storage)(
        tb, pool_.bytes.data(), static_cast<std::ptrdiff_t>(strip_.offset));
    strip_.nvn_ready = fn<TexInitialize>(procs_.texture_initialize)(strip_.texture.bytes.data(), tb) != 0;
    return strip_.nvn_ready;
}

std::uint64_t NvnBridge::strip_from(
    const std::uint32_t texture, const std::uint32_t x, const std::uint32_t y) noexcept {
    if (!valid_ || !in_place_ || texture >= window_count_) {
        return 0;
    }
    // The last one's copy is done: one frame in flight.
    void* const commands = strip_commands_.bytes.data();
    if (strip_commands_ready_) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(commands);
    }
    strip_commands_ready_ = fn<CmdInitialize>(procs_.command_buffer_initialize)(commands, procs_.device) != 0;
    if (!strip_commands_ready_) {
        return 0;
    }
    fn<CmdAddCommandMemory>(procs_.command_buffer_add_command_memory)(commands, pool_.bytes.data(),
        static_cast<std::ptrdiff_t>(strips_offset_ + strips_memory), strip_command_memory);
    fn<CmdAddControlMemory>(procs_.command_buffer_add_control_memory)(
        commands, static_cast<std::byte*>(control_) + control_memory * slots_, strip_command_memory);
    const CopyRegion from{static_cast<int>(x), static_cast<int>(y), 0, static_cast<int>(strip_width),
        static_cast<int>(strip_height), 1};
    const CopyRegion to{0, 0, 0, static_cast<int>(strip_width), static_cast<int>(strip_height), 1};
    fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
    if (procs_.command_buffer_barrier != nullptr) {
        fn<CmdBarrier>(procs_.command_buffer_barrier)(commands, barrier_invalidate_texture);
    }
    fn<CmdCopy>(procs_.command_buffer_copy_texture_to_texture)(
        commands, window_[texture], nullptr, &from, strip_.texture.bytes.data(), nullptr, &to, 0);
    return fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
}

WindowImages::Seen NvnBridge::strips_seen() const noexcept {
    // The colours alone: of a format without an alpha the copy may leave any.
    constexpr std::uint64_t colours = 0x00FFFFFF00FFFFFFULL;
    constexpr std::uint32_t words = strip_row / 8U;
    constexpr std::uint32_t half = strip_height / 2U;
    constexpr std::uint32_t row_step = 5;
    const auto* const nvn = reinterpret_cast<const volatile std::uint64_t*>(
        static_cast<const std::uint8_t*>(storage_) + strips_offset_);
    const auto* const deko = nvn + std::size_t{words} * strip_height;
    std::uint32_t seen = 0;
    std::uint32_t varied = 0;
    for (std::uint32_t y = 0; y < half; y += row_step) {
        for (std::uint32_t word = 0; word < words; ++word) {
            const std::uint32_t at = y * words + word;
            const std::uint64_t upper = nvn[at] & colours;
            const std::uint64_t lower = nvn[at + half * words] & colours;
            if ((deko[at] & colours) != upper || (deko[at + half * words] & colours) != lower) {
                return WindowImages::Seen::differs;
            }
            ++seen;
            varied += upper != lower ? 1U : 0U;
        }
    }
    // Laid out in any other way, what is 64 rows apart would be in its place.
    return varied * 8U >= seen ? WindowImages::Seen::same : WindowImages::Seen::flat;
}

bool NvnBridge::make_scaled() noexcept {
    if (procs_.texture_builder_get_storage_size == nullptr || procs_.texture_write_texels == nullptr) {
        return false;
    }
    const std::uint32_t row_bytes = scaled_width_ * 4U;
    const std::size_t room = scaled_bytes(scaled_width_, scaled_height_);
    // A scaled image per slot and the two inputs, when they are here: all alike.
    std::array<Shared*, max_slots + input_count> images{};
    std::uint32_t count = 0;
    for (std::uint32_t slot = 0; slot < slots_; ++slot) {
        images[count++] = &scaled_[slot];
    }
    for (std::uint32_t index = 0; has_inputs() && index < input_count; ++index) {
        images[count++] = &inputs_[index];
    }
    for (std::uint32_t index = 0; index < count; ++index) {
        Shared& shared = *images[index];
        NvnObject builder;
        void* const tb = builder.bytes.data();
        fn<TexBuilderDefaults>(procs_.texture_builder_set_defaults)(tb);
        fn<TexBuilderDevice>(procs_.texture_builder_set_device)(tb, procs_.device);
        fn<TexBuilderInt>(procs_.texture_builder_set_target)(tb, texture_target_2d);
        fn<TexBuilderInt>(procs_.texture_builder_set_format)(tb, static_cast<int>(format_));
        fn<TexBuilderSize2D>(procs_.texture_builder_set_size_2d)(tb, static_cast<int>(scaled_width_),
            static_cast<int>(scaled_height_));
        if (fn<TexBuilderStorageSize>(procs_.texture_builder_get_storage_size)(tb) > room) {
            return false;
        }
        fn<TexBuilderStorage>(procs_.texture_builder_set_storage)(tb, pool_.bytes.data(),
            static_cast<std::ptrdiff_t>(shared.offset));
        shared.nvn_ready = fn<TexInitialize>(procs_.texture_initialize)(shared.texture.bytes.data(), tb) != 0;
        if (!shared.nvn_ready) {
            return false;
        }
    }
    // Where NVN puts each texel, seen rather than assumed: strips of texels
    // that all differ, written by NVN's CPU copy, looked for in memory (CPU
    // uncached) with every block height until one holds them all.
    constexpr std::uint32_t strip = 8;
    auto* const texels = static_cast<std::uint32_t*>(std::malloc(std::size_t{row_bytes} * strip));
    if (texels == nullptr) {
        return false;
    }
    const auto mark = [](const std::uint32_t x, const std::uint32_t y) noexcept {
        return 0x80000000U | (y << 16U) | x;
    };
    std::uint32_t possible = 0x1F;  // bit n: blocks of 1 << n GOBs
    for (std::uint32_t y = 0; y + strip <= scaled_height_ && possible != 0; y += strip * 7U) {
        for (std::uint32_t row = 0; row < strip; ++row) {
            for (std::uint32_t x = 0; x < scaled_width_; ++x) {
                texels[row * scaled_width_ + x] = mark(x, y + row);
            }
        }
        const CopyRegion region{0, static_cast<int>(y), 0, static_cast<int>(scaled_width_), static_cast<int>(strip), 1};
        fn<TexWriteTexels>(procs_.texture_write_texels)(scaled_[0].texture.bytes.data(), nullptr, &region, texels);
        __asm__ volatile("dsb ish" ::: "memory");
        const auto* const image = static_cast<const std::uint8_t*>(storage_) + scaled_[0].offset;
        for (std::uint32_t shift = 0; shift < 5; ++shift) {
            for (std::uint32_t row = 0; row < strip && (possible & (1U << shift)) != 0; ++row) {
                for (std::uint32_t x = 0; x < scaled_width_; ++x) {
                    const std::size_t at = block_linear::offset(x * 4U, y + row, row_bytes, 1U << shift);
                    if (*reinterpret_cast<const volatile std::uint32_t*>(image + at) != mark(x, y + row)) {
                        possible &= ~(1U << shift);
                        break;
                    }
                }
            }
        }
    }
    std::free(texels);
    // One height, and only one: the image is tall enough to tell them apart.
    if (possible == 0 || (possible & (possible - 1U)) != 0) {
        return false;
    }
    const auto shift = static_cast<std::uint32_t>(__builtin_ctz(possible));
    scaled_gobs_ = 1U << shift;
    for (std::uint32_t index = 0; index < count; ++index) {
        Shared& shared = *images[index];
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, dk_);
        // LSFG's light form draws into the scaled ones: flags deko3d only
        // checks, the layout is the same.
        maker.flags = DkImageFlags_BlockLinear | DkImageFlags_CustomTileSize | DkImageFlags_UsageLoadStore
            | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
        // The window's bytes, whatever its format makes of them (sRGB).
        maker.format = DkImageFormat_RGBA8_Unorm;
        maker.dimensions[0] = scaled_width_;
        maker.dimensions[1] = scaled_height_;
        maker.tileSize = static_cast<DkTileSize>(DkTileSize_OneGob + shift);
        dkImageLayoutInitialize(&shared.layout, &maker);
        if (dkImageLayoutGetSize(&shared.layout) > room) {
            return false;
        }
        dkImageInitialize(&shared.image, &shared.layout, dk_memory_, shared.offset);
    }
    return true;
}

std::uint32_t NvnBridge::scaled_texel(const std::uint32_t slot, const std::uint32_t x, const std::uint32_t y) const noexcept {
    if (storage_ == nullptr || x >= width_ || y >= height_) {
        return 0;
    }
    const std::size_t at = block_linear::offset(
        x * scaled_width_ / width_ * 4U, y * scaled_height_ / height_, scaled_width_ * 4U, scaled_gobs_);
    return *reinterpret_cast<const volatile std::uint32_t*>(
        static_cast<const std::uint8_t*>(storage_) + scaled_[slot].offset + at);
}

namespace {

// The copies' extent for a crop: past its right and bottom edges by what
// the filters reading it can reach (bilinear one texel, Mako a few), in
// steps of 64 so a dynamic resolution records them again rarely. Texels
// beyond are never read and never shown (the window shows the crop).
constexpr std::uint32_t copy_margin = 16;
constexpr std::uint32_t copy_step = 64;

} // namespace

std::uint32_t copy_extent(const std::int32_t origin, const std::int32_t size, const std::uint32_t whole) noexcept {
    if (size <= 0 || origin < 0) {
        return whole;
    }
    const std::uint64_t end = std::uint64_t{static_cast<std::uint32_t>(origin)} + static_cast<std::uint32_t>(size) + copy_margin;
    const std::uint64_t stepped = (end + copy_step - 1U) / copy_step * copy_step;
    return stepped >= whole ? whole : static_cast<std::uint32_t>(stepped);
}

CropRect crop_covering(const std::uint32_t width, const std::uint32_t height) noexcept {
    const auto size = [](const std::uint32_t extent) noexcept {
        return static_cast<std::int32_t>(extent > copy_margin ? extent - copy_margin : extent);
    };
    return CropRect{0, 0, size(width), size(height)};
}

bool NvnBridge::set_crop(
    const CropRect crop, const std::uint32_t back_width, const std::uint32_t back_height) noexcept {
    const bool same_back = back_width == back_width_ && back_height == back_height_;
    if (crop == crop_ && same_back) {
        return true;
    }
    crop_ = crop;
    back_width_ = back_width;
    back_height_ = back_height;
    // From the drawn texture they take exactly what the window shows, not
    // that and a margin.
    if (!from_drawn() && same_back && copy_extent(crop.x, crop.width, width_) == copy_width_
        && copy_extent(crop.y, crop.height, height_) == copy_height_ && commands_ready_[turn_]) {
        return valid_;
    }
    valid_ = record();
    return valid_;
}

CropRect NvnBridge::shown_rect() const noexcept {
    const bool fits = crop_.x >= 0 && crop_.y >= 0 && crop_.width > 0 && crop_.height > 0
        && std::int64_t{crop_.x} + crop_.width <= std::int64_t{width_}
        && std::int64_t{crop_.y} + crop_.height <= std::int64_t{height_};
    return fits ? crop_ : CropRect{0, 0, static_cast<std::int32_t>(width_), static_cast<std::int32_t>(height_)};
}

bool NvnBridge::record() noexcept {
    // From the drawn texture the copies are recorded again between frames,
    // when the crop changes, and the last pair's may still be on the queue:
    // in turns in two halves of the memory. What the other half was last
    // used for is done by then: the capture of the frame after it was.
    const std::uint32_t parts = from_drawn() ? 2U : 1U;
    turn_ = (turn_ + 1U) % parts;
    if (commands_ready_[turn_]) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(commands_[turn_].bytes.data());
        commands_ready_[turn_] = false;
    }
    void* const commands = commands_[turn_].bytes.data();
    commands_ready_[turn_] = fn<CmdInitialize>(procs_.command_buffer_initialize)(commands, procs_.device) != 0;
    if (!commands_ready_[turn_]) {
        return false;
    }
    const std::uint32_t command_part = command_bytes_ / parts;
    const std::uint32_t control_part = control_memory * slots_ / parts;
    fn<CmdAddCommandMemory>(procs_.command_buffer_add_command_memory)(commands, pool_.bytes.data(),
        static_cast<std::ptrdiff_t>(turn_ * command_part), command_part);
    fn<CmdAddControlMemory>(procs_.command_buffer_add_control_memory)(commands,
        static_cast<std::byte*>(control_) + turn_ * control_part, control_part);

    // From the drawn texture: what the window shows of it, scaled to the
    // generator's input, and the generated frame over the same rectangle.
    const CropRect seen = shown_rect();
    const CopyRegion seen_region{seen.x, seen.y, 0, seen.width, seen.height, 1};
    const CropRect& reached = from_drawn() ? seen : crop_;
    copy_width_ = copy_extent(reached.x, reached.width, width_);
    copy_height_ = copy_extent(reached.y, reached.height, height_);
    const CopyRegion whole{0, 0, 0, static_cast<int>(copy_width_), static_cast<int>(copy_height_), 1};
    const CopyRegion back{0, 0, 0, static_cast<int>(std::min(std::max(copy_width_, back_width_), width_)),
        static_cast<int>(std::min(std::max(copy_height_, back_height_), height_)), 1};
    // With Mako (two outputs) the outputs fill the whole texture and the
    // window shows all of it: their copies take it whole, or a crop smaller
    // than the texture cut the upscaled frames down to it.
    const CopyRegion texture_whole{0, 0, 0, static_cast<int>(width_), static_cast<int>(height_), 1};
    const CopyRegion& out_region = output_count_ > 1U ? texture_whole : whole;
    const CopyRegion scaled_whole{0, 0, 0, static_cast<int>(scaled_width_), static_cast<int>(scaled_height_), 1};
    const auto copy = fn<CmdCopy>(procs_.command_buffer_copy_texture_to_texture);
    // The game draws every frame into the same texture: nothing of the last
    // one's texels, which these copies read.
    const auto fresh = [this, commands]() noexcept {
        if (procs_.command_buffer_barrier != nullptr) {
            fn<CmdBarrier>(procs_.command_buffer_barrier)(commands, barrier_invalidate_texture);
        }
    };
    if (from_drawn() && scaled_ready_) {
        for (std::uint32_t index = 0; index < input_count; ++index) {
            fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
            fresh();
            copy(commands, window_[drawn_], nullptr, &seen_region, inputs_[index].texture.bytes.data(), nullptr,
                &scaled_whole, copy_linear_filter);
            input_commands_[index] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
        }
    }
    for (std::uint32_t texture = 0; texture < window_count_; ++texture) {
        // The game's own texture is no window texture: nothing goes into it.
        // Nor into any when the game draws into the window's.
        if (texture == drawn_ || drawn_ == window_count_) {
            continue;
        }
        for (std::uint32_t slot = 0; slot < slots_; ++slot) {
            fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
            if (from_drawn()) {
                fresh();
                copy(commands, window_[drawn_], nullptr, &back, window_[texture], nullptr, &back, 0);
                restore_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
                if (scaled_ready_) {
                    record_scaled(commands, slot, texture, seen);
                }
                continue;
            }
            // The crop and a margin, in steps (copy_extent): a game that
            // changes its resolution as it runs (Pokemon Legends Arceus)
            // changes the crop all the time; the generator is not rebuilt
            // for it, only these copies when the step changes.
            copy(commands, window_[texture], nullptr, &whole, captures_[slot].texture.bytes.data(), nullptr,
                &whole, 0);
            capture_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
            copy(commands, captures_[slot].texture.bytes.data(), nullptr, &back, window_[texture], nullptr,
                &back, 0);
            restore_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            for (std::uint32_t output = first_output_; output < output_count_; ++output) {
                fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
                // Unfiltered, as the capture is copied (the same size needs
                // no filter): the filtered copy out of a pitch-linear image
                // left every row one colour on Batman's window.
                copy(commands, outputs_[slot][output].texture.bytes.data(), nullptr, &out_region, window_[texture],
                    nullptr, &out_region, 0);
                present_commands_[slot][output][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            }
            if (scaled_ready_) {
                record_scaled(commands, slot, texture,
                    CropRect{0, 0, static_cast<std::int32_t>(width_), static_cast<std::int32_t>(height_)});
            }
        }
    }
    return true;
}

void NvnBridge::record_scaled(void* const commands, const std::uint32_t slot, const std::uint32_t texture,
    const CropRect to) noexcept {
    const CopyRegion from{0, 0, 0, static_cast<int>(scaled_width_), static_cast<int>(scaled_height_), 1};
    const CopyRegion region{to.x, to.y, 0, to.width, to.height, 1};
    fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
    // Written by deko3d: nothing of the last frame's texels.
    if (procs_.command_buffer_barrier != nullptr) {
        fn<CmdBarrier>(procs_.command_buffer_barrier)(commands, barrier_invalidate_texture);
    }
    fn<CmdCopy>(procs_.command_buffer_copy_texture_to_texture)(commands, scaled_[slot].texture.bytes.data(), nullptr,
        &from, window_[texture], nullptr, &region, copy_linear_filter);
    scaled_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
}

bool NvnBridge::take(const std::uint32_t slot, const std::uint32_t texture, const CropRect crop,
    const bool at_crop) noexcept {
    if (!valid_ || !several() || slot >= slots_ || texture < drawn_ || texture - drawn_ >= sources_) {
        return false;
    }
    crop_ = crop;
    taken_[slot] = texture - drawn_;
    Copies& copies = copies_[slot][taken_[slot]];
    if (copies.ready[copies.turn] && copies.crop == crop && copies.at_crop == at_crop) {
        return true;
    }
    copies.at_crop = at_crop;
    return record_copies(slot, taken_[slot]);
}

bool NvnBridge::record_copies(const std::uint32_t slot, const std::uint32_t source) noexcept {
    Copies& copies = copies_[slot][source];
    copies.turn ^= 1U;
    void* const commands = copies.commands[copies.turn].bytes.data();
    if (copies.ready[copies.turn]) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(commands);
    }
    copies.ready[copies.turn] = fn<CmdInitialize>(procs_.command_buffer_initialize)(commands, procs_.device) != 0;
    if (!copies.ready[copies.turn]) {
        return false;
    }
    const std::uint32_t place = (slot * sources_ + source) * 2U + copies.turn;
    fn<CmdAddCommandMemory>(procs_.command_buffer_add_command_memory)(commands, pool_.bytes.data(),
        static_cast<std::ptrdiff_t>(place * turn_command_memory), turn_command_memory);
    fn<CmdAddControlMemory>(procs_.command_buffer_add_control_memory)(
        commands, static_cast<std::byte*>(control_) + place * turn_control_memory, turn_control_memory);

    copies.crop = crop_;
    const CropRect seen = shown_rect();
    const auto seen_width = static_cast<std::uint32_t>(seen.width);
    const auto seen_height = static_cast<std::uint32_t>(seen.height);
    const bool fits = copies.at_crop && seen_width <= scaled_width_ && seen_height <= scaled_height_;
    copies.part_width = fits ? seen_width : scaled_width_;
    copies.part_height = fits ? seen_height : scaled_height_;
    const auto region = [](const std::int32_t x, const std::int32_t y, const std::uint32_t width,
                            const std::uint32_t height) noexcept {
        return CopyRegion{x, y, 0, static_cast<int>(width), static_cast<int>(height), 1};
    };
    const CopyRegion seen_region = region(seen.x, seen.y, seen_width, seen_height);
    const CopyRegion scaled_whole = region(0, 0, scaled_width_, scaled_height_);
    const CopyRegion scaled_part = region(0, 0, copies.part_width, copies.part_height);
    const CopyRegion back
        = region(0, 0, copy_extent(seen.x, seen.width, width_), copy_extent(seen.y, seen.height, height_));
    // Nothing of what was in the texture before: the game draws into it every
    // few frames, and deko3d into the scaled one.
    const auto copy = [this, commands](const void* const from, const CopyRegion& from_region, const void* const to,
                          const CopyRegion& to_region) noexcept {
        const bool same = from_region.width == to_region.width && from_region.height == to_region.height;
        fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
        if (procs_.command_buffer_barrier != nullptr) {
            fn<CmdBarrier>(procs_.command_buffer_barrier)(commands, barrier_invalidate_texture);
        }
        fn<CmdCopy>(procs_.command_buffer_copy_texture_to_texture)(
            commands, from, nullptr, &from_region, to, nullptr, &to_region, same ? 0 : copy_linear_filter);
        return fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
    };
    const nvn::Texture* const drawn = window_[drawn_ + source];
    const void* const scaled = scaled_[slot].texture.bytes.data();
    if (has_inputs()) {
        for (std::uint32_t index = 0; index < input_count; ++index) {
            copies.inputs[index] = copy(drawn, seen_region, inputs_[index].texture.bytes.data(), scaled_whole);
        }
    } else {
        copies.inputs.fill(copy(drawn, seen_region, scaled, scaled_whole));
    }
    for (std::uint32_t texture = 0; texture < drawn_; ++texture) {
        copies.restore[texture] = copy(drawn, back, window_[texture], back);
        copies.scaled[texture] = copy(scaled, scaled_part, window_[texture], seen_region);
    }
    return true;
}

} // namespace lsfg::plugin::framegen
