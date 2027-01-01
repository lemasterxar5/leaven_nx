// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "within.hpp"

#include "gpu.hpp"

#include <array>
#include <cstring>

namespace lsfg::plugin::framegen {

std::size_t Within::bytes(const std::uint32_t width) noexcept {
    return OwnImage::bytes(width, within::rows_apart) + uniform_bytes + 2U * DK_MEMBLOCK_ALIGNMENT;
}

bool Within::create(const DkDevice device, const std::uint32_t width) noexcept {
    return rows_.create(device, width, within::rows_apart)
        && uniforms_.create(device, uniform_bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
}

bool Within::ready(const within::Ask& ask, const mako::Params& params) noexcept {
    const bool same = ask == ask_;
    if (same && std::memcmp(&params, &params_, sizeof(params)) == 0) {
        return plan_.fits;
    }
    if (!same) {
        plan_ = within::plan(ask);
    }
    ask_ = ask;
    params_ = params;
    turn_ = (turn_ + 1U) % turns;
    auto* const to = static_cast<std::uint8_t*>(uniforms_.cpu());
    for (std::size_t index = 0; index < plan_.count; ++index) {
        const within::Step& step = plan_.steps[index];
        const mako::Params walk = within::step_params(params, plan_, step, rows_.width(), rows_.height());
        std::memcpy(to + place(index, false), &walk, sizeof(walk));
        if (ask.edges) {
            const mako::Params edges = within::edge_params(walk, plan_, step);
            std::memcpy(to + place(index, true), &edges, sizeof(edges));
        }
    }
    return plan_.fits;
}

bool Gpu::upscale_within(const DkCmdBuf commands, Within& own, const protocol::UpscaleFilter filter, const bool fp16,
    const bool edges, const DkImage& window, const std::uint32_t window_width, const std::uint32_t window_height,
    const Rect crop, const std::uint32_t width, const std::uint32_t height, const float sharpness,
    const float flat) noexcept {
    if (crop.width == 0 || crop.height == 0 || crop.x + crop.width > window_width || crop.width > own.width()
        || crop.y + crop.height > window_height || width < crop.width || width > window_width || height > window_height) {
        return false;
    }
    const std::uint32_t marks_bytes = mako::marks_bytes(width, crop.height);
    const Passes passes = passes_for(filter, fp16, edges, flat, marks_bytes);
    const within::Ask ask{static_cast<std::int32_t>(crop.y), static_cast<std::int32_t>(crop.height),
        static_cast<std::int32_t>(height), passes.walk, passes.smooth};
    if (!own.ready(ask,
            mako::params(mako::Inputs{crop.x, crop.y, crop.width, crop.height, window_width, window_height, width,
                height, sharpness, flat, 0}))) {
        return false;
    }

    const std::uint32_t read = next_descriptor();
    const std::uint32_t apart = next_descriptor();
    const std::uint32_t written = next_descriptor();
    DkImageView view;
    dkImageViewDefaults(&view, &window);
    auto* const table = static_cast<DkImageDescriptor*>(image_descriptors_.cpu());
    dkImageDescriptorInitialize(table + read, &view, false, false);
    dkImageDescriptorInitialize(table + written, &view, true, false);
    dkImageViewDefaults(&view, &own.rows_.image());
    dkImageDescriptorInitialize(table + apart, &view, false, false);
    bind_tables(commands);
    // The shaders never store into the second one (Params::both is 0).
    const std::array<DkResHandle, 2> images{dkMakeImageHandle(written), dkMakeImageHandle(written)};
    dkCmdBufBindImages(commands, DkStage_Compute, 0, images.data(), static_cast<std::uint32_t>(images.size()));

    const std::uint32_t columns = passes.walk ? mako::walk_columns(width) : (width + 7U) / 8U;
    const auto bind_marks = [&](const std::int32_t first_strip) noexcept {
        const std::uint32_t before = static_cast<std::uint32_t>(first_strip) * columns * 32U * 4U;
        dkCmdBufBindStorageBuffer(commands, DkStage_Compute, 0, marks_->gpu() + before, marks_bytes - before);
    };
    for (std::size_t index = 0; index < own.plan_.count; ++index) {
        const within::Step& step = own.plan_.steps[index];
        if (index != 0) {
            // What the last step stored is there, and all it read was read.
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
        }
        if (step.apart) {
            const auto row = [](const std::int32_t at) noexcept { return static_cast<std::uint32_t>(at); };
            within::keep(step, [&](const std::int32_t from, const std::int32_t to, const std::int32_t rows) noexcept {
                blit(commands, own.rows_.image(), Rect{0, row(from), crop.width, row(rows)}, own.rows_.image(),
                    Rect{0, row(to), crop.width, row(rows)});
            });
            if (step.copied.count() != 0) {
                blit(commands, window, Rect{crop.x, crop.y + row(step.copied.from), crop.width, row(step.copied.count())},
                    own.rows_.image(),
                    Rect{0, row(step.copied.from + step.origin), crop.width, row(step.copied.count())});
            }
            dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        }
        const DkResHandle texture = dkMakeTextureHandle(step.apart ? apart : read, 0);
        dkCmdBufBindTextures(commands, DkStage_Compute, 0, &texture, 1);
        dkCmdBufBindShaders(commands, DkStageFlag_Compute, &passes.shader, 1);
        dkCmdBufBindUniformBuffer(commands, DkStage_Compute, 0, own.parameters(index, false), Within::region);
        if (passes.smooth) {
            bind_marks(step.first);
        }
        dkCmdBufDispatchCompute(commands, columns, static_cast<std::uint32_t>(step.last - step.first), 1);
        if (passes.smooth && step.edge_last > step.edge_first) {
            // It reads the marks, and its stores go over the walk's.
            dkCmdBufBarrier(commands, DkBarrier_Primitives, DkInvalidateFlags_Shader);
            dkCmdBufBindShaders(commands, DkStageFlag_Compute, &passes.then, 1);
            dkCmdBufBindUniformBuffer(commands, DkStage_Compute, 0, own.parameters(index, true), Within::region);
            bind_marks(step.edge_first / within::edges_per_strip);
            dkCmdBufDispatchCompute(commands, columns, static_cast<std::uint32_t>(step.edge_last - step.edge_first), 1);
        }
    }
    return true;
}

} // namespace lsfg::plugin::framegen
