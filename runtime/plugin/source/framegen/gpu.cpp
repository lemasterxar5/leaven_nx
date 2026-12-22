// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gpu.hpp"

#include <bilinear_dksh.h>
#include <mako_fast_dksh.h>
#include <present_frag_dksh.h>
#include <present_vert_dksh.h>
#if LSFG_HAVE_MAKO_FP16
#include <mako_fp16_dksh.h>
#endif

#include <lsfg/common/dksh.hpp>

#include <cstring>

extern "C" void lsfg_plugin_mark(std::uint32_t step);

namespace lsfg::plugin::framegen {
namespace {

constexpr std::uint32_t descriptor_size = sizeof(DkImageDescriptor);
constexpr std::uint32_t uniform_size = 0x100;

struct UpscaleParams {
    float src_size[2];
    float src_origin[2];
    float tex_inv[2];
    float out_inv[2];
    std::int32_t out_size[2];
    std::int32_t out_origin[2];
    float sharpness;
    float flat_threshold;
    float padding[2];
};
static_assert(sizeof(UpscaleParams) <= uniform_size);

struct PresentParams {
    float src_origin[2];
    float src_size[2];
    float tex_inv[2];
    float padding[2];
};

struct Program {
    const std::uint8_t* bytes;
    std::size_t size;
    DkShader* shader;
};

[[nodiscard]] std::uint32_t code_size_of(const std::uint8_t* const bytes) noexcept {
    dksh::FileHeader header;
    std::memcpy(&header, bytes, sizeof(header));
    return header.code_size;
}

} // namespace

Gpu::~Gpu() {
    if (queue_ != nullptr) {
        dkQueueWaitIdle(queue_);
    }
    if (commands_ != nullptr) {
        dkCmdBufDestroy(commands_);
    }
    // The blocks free themselves; the queue and device go last.
    if (queue_ != nullptr) {
        dkQueueDestroy(queue_);
    }
}

bool Gpu::create_queue() noexcept {
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, device_);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute | DkQueueFlags_DisableZcull;
    queue_maker.perWarpScratchMemorySize = queue_scratch_per_warp;
    queue_maker.maxConcurrentComputeJobs = 1;
    queue_ = dkQueueCreate(&queue_maker);
    return queue_ != nullptr;
}

void Gpu::release_queue() noexcept {
    if (queue_ == nullptr) {
        return;
    }
    dkQueueWaitIdle(queue_);
    dkQueueDestroy(queue_);
    queue_ = nullptr;
    released_ = true;
    fence_used_.fill(false);
}

bool Gpu::restore_queue() noexcept {
    if (queue_ != nullptr) {
        return true;
    }
    if (!create_queue()) {
        return false;
    }
    released_ = false;
    return true;
}

ErrorCode Gpu::create() noexcept {
    // Where a start that never ends stopped, for the overlay's dump
    // ("worker stage"): 30 the device, 31 the queue, 32 the commands, 33 the
    // code; 40-42 inside the device, the game's nvmap file.
    lsfg_plugin_mark(30);
    DkDeviceMaker device_maker;
    dkDeviceMakerDefaults(&device_maker);
    device_ = dkDeviceCreate(&device_maker);
    if (device_ == nullptr) {
        return ErrorCode::backend_unavailable;
    }

    lsfg_plugin_mark(31);
    if (!create_queue()) {
        return ErrorCode::backend_unavailable;
    }
    lsfg_plugin_mark(32);

    DkCmdBufMaker buffer_maker;
    dkCmdBufMakerDefaults(&buffer_maker, device_);
    commands_ = dkCmdBufCreate(&buffer_maker);
    if (commands_ == nullptr
        || !command_memory_.create(device_, slices * slice_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        return ErrorCode::out_of_memory;
    }

    std::array<Program, 5> programs{{
        {present_vert_dksh, present_vert_dksh_size, &present_vertex_},
        {present_frag_dksh, present_frag_dksh_size, &present_fragment_},
        {mako_fast_dksh, mako_fast_dksh_size, &mako_},
        {bilinear_dksh, bilinear_dksh_size, &bilinear_},
#if LSFG_HAVE_MAKO_FP16
        {mako_fp16_dksh, mako_fp16_dksh_size, &mako_fp16_},
#else
        {nullptr, 0, nullptr},
#endif
    }};
    std::uint32_t code_bytes = DK_SHADER_CODE_UNUSABLE_SIZE;
    for (const Program& program : programs) {
        if (program.bytes != nullptr) {
            code_bytes += (code_size_of(program.bytes) + DK_SHADER_CODE_ALIGNMENT - 1U) & ~(DK_SHADER_CODE_ALIGNMENT - 1U);
        }
    }
    lsfg_plugin_mark(33);
    if (!code_.create(device_, code_bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
        return ErrorCode::out_of_memory;
    }
    std::uint32_t offset = 0;
    for (const Program& program : programs) {
        if (program.bytes == nullptr) {
            continue;
        }
        dksh::FileHeader header;
        std::memcpy(&header, program.bytes, sizeof(header));
        // Each program within the queue's scratch.
        for (std::uint32_t index = 0; index < header.program_count; ++index) {
            std::uint32_t scratch = 0;
            std::memcpy(&scratch, program.bytes + header.programs_offset + index * dksh::program_header_size + 20U,
                sizeof(scratch));
            if (scratch > queue_scratch_per_warp) {
                return ErrorCode::unsupported;
            }
        }
        std::memcpy(static_cast<std::uint8_t*>(code_.cpu()) + offset, program.bytes + header.control_size, header.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code_.handle(), offset);
        maker.control = program.bytes;
        dkShaderInitialize(program.shader, &maker);
        if (!dkShaderIsValid(program.shader)) {
            return ErrorCode::shader_interface_mismatch;
        }
        offset += (header.code_size + DK_SHADER_CODE_ALIGNMENT - 1U) & ~(DK_SHADER_CODE_ALIGNMENT - 1U);
    }
#if LSFG_HAVE_MAKO_FP16
    fp16_valid_ = true;
#endif

    if (!image_descriptors_.create(device_, descriptor_count * descriptor_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !sampler_descriptors_.create(device_, descriptor_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !uniforms_.create(device_, uniform_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !timestamps_.create(device_, timestamp_slots * 16U, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        return ErrorCode::out_of_memory;
    }
    DkSampler sampler;
    dkSamplerDefaults(&sampler);
    sampler.minFilter = DkFilter_Linear;
    sampler.magFilter = DkFilter_Linear;
    for (DkWrapMode& mode : sampler.wrapMode) {
        mode = DkWrapMode_ClampToEdge;
    }
    dkSamplerDescriptorInitialize(static_cast<DkSamplerDescriptor*>(sampler_descriptors_.cpu()), &sampler);
    return ErrorCode::ok;
}

// Bounded: a fence that does not signal marks the GPU as stuck.
void Gpu::wait_fence(DkFence& fence) noexcept {
    if (dkFenceWait(&fence, 250'000'000) != DkResult_Success) {
        timed_out_ = true;
    }
}

DkCmdBuf Gpu::begin() noexcept {
    current_ = slice_++ % slices;
    if (fence_used_[current_]) {
        wait_fence(fences_[current_]);
    }
    dkCmdBufClear(commands_);
    dkCmdBufAddMemory(commands_, command_memory_.handle(), current_ * slice_size, slice_size);
    return commands_;
}

void Gpu::submit(const bool wait) noexcept {
    const DkCmdList list = dkCmdBufFinishList(commands_);
    if (queue_ == nullptr) {
        return;
    }
    dkQueueSubmitCommands(queue_, list);
    dkQueueSignalFence(queue_, &fences_[current_], true);
    fence_used_[current_] = true;
    dkQueueFlush(queue_);
    if (wait) {
        wait_fence(fences_[current_]);
    }
}

void Gpu::idle() noexcept {
    if (queue_ != nullptr) {
        dkQueueWaitIdle(queue_);
    }
}

std::uint32_t Gpu::next_descriptor() noexcept {
    const std::uint32_t index = next_descriptor_;
    next_descriptor_ = (next_descriptor_ + 1U) % descriptor_count;
    return index;
}

void Gpu::bind_tables(const DkCmdBuf commands) noexcept {
    dkCmdBufBindImageDescriptorSet(commands, image_descriptors_.gpu(), descriptor_count);
    dkCmdBufBindSamplerDescriptorSet(commands, sampler_descriptors_.gpu(), 1);
}

void Gpu::blit(const DkCmdBuf commands, const DkImage& src, const Rect from, const DkImage& dst, const Rect to) noexcept {
    DkImageView source;
    DkImageView target;
    dkImageViewDefaults(&source, &src);
    dkImageViewDefaults(&target, &dst);
    const DkImageRect source_rect{from.x, from.y, 0, from.width, from.height, 1};
    const DkImageRect target_rect{to.x, to.y, 0, to.width, to.height, 1};
    const bool same = from.width == to.width && from.height == to.height;
    dkCmdBufBlitImage(commands, &source, &source_rect, &target, &target_rect,
        same ? 0U : static_cast<std::uint32_t>(DkBlitFlag_FilterLinear), 0);
}

void Gpu::copy(const DkCmdBuf commands, const DkImage& src, const DkImage& dst, const std::uint32_t width,
    const std::uint32_t height) noexcept {
    DkImageView source;
    DkImageView target;
    dkImageViewDefaults(&source, &src);
    dkImageViewDefaults(&target, &dst);
    const DkImageRect rect{0, 0, 0, width, height, 1};
    dkCmdBufCopyImage(commands, &source, &rect, &target, &rect, 0);
}

void Gpu::draw(const DkCmdBuf commands, const DkImage& src, const Rect from, const std::uint32_t src_width,
    const std::uint32_t src_height, const DkImage& dst, const std::uint32_t dst_width,
    const std::uint32_t dst_height) noexcept {
    const std::uint32_t descriptor = next_descriptor();
    DkImageView source;
    dkImageViewDefaults(&source, &src);
    dkImageDescriptorInitialize(
        static_cast<DkImageDescriptor*>(image_descriptors_.cpu()) + descriptor, &source, false, false);
    bind_tables(commands);
    dkCmdBufBarrier(commands, DkBarrier_None, DkInvalidateFlags_Descriptors);

    DkImageView target;
    dkImageViewDefaults(&target, &dst);
    dkCmdBufBindRenderTarget(commands, &target, nullptr);
    const DkViewport viewport{0.0F, 0.0F, static_cast<float>(dst_width), static_cast<float>(dst_height), 0.0F, 1.0F};
    dkCmdBufSetViewports(commands, 0, &viewport, 1);
    const DkScissor scissor{0, 0, dst_width, dst_height};
    dkCmdBufSetScissors(commands, 0, &scissor, 1);

    DkRasterizerState rasterizer;
    dkRasterizerStateDefaults(&rasterizer);
    rasterizer.cullMode = DkFace_None;
    DkColorState colour;
    dkColorStateDefaults(&colour);
    DkColorWriteState write;
    dkColorWriteStateDefaults(&write);
    DkDepthStencilState depth;
    dkDepthStencilStateDefaults(&depth);
    depth.depthTestEnable = false;
    depth.depthWriteEnable = false;
    dkCmdBufBindRasterizerState(commands, &rasterizer);
    dkCmdBufBindColorState(commands, &colour);
    dkCmdBufBindColorWriteState(commands, &write);
    dkCmdBufBindDepthStencilState(commands, &depth);

    const DkShader* shaders[] = {&present_vertex_, &present_fragment_};
    dkCmdBufBindShaders(commands, DkStageFlag_GraphicsMask, shaders, 2);
    const PresentParams params{
        {static_cast<float>(from.x), static_cast<float>(from.y)},
        {static_cast<float>(from.width), static_cast<float>(from.height)},
        {1.0F / static_cast<float>(src_width), 1.0F / static_cast<float>(src_height)},
        {0.0F, 0.0F},
    };
    dkCmdBufBindUniformBuffer(commands, DkStage_Fragment, 0, uniforms_.gpu(), uniform_size);
    dkCmdBufPushConstants(commands, uniforms_.gpu(), uniform_size, 0, sizeof(params), &params);
    const DkResHandle texture = dkMakeTextureHandle(descriptor, 0);
    dkCmdBufBindTextures(commands, DkStage_Fragment, 0, &texture, 1);
    dkCmdBufDraw(commands, DkPrimitive_Triangles, 3, 1, 0, 0);
}

void Gpu::upscale(const DkCmdBuf commands, const protocol::UpscaleFilter filter, const bool fp16, const DkImage& src,
    const Rect crop, const std::uint32_t src_width, const std::uint32_t src_height, const DkImage& dst,
    const std::uint32_t dst_width, const std::uint32_t dst_height, const float sharpness, const float flat) noexcept {
    const std::uint32_t source_descriptor = next_descriptor();
    const std::uint32_t target_descriptor = next_descriptor();
    DkImageView source;
    DkImageView target;
    dkImageViewDefaults(&source, &src);
    dkImageViewDefaults(&target, &dst);
    auto* const table = static_cast<DkImageDescriptor*>(image_descriptors_.cpu());
    dkImageDescriptorInitialize(table + source_descriptor, &source, false, false);
    dkImageDescriptorInitialize(table + target_descriptor, &target, true, false);
    bind_tables(commands);
    dkCmdBufBarrier(commands, DkBarrier_None, DkInvalidateFlags_Descriptors);

    const DkShader* shader = &bilinear_;
    if (filter == protocol::UpscaleFilter::mako) {
        shader = fp16 && fp16_valid_ ? &mako_fp16_ : &mako_;
    }
    // FSR 1 is not ported yet: it takes the bilinear pass.
    dkCmdBufBindShaders(commands, DkStageFlag_Compute, &shader, 1);
    const UpscaleParams params{
        {static_cast<float>(crop.width), static_cast<float>(crop.height)},
        {static_cast<float>(crop.x), static_cast<float>(crop.y)},
        {1.0F / static_cast<float>(src_width), 1.0F / static_cast<float>(src_height)},
        {1.0F / static_cast<float>(dst_width), 1.0F / static_cast<float>(dst_height)},
        {static_cast<std::int32_t>(dst_width), static_cast<std::int32_t>(dst_height)},
        {0, 0},
        sharpness,
        flat,
        {0.0F, 0.0F},
    };
    dkCmdBufBindUniformBuffer(commands, DkStage_Compute, 0, uniforms_.gpu(), uniform_size);
    dkCmdBufPushConstants(commands, uniforms_.gpu(), uniform_size, 0, sizeof(params), &params);
    const DkResHandle texture = dkMakeTextureHandle(source_descriptor, 0);
    const DkResHandle image = dkMakeImageHandle(target_descriptor);
    dkCmdBufBindTextures(commands, DkStage_Compute, 0, &texture, 1);
    dkCmdBufBindImages(commands, DkStage_Compute, 0, &image, 1);
    dkCmdBufDispatchCompute(commands, (dst_width + 7U) / 8U, (dst_height + 7U) / 8U, 1);
}

void Gpu::timestamp(const DkCmdBuf commands, const std::uint32_t index) noexcept {
    dkCmdBufReportCounter(commands, DkCounter_Timestamp, timestamps_.gpu() + std::uint64_t{index % timestamp_slots} * 16U);
}

std::uint64_t Gpu::timestamp_ns(const std::uint32_t index) const noexcept {
    const auto* const reports = static_cast<const volatile std::uint64_t*>(timestamps_.cpu());
    return dkTimestampToNs(reports[std::size_t{index % timestamp_slots} * 2U + 1U]);
}

} // namespace lsfg::plugin::framegen
