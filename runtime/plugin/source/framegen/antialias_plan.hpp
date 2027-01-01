// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the CPU works out for the antialiasing's passes (shaders/aa): their
// parameter block, how many groups they take, and what they need to write
// down between one and the next and where it goes. No deko3d here, so the PC
// tests build it as it is.
#pragma once

#include <lsfg/common/protocol.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen::aa {

using Kind = protocol::Antialiasing;

struct Params {  // std140, as the AaParams of shaders/aa/common.glsl
    std::int32_t size[2];
    float tex_inv[2];
    std::uint32_t across;
    std::uint32_t room;
    std::uint32_t more;
    std::uint32_t unused;
    float luma[4];
};
static_assert(sizeof(Params) == 48 && offsetof(Params, luma) == 32);

inline constexpr std::uint32_t tile = 32;
[[nodiscard]] constexpr std::uint32_t tiles(const std::uint32_t pixels) noexcept {
    return (pixels + tile - 1U) / tile;
}

// The marks: SMAA's edges, 512 bytes for each tile and for the border around
// them; FXAA's pixels, a bit each and a word more for each tile.
[[nodiscard]] constexpr std::size_t marks_bytes(
    const Kind kind, const std::uint32_t width, const std::uint32_t height) noexcept {
    if (kind == Kind::smaa) {
        return (std::size_t{tiles(height) + 2U} * (tiles(width) + 1U) + 1U) * 512U;
    }
    return std::size_t{tiles(width)} * tiles(height) * 33U * 4U;
}

// The list of colours that wait for the last pass. SMAA's, 8 bytes each, has
// the pixels at the tiles' borders: the pictures tried left 6000 at 1080p.
// FXAA's, 4 bytes each, has every pixel it changes: up to 26 in 100 there,
// and 34 at 720p. One that does not fit is written at once: the picture is
// good, but its neighbours may see it changed already.
inline constexpr std::uint32_t late_pixels = 16384;
[[nodiscard]] constexpr std::uint32_t entry_bytes(const Kind kind) noexcept {
    return kind == Kind::smaa ? 8U : 4U;
}
[[nodiscard]] constexpr std::uint32_t list_pixels(
    const Kind kind, const std::uint32_t width, const std::uint32_t height) noexcept {
    return kind == Kind::smaa ? late_pixels : (width * height * 9U + 24U) / 25U;
}

// Memory free while the passes run: images of the frame's that nothing has
// written yet.
struct Scratch {
    std::uint64_t address{};
    std::size_t bytes{};
};

// Where the marks and the list go: one piece may take both, and FXAA's list
// goes on in the second one.
struct Places {
    std::uint64_t marks{};
    std::uint64_t list{};
    std::uint64_t more{};
    std::uint32_t room{};       // entries
    std::uint32_t more_room{};
    bool fits{};
};

inline constexpr std::size_t alignment = 256;

[[nodiscard]] constexpr Places place(const Kind kind, const std::uint32_t width, const std::uint32_t height,
    const Scratch first, const Scratch second) noexcept {
    const std::size_t marks = (marks_bytes(kind, width, height) + alignment - 1U) / alignment * alignment;
    const std::size_t entry = entry_bytes(kind);
    const std::size_t most = kind == Kind::smaa ? std::size_t{late_pixels} : std::size_t{width} * height;
    const std::size_t need = list_pixels(kind, width, height);
    Places best;
    std::size_t best_room = 0;
    for (const bool swap : {false, true}) {
        const Scratch with = swap ? second : first;
        const Scratch other = swap ? first : second;
        if (with.bytes < marks) {
            continue;
        }
        // The larger rest first: one is enough more often.
        const std::size_t rest = std::min((with.bytes - marks) / entry, most);
        const std::size_t whole = std::min(other.bytes / entry, most);
        Places at;
        at.marks = with.address;
        const bool rest_first = rest >= whole;
        at.list = rest_first ? with.address + marks : other.address;
        at.more = rest_first ? other.address : with.address + marks;
        std::size_t room = rest_first ? rest : whole;
        std::size_t more = kind == Kind::smaa ? 0U : std::min(rest_first ? whole : rest, most - room);
        if (more == 0) {
            at.more = at.list;  // a buffer that is there, never written
        }
        at.room = static_cast<std::uint32_t>(room);
        at.more_room = static_cast<std::uint32_t>(more);
        at.fits = room + more >= need;
        if (at.fits && (!best.fits || room + more > best_room)) {
            best = at;
            best_room = room + more;
        }
    }
    return best;
}

// A block of its own for both, when what is free does not do.
[[nodiscard]] constexpr std::size_t own_bytes(
    const Kind kind, const std::uint32_t width, const std::uint32_t height) noexcept {
    return (marks_bytes(kind, width, height) + alignment - 1U) / alignment * alignment
        + std::size_t{list_pixels(kind, width, height)} * entry_bytes(kind);
}

// A picture is read this far past its right edge: in a wider texture its last
// column goes on there, as it does past the edge of a texture of its own.
inline constexpr std::uint32_t margin = 8;

// bgr: the picture's channels are in B, G, R order. across, down: the size of
// the texture it is in, from its first pixel on.
[[nodiscard]] constexpr Params params(const std::uint32_t width, const std::uint32_t height, const Places& at,
    const bool bgr, const std::uint32_t across, const std::uint32_t down) noexcept {
    // A brightness of 65535 in all, SMAA's shares of each channel.
    constexpr float red = 65535.0F * 0.2126F;
    constexpr float green = 65535.0F * 0.7152F;
    constexpr float blue = 65535.0F * 0.0722F;
    return Params{{static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)},
        {1.0F / static_cast<float>(across), 1.0F / static_cast<float>(down)}, tiles(width) + 1U, at.room, at.more_room,
        0U, {bgr ? blue : red, green, bgr ? red : blue, 0.0F}};
}

// Groups of each pass, across and down. The third is SMAA's alone.
struct Groups {
    std::uint32_t x{};
    std::uint32_t y{};
};
[[nodiscard]] constexpr Groups groups(const Kind kind, const std::uint32_t pass, const std::uint32_t width,
    const std::uint32_t height) noexcept {
    if (kind == Kind::smaa && pass == 0) {
        return {tiles(width) + 1U, tiles(height) + 2U};
    }
    if (kind == Kind::smaa && pass == 2) {
        return {late_pixels / 32U, 1U};
    }
    return {tiles(width), tiles(height)};
}
[[nodiscard]] constexpr std::uint32_t passes(const Kind kind) noexcept {
    return kind == Kind::smaa ? 3U : kind == Kind::fxaa ? 2U : 0U;
}

} // namespace lsfg::plugin::framegen::aa
