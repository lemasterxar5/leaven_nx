// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "screen.hpp"

#include <switch.h>

#include <ui_frag_dksh.h>
#include <ui_vert_dksh.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace leaven::console {
namespace {

constexpr std::uint32_t image_memory = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
constexpr std::uint32_t uniform_size = 0x100;

[[nodiscard]] std::uint32_t up_to(const std::uint32_t value, const std::uint32_t alignment) noexcept {
    return (value + alignment - 1U) & ~(alignment - 1U);
}

[[nodiscard]] constexpr DkVtxAttribState attribute(const std::size_t offset, const DkVtxAttribSize size,
    const DkVtxAttribType type) noexcept {
    DkVtxAttribState out{};
    out.offset = static_cast<std::uint32_t>(offset) & 0x3FFFU;
    out.size = size;
    out.type = type;
    return out;
}

constexpr std::array<DkVtxAttribState, 7> attributes{
    attribute(offsetof(app::UiVertex, x), DkVtxAttribSize_2x32, DkVtxAttribType_Float),
    attribute(offsetof(app::UiVertex, u), DkVtxAttribSize_2x32, DkVtxAttribType_Float),
    attribute(offsetof(app::UiVertex, across), DkVtxAttribSize_2x32, DkVtxAttribType_Float),
    attribute(offsetof(app::UiVertex, half_w), DkVtxAttribSize_2x32, DkVtxAttribType_Float),
    attribute(offsetof(app::UiVertex, radius), DkVtxAttribSize_4x32, DkVtxAttribType_Float),
    attribute(offsetof(app::UiVertex, colour), DkVtxAttribSize_4x8, DkVtxAttribType_Unorm),
    attribute(offsetof(app::UiVertex, more), DkVtxAttribSize_4x32, DkVtxAttribType_Float),
};

} // namespace

Screen::~Screen() {
    if (queue_ == nullptr) {
        return;
    }
    dkQueueWaitIdle(queue_);
    destroy_framebuffers();
    if (commands_ != nullptr) {
        dkCmdBufDestroy(commands_);
    }
    dkQueueDestroy(queue_);
}

bool Screen::create(const DkDevice device, const bool docked) {
    device_ = device;
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, device_);
    queue_maker.flags = DkQueueFlags_Graphics;
    queue_ = dkQueueCreate(&queue_maker);
    DkCmdBufMaker buffer_maker;
    dkCmdBufMakerDefaults(&buffer_maker, device_);
    commands_ = dkCmdBufCreate(&buffer_maker);
    if (queue_ == nullptr || commands_ == nullptr
        || !program_.create(device_, {ui_vert_dksh, ui_vert_dksh_size}, {ui_frag_dksh, ui_frag_dksh_size})
        || !command_memory_.create(device_, in_flight * command_size, shared_memory)
        || !vertices_.create(device_, in_flight * vertex_size, shared_memory)
        || !uploads_.create(device_, in_flight * upload_size, shared_memory)
        || !descriptors_.create(device_, places * static_cast<std::uint32_t>(sizeof(DkImageDescriptor)), shared_memory)
        || !samplers_.create(device_, sizeof(DkSamplerDescriptor), shared_memory)
        || !uniform_.create(device_, uniform_size, shared_memory)) {
        return false;
    }

    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, device_);
    maker.format = DkImageFormat_R8_Unorm;
    maker.dimensions[0] = app::Font::atlas_side;
    maker.dimensions[1] = app::Font::atlas_side;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    if (!glyph_memory_.create(device_, static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout)),
            image_memory | DkMemBlockFlags_ZeroFillInit)) {
        return false;
    }
    dkImageInitialize(&glyphs_, &layout, glyph_memory_.handle(), 0);
    // Every place holds a real picture from the start.
    for (std::uint32_t place = 0; place < places; ++place) {
        DkImageView view;
        dkImageViewDefaults(&view, &glyphs_);
        dkImageDescriptorInitialize(static_cast<DkImageDescriptor*>(descriptors_.cpu()) + place, &view, false, false);
    }
    DkSampler sampler;
    lsfg::plugin::framegen::describe_present_sampler(sampler);
    dkSamplerDescriptorInitialize(static_cast<DkSamplerDescriptor*>(samplers_.cpu()), &sampler);
    return resize(docked);
}

void Screen::destroy_framebuffers() noexcept {
    if (swapchain_ != nullptr) {
        dkSwapchainDestroy(swapchain_);
        swapchain_ = nullptr;
    }
}

bool Screen::resize(const bool docked) {
    const std::uint32_t height = docked ? 1080U : 720U;
    if (height == height_ && swapchain_ != nullptr) {
        return true;
    }
    idle();
    destroy_framebuffers();
    height_ = height;
    width_ = height * 16U / 9U;

    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, device_);
    maker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression;
    maker.format = DkImageFormat_RGBA8_Unorm;
    maker.dimensions[0] = width_;
    maker.dimensions[1] = height_;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    const std::uint32_t each
        = up_to(static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout)), dkImageLayoutGetAlignment(&layout));
    // Once, at the TV's size: the smaller ones fit in it too.
    if (framebuffer_memory_.handle() == nullptr) {
        DkImageLayout largest;
        maker.dimensions[0] = 1920;
        maker.dimensions[1] = 1080;
        dkImageLayoutInitialize(&largest, &maker);
        const std::uint32_t most
            = up_to(static_cast<std::uint32_t>(dkImageLayoutGetSize(&largest)), dkImageLayoutGetAlignment(&largest));
        if (!framebuffer_memory_.create(device_, framebuffers * most, image_memory)) {
            return false;
        }
    }
    std::array<const DkImage*, framebuffers> list{};
    for (std::uint32_t index = 0; index < framebuffers; ++index) {
        dkImageInitialize(&framebuffer_[index], &layout, framebuffer_memory_.handle(), index * each);
        list[index] = &framebuffer_[index];
    }
    DkSwapchainMaker chain;
    dkSwapchainMakerDefaults(&chain, device_, nwindowGetDefault(), list.data(), framebuffers);
    swapchain_ = dkSwapchainCreate(&chain);
    const std::array<float, 4> scale{static_cast<float>(height_) / app::screen_height, 0.0F, 0.0F, 0.0F};
    std::memcpy(uniform_.cpu(), scale.data(), sizeof(scale));
    return swapchain_ != nullptr;
}

void Screen::idle() noexcept {
    dkQueueWaitIdle(queue_);
}

void Screen::begin() noexcept {
    slice_ = static_cast<std::uint32_t>(frames_ % in_flight);
    if (fence_used_[slice_]) {
        static_cast<void>(dkFenceWait(&fences_[slice_], 1'000'000'000));
    }
    dkCmdBufClear(commands_);
    dkCmdBufAddMemory(commands_, command_memory_.handle(), slice_ * command_size, command_size);
    uploaded_ = 0;
}

void Screen::set_picture(const std::uint32_t place, const DkImage& image) noexcept {
    DkImageView view;
    dkImageViewDefaults(&view, &image);
    dkImageDescriptorInitialize(static_cast<DkImageDescriptor*>(descriptors_.cpu()) + place, &view, false, false);
}

void Screen::clear_pictures() noexcept {
    for (std::uint32_t place = 0; place < preview_pictures; ++place) {
        set_picture(place, glyphs_);
    }
}

void Screen::show(const app::Texture texture, const std::uint32_t place) noexcept {
    shown_[texture == app::textures::without ? 0U : 1U] = place;
}

void Screen::upload(const DkImage& image, const std::uint32_t x, const std::uint32_t y, const std::uint32_t width,
    const std::uint32_t height, const void* const pixels, const std::uint32_t size) noexcept {
    if (uploaded_ + size > upload_size) {
        return;
    }
    const std::uint32_t at = slice_ * upload_size + uploaded_;
    std::memcpy(static_cast<std::uint8_t*>(uploads_.cpu()) + at, pixels, size);
    uploaded_ = up_to(uploaded_ + size, 64);
    DkImageView view;
    dkImageViewDefaults(&view, &image);
    const DkCopyBuf from{uploads_.gpu() + at, 0, 0};
    const DkImageRect to{x, y, 0, width, height, 1};
    dkCmdBufCopyBufferToImage(commands_, &from, &view, &to, 0);
}

bool Screen::add_icon(const std::uint32_t index, const std::span<const std::uint8_t> pixels, const std::uint32_t side) {
    if (index >= most_icons || pixels.size() != std::size_t{side} * side * 4U) {
        return false;
    }
    if (icon_side_ == 0) {
        icon_side_ = side;
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, device_);
        maker.format = DkImageFormat_RGBA8_Unorm;
        maker.dimensions[0] = side;
        maker.dimensions[1] = side;
        dkImageLayoutInitialize(&icon_layout_, &maker);
        // Their addresses are not kept, but their number is known.
        icons_.reserve(most_icons);
    }
    const std::uint32_t each
        = up_to(static_cast<std::uint32_t>(dkImageLayoutGetSize(&icon_layout_)), dkImageLayoutGetAlignment(&icon_layout_));
    while (icon_blocks_.size() <= index / icons_each_block) {
        auto block = std::make_unique<Block>();
        if (!block->create(device_, icons_each_block * each, image_memory)) {
            return false;
        }
        icon_blocks_.push_back(std::move(block));
    }
    if (icons_.size() <= index) {
        icons_.resize(index + 1U);
    }
    DkImage& image = icons_[index];
    dkImageInitialize(&image, &icon_layout_, icon_blocks_[index / icons_each_block]->handle(), index % icons_each_block * each);
    upload(image, 0, 0, side, side, pixels.data(), static_cast<std::uint32_t>(pixels.size()));
    // Nothing drew this place before: its icon was not there.
    set_picture(first_icon_place + index, image);
    return true;
}

void Screen::draw(app::Canvas& canvas) noexcept {
    app::Font& font = canvas.font();
    // The frame before may still read letters where these go.
    if (!font.uploads().empty()) {
        dkCmdBufBarrier(commands_, DkBarrier_Full, 0);
    }
    for (const app::Font::Upload& glyph : font.uploads()) {
        const auto width = static_cast<std::uint32_t>(glyph.width);
        const auto height = static_cast<std::uint32_t>(glyph.height);
        upload(glyphs_, static_cast<std::uint32_t>(glyph.x), static_cast<std::uint32_t>(glyph.y), width, height,
            font.pixels().data() + glyph.offset, width * height);
    }
    // The pictures the preview's queue made, and what was just copied.
    dkCmdBufBarrier(commands_, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);

    const std::span<const app::UiVertex> vertices = canvas.vertices();
    const std::size_t count = std::min<std::size_t>(vertices.size(), vertex_size / sizeof(app::UiVertex));
    std::memcpy(static_cast<std::uint8_t*>(vertices_.cpu()) + slice_ * vertex_size, vertices.data(), count * sizeof(app::UiVertex));

    const int slot = dkQueueAcquireImage(queue_, swapchain_);
    DkImageView target;
    dkImageViewDefaults(&target, &framebuffer_[static_cast<std::size_t>(slot)]);
    dkCmdBufBindRenderTarget(commands_, &target, nullptr);
    const DkViewport viewport{0.0F, 0.0F, static_cast<float>(width_), static_cast<float>(height_), 0.0F, 1.0F};
    dkCmdBufSetViewports(commands_, 0, &viewport, 1);
    const DkScissor whole{0, 0, width_, height_};
    dkCmdBufSetScissors(commands_, 0, &whole, 1);
    dkCmdBufClearColorFloat(commands_, 0, DkColorMask_RGBA, 0.0F, 0.0F, 0.0F, 1.0F);

    DkRasterizerState rasterizer;
    dkRasterizerStateDefaults(&rasterizer);
    rasterizer.cullMode = DkFace_None;
    DkColorState colour;
    dkColorStateDefaults(&colour);
    dkColorStateSetBlendEnable(&colour, 0, true);
    DkColorWriteState write;
    dkColorWriteStateDefaults(&write);
    // The screen has no use for its own alpha: it stays solid.
    dkColorWriteStateSetMask(&write, 0, DkColorMask_R | DkColorMask_G | DkColorMask_B);
    DkBlendState blend;
    dkBlendStateDefaults(&blend);
    DkDepthStencilState depth;
    dkDepthStencilStateDefaults(&depth);
    depth.depthTestEnable = false;
    depth.depthWriteEnable = false;
    dkCmdBufBindRasterizerState(commands_, &rasterizer);
    dkCmdBufBindColorState(commands_, &colour);
    dkCmdBufBindColorWriteState(commands_, &write);
    dkCmdBufBindBlendState(commands_, 0, &blend);
    dkCmdBufBindDepthStencilState(commands_, &depth);

    const DkShader* const shaders[] = {&program_.vertex, &program_.fragment};
    dkCmdBufBindShaders(commands_, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindImageDescriptorSet(commands_, descriptors_.gpu(), places);
    dkCmdBufBindSamplerDescriptorSet(commands_, samplers_.gpu(), 1);
    dkCmdBufBindUniformBuffer(commands_, DkStage_Fragment, 0, uniform_.gpu(), uniform_size);
    dkCmdBufBindVtxAttribState(commands_, attributes.data(), attributes.size());
    const DkVtxBufferState stride{sizeof(app::UiVertex), 0};
    dkCmdBufBindVtxBufferState(commands_, &stride, 1);
    dkCmdBufBindVtxBuffer(commands_, 0, vertices_.gpu() + slice_ * vertex_size, vertex_size);

    const float scale = static_cast<float>(height_) / app::screen_height;
    const auto pixel = [scale](const float value, const std::uint32_t most) {
        return static_cast<std::uint32_t>(std::clamp(std::lround(value * scale), 0L, static_cast<long>(most)));
    };
    for (const app::Draw& draw : canvas.draws()) {
        if (draw.count == 0 || std::size_t{draw.first} + draw.count > count) {
            continue;
        }
        const std::uint32_t left = pixel(draw.clip.x, width_);
        const std::uint32_t top = pixel(draw.clip.y, height_);
        const DkScissor clip{left, top, pixel(draw.clip.x + draw.clip.w, width_) - left, pixel(draw.clip.y + draw.clip.h, height_) - top};
        if (clip.width == 0 || clip.height == 0) {
            continue;
        }
        dkCmdBufSetScissors(commands_, 0, &clip, 1);
        std::uint32_t place = glyph_place;
        if (draw.texture == app::textures::without || draw.texture == app::textures::with) {
            place = shown_[draw.texture == app::textures::without ? 0U : 1U];
        } else if (draw.texture >= app::textures::first_icon) {
            place = first_icon_place + static_cast<std::uint32_t>(draw.texture - app::textures::first_icon);
        }
        const DkResHandle texture = dkMakeTextureHandle(place, 0);
        dkCmdBufBindTextures(commands_, DkStage_Fragment, 0, &texture, 1);
        dkCmdBufDraw(commands_, DkPrimitive_Triangles, draw.count, 1, draw.first, 0);
    }
    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(commands_));
    dkQueueSignalFence(queue_, &fences_[slice_], true);
    fence_used_[slice_] = true;
    dkQueuePresentImage(queue_, swapchain_, slot);
    ++frames_;
    font.uploaded();
}

} // namespace leaven::console
