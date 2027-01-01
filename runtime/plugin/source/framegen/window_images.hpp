// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The textures of the game's window as deko3d sees them: the same memory,
// mapped a second time, as the bridge's own is. What works on the finished
// picture (the antialiasing) does it there, and the full-size copy it took
// before, 8 MB at 1080p, is not made.
//
// NVN does not say how it lays a texture out, only how much it takes: they are
// each used once a strip of it, copied out by NVN and by deko3d, came out the same
// (NvnBridge::strips_seen, note()).

#include <lsfg/instrument/presentation.hpp>

#include <deko3d.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace lsfg::plugin::framegen {

class WindowImages {
public:
    static constexpr std::uint32_t max_textures = 8;

    WindowImages() noexcept = default;
    ~WindowImages();
    WindowImages(const WindowImages&) = delete;
    WindowImages& operator=(const WindowImages&) = delete;

    // Whether a texture's memory is known and deko3d can read it: a plain
    // block-linear one of four bytes a pixel, not compressed.
    [[nodiscard]] static bool can_map(const instrument::TextureRecord& texture) noexcept;

    // Those of a window, all alike. Ones not to be used are left out by a
    // record without a handle.
    [[nodiscard]] bool create(DkDevice device, std::span<const instrument::TextureRecord> textures) noexcept;

    // A texture's first rows, as wide as it is, its bytes as RGBA8: for passes
    // that sample them and store over them.
    void init_image(std::uint32_t texture, std::uint32_t rows, DkImage& image) const noexcept;
    [[nodiscard]] std::uint32_t width() const noexcept {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }

    // A strip of a texture read both ways: the same bytes, others, or all
    // alike, which says nothing.
    enum class Seen : std::uint8_t { flat, same, differs };
    void note(std::uint32_t texture, Seen seen) noexcept;
    [[nodiscard]] bool checked(const std::uint32_t texture) const noexcept {
        return texture < max_textures && maps_[texture].checked;
    }
    // This one was the same, and so was every other one tried: one frame
    // smoothed and the next one not would flicker. Not all there are: with
    // generation one of three may only ever have generated frames.
    [[nodiscard]] bool ready(const std::uint32_t texture) const noexcept {
        return ready_ && checked(texture);
    }
    // One is laid out in a way not known here: none may.
    [[nodiscard]] bool refused() const noexcept {
        return refused_;
    }

private:
    struct Map {
        DkMemBlock memory{};
        std::uint32_t offset{};
        bool tried{};
        bool checked{};
    };

    DkDevice device_{};
    std::array<Map, max_textures> maps_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t storage_size_{};
    std::uint32_t gobs_{};  // a block's height, as supposed until checked
    bool ready_{};
    bool refused_{};
};

} // namespace lsfg::plugin::framegen
