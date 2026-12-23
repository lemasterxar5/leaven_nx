// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nvn_bridge.hpp"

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
    if (commands_ready_) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(commands_.bytes.data());
        commands_ready_ = false;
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

std::size_t NvnBridge::slot_bytes(const std::uint32_t width, const std::uint32_t height, const std::uint32_t outputs) noexcept {
    const std::uint32_t stride = align_up(std::uint64_t{width} * 4U, stride_alignment);
    const std::uint32_t image_size = align_up(std::uint64_t{stride} * height, texture_alignment);
    return std::size_t{image_size} * (1U + outputs) + command_memory + control_memory;
}

bool NvnBridge::create(const NvnProcs& procs, const DkDevice dk, const std::uint32_t width, const std::uint32_t height,
    const nvn::Texture* const* const window_textures, const std::uint32_t texture_count, const CropRect crop,
    const char*& why, const std::uint32_t format, const std::uint32_t outputs, const std::uint32_t slots) noexcept {
    destroy();
    if (outputs == 0 || outputs > max_outputs) {
        why = "unexpected output count";
        return false;
    }
    if (slots == 0 || slots > max_slots) {
        why = "unexpected slot count";
        return false;
    }
    output_count_ = outputs;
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
    procs_ = procs;
    dk_ = dk;
    width_ = width;
    height_ = height;
    crop_ = crop;
    window_count_ = texture_count;
    for (std::uint32_t index = 0; index < texture_count; ++index) {
        window_[index] = window_textures[index];
    }

    // One pool: command memory (a slot's worth per slot: each records its
    // copies for every window texture), then each slot's capture and output
    // images.
    stride_ = align_up(std::uint64_t{width} * 4U, stride_alignment);
    const std::uint32_t image_size = align_up(std::uint64_t{stride_} * height, texture_alignment);
    command_bytes_ = command_memory * slots_;
    control_bytes_ = control_memory * slots_;
    const std::uint32_t per_slot = 1U + output_count_;
    for (std::uint32_t slot = 0; slot < slots_; ++slot) {
        captures_[slot].offset = command_bytes_ + slot * per_slot * image_size;
        for (std::uint32_t index = 0; index < output_count_; ++index) {
            outputs_[slot][index].offset = command_bytes_ + (slot * per_slot + 1U + index) * image_size;
        }
    }
    storage_size_ = align_up(
        std::uint64_t{command_bytes_} + std::uint64_t{image_size} * per_slot * slots_, pool_alignment);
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
        if (!make(captures_[slot])) {
            why = "NVN refused a capture image";
            destroy();
            return false;
        }
        for (std::uint32_t index = 0; index < output_count_; ++index) {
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
    if (!record()) {
        why = "the bridge's copies could not be recorded";
        destroy();
        return false;
    }
    valid_ = true;
    return true;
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

bool NvnBridge::set_crop(const CropRect crop) noexcept {
    if (crop == crop_) {
        return true;
    }
    crop_ = crop;
    if (copy_extent(crop.x, crop.width, width_) == copy_width_ && copy_extent(crop.y, crop.height, height_) == copy_height_
        && commands_ready_) {
        return valid_;
    }
    valid_ = record();
    return valid_;
}

bool NvnBridge::record() noexcept {
    if (commands_ready_) {
        fn<CmdFinalize>(procs_.command_buffer_finalize)(commands_.bytes.data());
        commands_ready_ = false;
    }
    void* const commands = commands_.bytes.data();
    commands_ready_ = fn<CmdInitialize>(procs_.command_buffer_initialize)(commands, procs_.device) != 0;
    if (!commands_ready_) {
        return false;
    }
    fn<CmdAddCommandMemory>(procs_.command_buffer_add_command_memory)(commands, pool_.bytes.data(), 0, command_bytes_);
    fn<CmdAddControlMemory>(procs_.command_buffer_add_control_memory)(commands, control_, control_bytes_);

    copy_width_ = copy_extent(crop_.x, crop_.width, width_);
    copy_height_ = copy_extent(crop_.y, crop_.height, height_);
    const CopyRegion whole{0, 0, 0, static_cast<int>(copy_width_), static_cast<int>(copy_height_), 1};
    // With Mako (two outputs) the outputs fill the whole texture and the
    // window shows all of it: their copies take it whole, or a crop smaller
    // than the texture cut the upscaled frames down to it.
    const CopyRegion texture_whole{0, 0, 0, static_cast<int>(width_), static_cast<int>(height_), 1};
    const CopyRegion& out_region = output_count_ > 1U ? texture_whole : whole;
    const auto copy = fn<CmdCopy>(procs_.command_buffer_copy_texture_to_texture);
    for (std::uint32_t texture = 0; texture < window_count_; ++texture) {
        for (std::uint32_t slot = 0; slot < slots_; ++slot) {
            fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
            // The crop and a margin, in steps (copy_extent): a game that
            // changes its resolution as it runs (Pokemon Legends Arceus)
            // changes the crop all the time; the generator is not rebuilt
            // for it, only these copies when the step changes.
            copy(commands, window_[texture], nullptr, &whole, captures_[slot].texture.bytes.data(), nullptr,
                &whole, 0);
            capture_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
            copy(commands, captures_[slot].texture.bytes.data(), nullptr, &whole, window_[texture], nullptr,
                &whole, 0);
            restore_commands_[slot][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            for (std::uint32_t output = 0; output < output_count_; ++output) {
                fn<CmdBegin>(procs_.command_buffer_begin_recording)(commands);
                // Unfiltered, as the capture is copied (the same size needs
                // no filter): the filtered copy out of a pitch-linear image
                // left every row one colour on Batman's window.
                copy(commands, outputs_[slot][output].texture.bytes.data(), nullptr, &out_region, window_[texture],
                    nullptr, &out_region, 0);
                present_commands_[slot][output][texture] = fn<CmdEnd>(procs_.command_buffer_end_recording)(commands);
            }
        }
    }
    return true;
}

} // namespace lsfg::plugin::framegen
