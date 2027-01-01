// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "antialias.hpp"

#include "gpu.hpp"
#include "programs.hpp"
#include "smaa_area.hpp"

#include <fxaa_dksh.h>
#include <fxaa_put_dksh.h>
#include <smaa_dksh.h>
#include <smaa_edges_dksh.h>
#include <smaa_late_dksh.h>

#include <lsfg/common/block_linear.hpp>

#include <cstring>

namespace lsfg::plugin::framegen {
namespace {

constexpr std::uint32_t uncached = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;

} // namespace

bool Antialias::create(const DkDevice device, const aa::Kind kind, const std::size_t own) noexcept {
    kind_ = kind;
    const std::array<Program, 3> smaa{{
        {smaa_edges_dksh, smaa_edges_dksh_size, &passes_[0]},
        {smaa_dksh, smaa_dksh_size, &passes_[1]},
        {smaa_late_dksh, smaa_late_dksh_size, &passes_[2]},
    }};
    const std::array<Program, 2> fxaa{{
        {fxaa_dksh, fxaa_dksh_size, &passes_[0]},
        {fxaa_put_dksh, fxaa_put_dksh_size, &passes_[1]},
    }};
    const std::span<const Program> programs
        = kind == aa::Kind::smaa ? std::span<const Program>{smaa} : std::span<const Program>{fxaa};
    if (!succeeded(load_programs(device, programs, code_))
        || !uniforms_.create(device, region * (regions + 1U), uncached)) {
        return false;
    }
    std::memset(uniforms_.cpu(), 0, region * (regions + 1U));
    if (kind == aa::Kind::smaa) {
        // Written where the GPU looks for each texel (blocks of 4 GOBs high).
        constexpr std::uint32_t gobs = 4;
        constexpr std::uint32_t row = aa::area_width * 2U;
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, device);
        maker.flags = DkImageFlags_CustomTileSize;
        maker.tileSize = DkTileSize_FourGobs;
        maker.format = DkImageFormat_RG8_Unorm;
        maker.dimensions[0] = aa::area_width;
        maker.dimensions[1] = aa::area_height;
        DkImageLayout layout;
        dkImageLayoutInitialize(&layout, &maker);
        if (dkImageLayoutGetSize(&layout) != block_linear::size(row, aa::area_height, gobs)
            || !area_memory_.create(device, static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout)),
                uncached | DkMemBlockFlags_Image)) {
            return false;
        }
        auto* const texels = static_cast<std::uint8_t*>(area_memory_.cpu());
        for (std::uint32_t y = 0; y < aa::area_height; ++y) {
            // Sixteen bytes of a row are together.
            for (std::uint32_t x = 0; x < row; x += 16U) {
                std::memcpy(texels + block_linear::offset(x, y, row, gobs), aa::area_table.data() + y * row + x, 16U);
            }
        }
        dkImageInitialize(&area_, &layout, area_memory_.handle(), 0);
    }
    if (own != 0 && !own_.create(device, static_cast<std::uint32_t>(own), DkMemBlockFlags_GpuCached)) {
        return false;
    }
    own_bytes_ = own;
    return true;
}

DkGpuAddr Antialias::parameters(const aa::Params& params) noexcept {
    if (std::memcmp(&params, &params_, sizeof(params)) != 0) {
        turn_ = (turn_ + 1U) % regions;
        params_ = params;
        std::memcpy(static_cast<std::uint8_t*>(uniforms_.cpu()) + turn_ * region, &params, sizeof(params));
    }
    return uniforms_.gpu() + turn_ * region;
}

bool Gpu::antialias(const DkCmdBuf commands, Antialias& filter, const DkImage& picture, const std::uint32_t width,
    const std::uint32_t height, const std::uint32_t across, const bool bgr, const aa::Scratch first,
    const aa::Scratch second) noexcept {
    const aa::Kind kind = filter.kind();
    const aa::Places at = filter.places(width, height, first, second);
    if (!at.fits || width == 0 || height == 0) {
        return false;
    }
    const bool smaa = kind == aa::Kind::smaa;
    const std::uint32_t read = next_descriptor();
    const std::uint32_t written = next_descriptor();
    const std::uint32_t area = smaa ? next_descriptor() : read;
    DkImageView view;
    dkImageViewDefaults(&view, &picture);
    auto* const table = static_cast<DkImageDescriptor*>(image_descriptors_.cpu());
    dkImageDescriptorInitialize(table + read, &view, false, false);
    dkImageDescriptorInitialize(table + written, &view, true, false);
    if (smaa) {
        dkImageViewDefaults(&view, &filter.area_);
        dkImageDescriptorInitialize(table + area, &view, false, false);
    }
    bind_tables(commands);

    dkCmdBufBindUniformBuffer(
        commands, DkStage_Compute, 0, filter.parameters(aa::params(width, height, at, bgr, across, height)), Antialias::region);
    const std::array<DkResHandle, 2> textures{dkMakeTextureHandle(read, 0), dkMakeTextureHandle(area, 0)};
    const DkResHandle image = dkMakeImageHandle(written);
    dkCmdBufBindTextures(commands, DkStage_Compute, 0, textures.data(), textures.size());
    dkCmdBufBindImages(commands, DkStage_Compute, 0, &image, 1);
    const std::uint32_t entry = aa::entry_bytes(kind);
    const std::array<DkBufExtents, 4> buffers{{
        {at.marks, static_cast<std::uint32_t>(aa::marks_bytes(kind, width, height))},
        {at.list, at.room * entry},
        {filter.count(), Antialias::region},
        {at.more, (at.more_room != 0 ? at.more_room : at.room) * entry},
    }};
    dkCmdBufBindStorageBuffers(commands, DkStage_Compute, 0, buffers.data(), buffers.size());
    for (std::uint32_t pass = 0; pass < aa::passes(kind); ++pass) {
        if (pass != 0) {
            // It reads what the one before wrote down.
            dkCmdBufBarrier(commands, DkBarrier_Primitives, DkInvalidateFlags_Shader);
        }
        const DkShader* const shader = &filter.passes_[pass];
        dkCmdBufBindShaders(commands, DkStageFlag_Compute, &shader, 1);
        const aa::Groups groups = aa::groups(kind, pass, width, height);
        dkCmdBufDispatchCompute(commands, groups.x, groups.y, 1);
    }
    return true;
}

} // namespace lsfg::plugin::framegen
