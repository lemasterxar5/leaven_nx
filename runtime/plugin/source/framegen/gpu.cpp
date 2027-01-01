// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gpu.hpp"

#include "mako_params.hpp"
#include "programs.hpp"

#include <agree_frag_dksh.h>
#include <bilinear_dksh.h>
#include <fsr1_dksh.h>
#include <fsr1_edges_dksh.h>
#include <fsr1_marks_dksh.h>
#include <light_agree_frag_dksh.h>
#include <light_frag_dksh.h>
#include <mako_dksh.h>
#include <mako_edges_dksh.h>
#include <mako_flat_dksh.h>
#include <mako_flat_marks_dksh.h>
#include <mako_marks_dksh.h>
#include <present_frag_dksh.h>
#include <present_vert_dksh.h>
#if LSFG_HAVE_MAKO_FP16
#include <mako_fp16_dksh.h>
#endif

#include <lsfg/common/dksh.hpp>

#include <array>
#include <cstddef>
#include <cstring>

extern "C" void lsfg_plugin_mark(std::uint32_t step);

namespace lsfg::plugin::framegen {
namespace {

constexpr std::uint32_t descriptor_size = sizeof(DkImageDescriptor);
// Two uniform regions (a binding's address is 256-byte aligned): the
// present draw's at 0, Mako's at uniform_size, so Mako's parameters stay in
// the buffer from frame to frame.
constexpr std::uint32_t uniform_size = 0x100;
constexpr std::uint32_t uniform_regions = 2;

// std140, as the MakoParams of upscale/common.glsl, mako_fp16.comp and
// bilinear.comp (these two read the first members and both).
using UpscaleParams = mako::Params;
static_assert(sizeof(UpscaleParams) <= uniform_size);
static_assert(sizeof(UpscaleParams) <= 256, "Gpu::Pushed holds it");

struct PresentParams {
    float src_origin[2];
    float src_size[2];
    float tex_inv[2];
    float padding[2];
};

[[nodiscard]] std::uint32_t code_size_of(const std::uint8_t* const bytes) noexcept {
    dksh::FileHeader header;
    std::memcpy(&header, bytes, sizeof(header));
    return header.code_size;
}

} // namespace

ErrorCode load_programs(const DkDevice device, const std::span<const Program> programs, Block& code) noexcept {
    std::uint32_t code_bytes = DK_SHADER_CODE_UNUSABLE_SIZE;
    for (const Program& program : programs) {
        if (program.bytes != nullptr) {
            code_bytes += (code_size_of(program.bytes) + DK_SHADER_CODE_ALIGNMENT - 1U) & ~(DK_SHADER_CODE_ALIGNMENT - 1U);
        }
    }
    if (!code.create(device, code_bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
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
        std::memcpy(static_cast<std::uint8_t*>(code.cpu()) + offset, program.bytes + header.control_size, header.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code.handle(), offset);
        maker.control = program.bytes;
        dkShaderInitialize(program.shader, &maker);
        if (!dkShaderIsValid(program.shader)) {
            return ErrorCode::shader_interface_mismatch;
        }
        offset += (header.code_size + DK_SHADER_CODE_ALIGNMENT - 1U) & ~(DK_SHADER_CODE_ALIGNMENT - 1U);
    }
    return ErrorCode::ok;
}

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
    // One job slot made deko3d wait for the GPU to be idle and invalidate
    // the constant cache before every dispatch after the first
    // (ComputeQueue::dispatch, when the ring wraps): the waves' dispatches
    // ran one at a time, 99 extra waits a frame. With 128, one every 128
    // dispatches.
    queue_maker.maxConcurrentComputeJobs = compute_job_slots;
    // deko3d's 64 KiB, flushed at 8 KiB, kicked the GPU off about every nine
    // dispatches inside the chain, each kick followed by invalidating every
    // cache and flushing and invalidating the L2 (Queue::postSubmitFlush),
    // and signalled a fence every 4 KiB. With 256 KiB flushed at 128, a
    // frame's jobs go out with its own flush and a fence every 16 KiB.
    queue_maker.commandMemorySize = queue_command_memory;
    queue_maker.flushThreshold = queue_flush_threshold;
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
    upscale_buffer_ = Pushed{};
    upscale_list_ = Pushed{};
}

bool Gpu::restore_queue() noexcept {
    if (queue_ != nullptr) {
        return true;
    }
    if (!create_queue()) {
        return false;
    }
    released_ = false;
    upscale_buffer_ = Pushed{};
    upscale_list_ = Pushed{};
    return true;
}

ErrorCode Gpu::create(const std::uint32_t slice) noexcept {
    slice_size_ = slice;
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
        || !command_memory_.create(device_, slices * slice_size_, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        return ErrorCode::out_of_memory;
    }

    std::array<Program, 15> programs{{
        {present_vert_dksh, present_vert_dksh_size, &present_vertex_},
        {present_frag_dksh, present_frag_dksh_size, &present_fragment_},
        {light_frag_dksh, light_frag_dksh_size, &light_fragment_},
        {agree_frag_dksh, agree_frag_dksh_size, &agree_fragment_},
        {light_agree_frag_dksh, light_agree_frag_dksh_size, &light_agree_fragment_},
        {mako_dksh, mako_dksh_size, &mako_},
        {mako_flat_dksh, mako_flat_dksh_size, &mako_flat_},
        {mako_marks_dksh, mako_marks_dksh_size, &mako_marks_},
        {mako_flat_marks_dksh, mako_flat_marks_dksh_size, &mako_flat_marks_},
        {mako_edges_dksh, mako_edges_dksh_size, &mako_edges_},
        {fsr1_dksh, fsr1_dksh_size, &fsr1_},
        {fsr1_marks_dksh, fsr1_marks_dksh_size, &fsr1_marks_},
        {fsr1_edges_dksh, fsr1_edges_dksh_size, &fsr1_edges_},
        {bilinear_dksh, bilinear_dksh_size, &bilinear_},
#if LSFG_HAVE_MAKO_FP16
        {mako_fp16_dksh, mako_fp16_dksh_size, &mako_fp16_},
#else
        {nullptr, 0, nullptr},
#endif
    }};
    lsfg_plugin_mark(33);
    if (const ErrorCode loaded = load_programs(device_, programs, code_); !succeeded(loaded)) {
        return loaded;
    }
#if LSFG_HAVE_MAKO_FP16
    fp16_valid_ = true;
#endif

    if (!image_descriptors_.create(device_, descriptor_count * descriptor_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !sampler_descriptors_.create(device_, descriptor_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !uniforms_.create(device_, uniform_size * uniform_regions, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !timestamps_.create(device_, timestamp_slots * 16U, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        return ErrorCode::out_of_memory;
    }
    DkSampler sampler;
    describe_present_sampler(sampler);
    dkSamplerDescriptorInitialize(static_cast<DkSamplerDescriptor*>(sampler_descriptors_.cpu()), &sampler);
    upscale_buffer_ = Pushed{};
    upscale_list_ = Pushed{};
    return ErrorCode::ok;
}

// Bounded: a fence that does not signal marks the GPU as stuck.
void Gpu::wait_fence(DkFence& fence) noexcept {
    if (dkFenceWait(&fence, 250'000'000) != DkResult_Success) {
        timed_out_ = true;
    }
}

bool Gpu::caught_up() noexcept {
    for (std::uint32_t index = 0; index < slices; ++index) {
        if (fence_used_[index] && dkFenceWait(&fences_[index], 0) != DkResult_Success) {
            return false;
        }
    }
    timed_out_ = false;
    return true;
}

DkCmdBuf Gpu::begin() noexcept {
    current_ = slice_++ % slices;
    if (fence_used_[current_]) {
        wait_fence(fences_[current_]);
    }
    dkCmdBufClear(commands_);
    dkCmdBufAddMemory(commands_, command_memory_.handle(), current_ * slice_size_, slice_size_);
    tables_ = Tables::none;
    // A list begun again without its submit never ran.
    upscale_list_ = Pushed{};
    return commands_;
}

void Gpu::submit(const bool wait) noexcept {
    const DkCmdList list = dkCmdBufFinishList(commands_);
    if (queue_ == nullptr) {
        // Not run: what it pushed never reached the buffer.
        upscale_list_ = Pushed{};
        return;
    }
    dkQueueSubmitCommands(queue_, list);
    // What this list pushed is in the buffer once it ran, before any later
    // list of the queue runs.
    if (upscale_list_.size != 0) {
        upscale_buffer_ = upscale_list_;
        upscale_list_ = Pushed{};
    }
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
    if (tables_ == Tables::own) {
        return;
    }
    dkCmdBufBindImageDescriptorSet(commands, image_descriptors_.gpu(), descriptor_count);
    dkCmdBufBindSamplerDescriptorSet(commands, sampler_descriptors_.gpu(), 1);
    // The descriptors this list uses were all written before its submission,
    // which starts with deko3d invalidating the descriptor caches: only a
    // change from the chain's tables needs them invalidated again.
    if (tables_ == Tables::other) {
        dkCmdBufBarrier(commands, DkBarrier_None, DkInvalidateFlags_Descriptors);
    }
    tables_ = Tables::own;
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

void Gpu::go_on(const DkCmdBuf commands, const DkImage& image, const std::uint32_t edge, const std::uint32_t columns,
    const std::uint32_t rows) noexcept {
    DkImageView view;
    dkImageViewDefaults(&view, &image);
    const DkImageRect from{edge - 1U, 0, 0, 1, rows, 1};
    const DkImageRect to{edge, 0, 0, columns, rows, 1};
    dkCmdBufBlitImage(commands, &view, &from, &view, &to, 0U, 0);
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
    draw_states(commands, dkMakeTextureHandle(descriptor, 0), from, src_width, src_height, dst, dst_width, dst_height);
}

void Gpu::draw_bound(const DkCmdBuf commands, const DkResHandle texture, const Rect from, const std::uint32_t src_width,
    const std::uint32_t src_height, const DkImage& dst, const std::uint32_t dst_width,
    const std::uint32_t dst_height) noexcept {
    draw_states(commands, texture, from, src_width, src_height, dst, dst_width, dst_height);
}

void Gpu::draw_states(const DkCmdBuf commands, const DkResHandle texture, const Rect from, const std::uint32_t src_width,
    const std::uint32_t src_height, const DkImage& dst, const std::uint32_t dst_width,
    const std::uint32_t dst_height) noexcept {
    const PresentParams params{
        {static_cast<float>(from.x), static_cast<float>(from.y)},
        {static_cast<float>(from.width), static_cast<float>(from.height)},
        {1.0F / static_cast<float>(src_width), 1.0F / static_cast<float>(src_height)},
        {0.0F, 0.0F},
    };
    draw_whole(commands, present_fragment_, &params, sizeof(params), &texture, 1, dst, dst_width, dst_height);
}

void Gpu::draw_light(const DkCmdBuf commands, const LightDraw& light, const DkImage& dst, const std::uint32_t dst_width,
    const std::uint32_t dst_height) noexcept {
    if (light.agreed_image == nullptr) {
        const std::array<DkResHandle, 3> textures{light.before, light.now, light.motion};
        draw_whole(commands, light_fragment_, &light.params, sizeof(light.params), textures.data(), textures.size(),
            dst, dst_width, dst_height);
        return;
    }
    const std::array<DkResHandle, 3> small{light.luma_before, light.luma_now, light.motion};
    draw_whole(commands, agree_fragment_, &light.params, sizeof(light.params), small.data(), small.size(),
        *light.agreed_image, light.agreed_width, light.agreed_height);
    // The next one samples what this one drew.
    dkCmdBufBarrier(commands, DkBarrier_Fragments, DkInvalidateFlags_Image);
    const std::array<DkResHandle, 4> textures{light.before, light.now, light.motion, light.agreed};
    draw_whole(commands, light_agree_fragment_, &light.params, sizeof(light.params), textures.data(), textures.size(),
        dst, dst_width, dst_height);
}

void Gpu::draw_whole(const DkCmdBuf commands, const DkShader& fragment, const void* const params,
    const std::uint32_t params_size, const DkResHandle* const textures, const std::uint32_t texture_count,
    const DkImage& dst, const std::uint32_t dst_width, const std::uint32_t dst_height) noexcept {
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

    const DkShader* shaders[] = {&present_vertex_, &fragment};
    dkCmdBufBindShaders(commands, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffer(commands, DkStage_Fragment, 0, uniforms_.gpu(), uniform_size);
    dkCmdBufPushConstants(commands, uniforms_.gpu(), uniform_size, 0, params_size, params);
    dkCmdBufBindTextures(commands, DkStage_Fragment, 0, textures, texture_count);
    dkCmdBufDraw(commands, DkPrimitive_Triangles, 3, 1, 0, 0);
}

// The walk's marks: what the largest pass so far took (177 KB from 720p to
// 1080p), and none before "Smooth edges" is first on.
bool Gpu::marks_fit(const std::uint32_t bytes) noexcept {
    if (bytes <= marks_bytes_) {
        return true;
    }
    if (bytes >= marks_refused_) {
        return false;
    }
    // The lists submitted may still use the block that goes.
    idle();
    marks_bytes_ = 0;
    marks_ = std::make_unique<Block>();
    if (!marks_->create(device_, bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        marks_.reset();
        marks_refused_ = bytes;
        return false;
    }
    marks_bytes_ = bytes;
    return true;
}

Gpu::Passes Gpu::passes_for(const protocol::UpscaleFilter filter, const bool fp16, const bool edges, const float flat,
    const std::uint32_t marks_bytes) noexcept {
    const bool smooth = edges && filter != protocol::UpscaleFilter::bilinear && marks_fit(marks_bytes);
    if (filter == protocol::UpscaleFilter::mako && !smooth && fp16 && fp16_valid_) {
        return {&mako_fp16_, nullptr, false, false};
    }
    if (filter == protocol::UpscaleFilter::mako) {
        return {flat > 0.0F ? (smooth ? &mako_flat_marks_ : &mako_flat_) : (smooth ? &mako_marks_ : &mako_),
            &mako_edges_, true, smooth};
    }
    if (filter == protocol::UpscaleFilter::fsr1) {
        return {smooth ? &fsr1_marks_ : &fsr1_, &fsr1_edges_, true, smooth};
    }
    return {&bilinear_, nullptr, false, false};
}

void Gpu::upscale(const DkCmdBuf commands, const protocol::UpscaleFilter filter, const bool fp16, const bool edges,
    const DkImage& src, const Rect crop, const std::uint32_t src_width, const std::uint32_t src_height,
    const DkImage& dst, const std::uint32_t dst_width, const std::uint32_t dst_height, const float sharpness,
    const float flat, const DkImage* const also, const bool also_bgr) noexcept {
    const std::uint32_t source_descriptor = next_descriptor();
    const std::uint32_t target_descriptor = next_descriptor();
    // Without a second image the shaders never store into binding 1: it
    // takes dst's descriptor all the same, a valid one.
    const std::uint32_t also_descriptor = also != nullptr ? next_descriptor() : target_descriptor;
    DkImageView source;
    DkImageView target;
    dkImageViewDefaults(&source, &src);
    dkImageViewDefaults(&target, &dst);
    auto* const table = static_cast<DkImageDescriptor*>(image_descriptors_.cpu());
    dkImageDescriptorInitialize(table + source_descriptor, &source, false, false);
    dkImageDescriptorInitialize(table + target_descriptor, &target, true, false);
    if (also != nullptr) {
        DkImageView second;
        dkImageViewDefaults(&second, also);
        dkImageDescriptorInitialize(table + also_descriptor, &second, true, false);
    }
    bind_tables(commands);

    const std::uint32_t marks_bytes = mako::marks_bytes(dst_width, crop.height);
    const auto [shader, then, walk, smooth] = passes_for(filter, fp16, edges, flat, marks_bytes);
    dkCmdBufBindShaders(commands, DkStageFlag_Compute, &shader, 1);
    const UpscaleParams params = mako::params(mako::Inputs{crop.x, crop.y, crop.width, crop.height, src_width,
        src_height, dst_width, dst_height, sharpness, flat, also == nullptr ? 0 : also_bgr ? 2 : 1});
    // Mako's own region: pushed again only when a value changed (the crop,
    // the sizes, the sliders); the buffer keeps it between frames.
    const DkGpuAddr region = uniforms_.gpu() + uniform_size;
    dkCmdBufBindUniformBuffer(commands, DkStage_Compute, 0, region, uniform_size);
    const Pushed& known = upscale_list_.size != 0 ? upscale_list_ : upscale_buffer_;
    if (known.size != sizeof(params) || std::memcmp(known.bytes.data(), &params, sizeof(params)) != 0) {
        dkCmdBufPushConstants(commands, region, uniform_size, 0, sizeof(params), &params);
        std::memcpy(upscale_list_.bytes.data(), &params, sizeof(params));
        upscale_list_.size = sizeof(params);
    }
    const DkResHandle texture = dkMakeTextureHandle(source_descriptor, 0);
    const std::array<DkResHandle, 2> images{dkMakeImageHandle(target_descriptor), dkMakeImageHandle(also_descriptor)};
    dkCmdBufBindTextures(commands, DkStage_Compute, 0, &texture, 1);
    dkCmdBufBindImages(commands, DkStage_Compute, 0, images.data(), static_cast<std::uint32_t>(images.size()));
    if (!walk) {
        dkCmdBufDispatchCompute(commands, (dst_width + 7U) / 8U, (dst_height + 7U) / 8U, 1);
        return;
    }
    const std::uint32_t columns = mako::walk_columns(dst_width);
    const std::uint32_t strips = mako::walk_strips(crop.height);
    if (smooth) {
        dkCmdBufBindStorageBuffer(commands, DkStage_Compute, 0, marks_->gpu(), marks_bytes);
    }
    dkCmdBufDispatchCompute(commands, columns, strips, 1);
    if (smooth) {
        // It reads the marks, and its stores go over the walk's.
        dkCmdBufBarrier(commands, DkBarrier_Primitives, DkInvalidateFlags_Shader);
        dkCmdBufBindShaders(commands, DkStageFlag_Compute, &then, 1);
        dkCmdBufDispatchCompute(commands, columns, strips * mako::edge_groups, 1);
    }
}

void Gpu::timestamp(const DkCmdBuf commands, const std::uint32_t index) noexcept {
    dkCmdBufReportCounter(commands, DkCounter_Timestamp, timestamps_.gpu() + std::uint64_t{index % timestamp_slots} * 16U);
}

std::uint64_t Gpu::timestamp_ns(const std::uint32_t index) const noexcept {
    const auto* const reports = static_cast<const volatile std::uint64_t*>(timestamps_.cpu());
    return dkTimestampToNs(reports[std::size_t{index % timestamp_slots} * 2U + 1U]);
}

} // namespace lsfg::plugin::framegen
