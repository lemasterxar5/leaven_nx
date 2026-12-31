// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The console's screen: draws a Canvas with deko3d (shaders/ui.vert and
// ui.frag) at 1080 lines on the TV and 720 in the hands.

#include "program.hpp"

#include "../app/canvas.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace leaven::console {

class Screen {
public:
    // The pictures the app can show at once: the preview's, then the icons.
    static constexpr std::uint32_t preview_pictures = 16;
    static constexpr std::uint32_t most_icons = 1200;
    static constexpr std::uint32_t in_flight = 2;

    Screen() noexcept = default;
    ~Screen();
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    [[nodiscard]] bool create(DkDevice device, bool docked);
    // The TV or the console's own screen, when it changed.
    [[nodiscard]] bool resize(bool docked);
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }

    // Waits for room to draw another frame.
    void begin() noexcept;
    // The preview's picture at place (0 to preview_pictures), written while
    // nothing draws it (after idle()).
    void set_picture(std::uint32_t place, const DkImage& image) noexcept;
    // None of the preview's pictures is there any more (after idle()).
    void clear_pictures() noexcept;
    // Which one a texture of the canvas shows from now on.
    void show(app::Texture texture, std::uint32_t place) noexcept;
    // An icon of side x side RGBA8 pixels, once in a frame between begin()
    // and draw(); false when there is no memory for more.
    [[nodiscard]] bool add_icon(std::uint32_t index, std::span<const std::uint8_t> pixels, std::uint32_t side);
    // Draws and shows it.
    void draw(app::Canvas& canvas) noexcept;
    void idle() noexcept;
    // Frames given to the screen so far: what a frame drew is free once two
    // more were begun.
    [[nodiscard]] std::uint64_t frames() const noexcept {
        return frames_;
    }

private:
    static constexpr std::uint32_t framebuffers = 3;
    static constexpr std::uint32_t command_size = 256U << 10U;
    static constexpr std::uint32_t vertex_size = 3U << 20U;
    static constexpr std::uint32_t upload_size = 4U << 20U;
    static constexpr std::uint32_t icons_each_block = 16;
    static constexpr std::uint32_t glyph_place = preview_pictures;
    static constexpr std::uint32_t first_icon_place = glyph_place + 1U;
    static constexpr std::uint32_t places = first_icon_place + most_icons;

    void destroy_framebuffers() noexcept;
    void upload(const DkImage& image, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height,
        const void* pixels, std::uint32_t size) noexcept;

    DkDevice device_{};
    DkQueue queue_{};
    DkCmdBuf commands_{};
    DkSwapchain swapchain_{};
    Program program_;
    Block command_memory_;
    Block vertices_;
    Block uploads_;
    Block descriptors_;
    Block samplers_;
    Block uniform_;
    Block glyph_memory_;
    DkImage glyphs_{};
    Block framebuffer_memory_;
    std::array<DkImage, framebuffers> framebuffer_{};
    std::array<DkFence, in_flight> fences_{};
    std::array<bool, in_flight> fence_used_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint32_t slice_{};
    std::uint32_t uploaded_{};
    std::uint64_t frames_{};
    std::array<std::uint32_t, 2> shown_{};
    std::vector<std::unique_ptr<Block>> icon_blocks_;
    std::vector<DkImage> icons_;
    DkImageLayout icon_layout_{};
    std::uint32_t icon_side_{};
};

} // namespace leaven::console
