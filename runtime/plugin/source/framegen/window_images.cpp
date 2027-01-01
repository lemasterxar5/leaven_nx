// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "window_images.hpp"

#include "nvn_bridge.hpp"

#include <lsfg/common/block_linear.hpp>

#include <switch.h>

#include <algorithm>

namespace lsfg::plugin::framegen {
namespace {

// NVN's values.
constexpr std::uint32_t texture_flags_display = 0x1;
constexpr std::uint32_t texture_flags_image = 0x4;
constexpr std::uint32_t pool_gpu_no_access = 0x8;
constexpr std::uint32_t pool_gpu_uncached = 0x10;
constexpr std::uint32_t pool_virtual = 0x200;

constexpr std::uint64_t page = 0x1000;
constexpr std::uint32_t big_page = 0x10000;

// The tallest blocks with which the texture takes what NVN says and no more,
// no taller than most: 0, none.
[[nodiscard]] std::uint32_t gobs_within(
    const std::uint32_t width, const std::uint32_t height, const std::uint64_t bytes, const std::uint32_t most) noexcept {
    for (std::uint32_t gobs = most; gobs != 0; gobs /= 2U) {
        if (block_linear::size(width * 4U, height, gobs) <= bytes) {
            return gobs;
        }
    }
    return 0;
}

// deko3d ends the game when memory cannot be mapped: tried before it does.
[[nodiscard]] bool memory_maps(void* const memory, const std::uint32_t size) noexcept {
    NvMap map{};
    const bool mapped = R_SUCCEEDED(nvMapCreate(&map, memory, size, big_page, NvKind_Pitch, true));
    if (mapped) {
        nvMapClose(&map);
    }
    return mapped;
}

} // namespace

WindowImages::~WindowImages() {
    for (Map& map : maps_) {
        if (map.memory != nullptr) {
            dkMemBlockDestroy(map.memory);
        }
    }
}

bool WindowImages::can_map(const instrument::TextureRecord& texture) noexcept {
    return texture.valid() && texture.pool_memory != 0 && texture.width != 0 && texture.height != 0
        && texture.samples <= 1U && texture.depth <= 1U && texture.levels <= 1U
        && (texture.flags & ~(texture_flags_display | texture_flags_image)) == 0
        && (texture.pool_flags & (pool_gpu_no_access | pool_virtual)) == 0
        && NvnBridge::antialiased_format(texture.format)
        && (texture.storage_offset % block_linear::gob_bytes) == 0
        && (texture.pool_size == 0 || texture.storage_offset + texture.storage_size <= texture.pool_size)
        && gobs_within(texture.width, texture.height, texture.storage_size, 16U) != 0;
}

bool WindowImages::create(const DkDevice device, const std::span<const instrument::TextureRecord> textures) noexcept {
    if (device_ != nullptr || textures.size() > max_textures) {
        return false;
    }
    device_ = device;
    for (std::uint32_t index = 0; index < textures.size(); ++index) {
        const instrument::TextureRecord& texture = textures[index];
        if (!texture.valid()) {
            continue;
        }
        if (!can_map(texture)) {
            return false;
        }
        if (gobs_ == 0) {
            width_ = texture.width;
            height_ = texture.height;
            storage_size_ = texture.storage_size;
            gobs_ = gobs_within(width_, height_, storage_size_, 16U);
        } else if (texture.width != width_ || texture.height != height_ || texture.storage_size != storage_size_) {
            return false;
        }
        // Whole pages, those the texture is in. CPU cached only says that
        // nothing is to be changed about them for the CPU.
        const std::uint64_t first = texture.pool_memory + texture.storage_offset;
        const std::uint64_t base = first & ~(page - 1U);
        const auto offset = static_cast<std::uint32_t>(first - base);
        const auto size = static_cast<std::uint32_t>((offset + storage_size_ + page - 1U) & ~(page - 1U));
        auto* const memory = reinterpret_cast<void*>(static_cast<std::uintptr_t>(base));
        if (!memory_maps(memory, size)) {
            return false;
        }
        DkMemBlockMaker maker;
        dkMemBlockMakerDefaults(&maker, device, size);
        maker.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_Image
            | ((texture.pool_flags & pool_gpu_uncached) != 0 ? DkMemBlockFlags_GpuUncached : DkMemBlockFlags_GpuCached);
        maker.storage = memory;
        maps_[index].memory = dkMemBlockCreate(&maker);
        maps_[index].offset = offset;
        if (maps_[index].memory == nullptr) {
            return false;
        }
    }
    return gobs_ != 0;
}

void WindowImages::init_image(const std::uint32_t texture, const std::uint32_t rows, DkImage& image) const noexcept {
    const Map& map = maps_[std::min(texture, max_textures - 1U)];
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, device_);
    maker.flags = DkImageFlags_BlockLinear | DkImageFlags_CustomTileSize | DkImageFlags_UsageLoadStore
        | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
    maker.format = DkImageFormat_RGBA8_Unorm;
    maker.dimensions[0] = width_;
    maker.dimensions[1] = std::min(rows, height_);
    maker.tileSize
        = static_cast<DkTileSize>(DkTileSize_OneGob + static_cast<std::uint32_t>(__builtin_ctz(std::max(gobs_, 1U))));
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    dkImageInitialize(&image, &layout, map.memory, map.offset);
}

void WindowImages::note(const std::uint32_t texture, const Seen seen) noexcept {
    if (texture >= max_textures || refused_) {
        return;
    }
    maps_[texture].tried = true;
    maps_[texture].checked = maps_[texture].checked || seen == Seen::same;
    if (seen == Seen::differs) {
        // Blocks of another height that take as much: those, while none was
        // seen to be right.
        const bool known
            = std::any_of(maps_.begin(), maps_.end(), [](const Map& map) noexcept { return map.checked; });
        gobs_ = known ? 0U : gobs_within(width_, height_, storage_size_, gobs_ / 2U);
        refused_ = gobs_ == 0;
    }
    ready_ = !refused_
        && std::all_of(maps_.begin(), maps_.end(), [](const Map& map) noexcept { return map.checked || !map.tried; });
}

} // namespace lsfg::plugin::framegen
