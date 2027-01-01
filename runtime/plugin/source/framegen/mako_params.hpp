// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the CPU works out for the upscaler's passes: their std140 parameter
// block (shaders/upscale/common.glsl; bilinear.comp and mako_fp16.comp read
// its first members) and how many groups they take. No deko3d here, so the
// PC tests build it as it is.
#pragma once

#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen::mako {

struct Params {
    float src_size[2];
    float src_origin[2];
    float tex_inv[2];
    float out_inv[2];
    std::int32_t out_size[2];
    std::int32_t out_origin[2];  // this dispatch's first pixel, in the passes that go pixel by pixel
    float sharpness;
    float flat_threshold;
    // Worked out once here instead of in every invocation: the texel values
    // are whole or half texels, exact in single precision in any order, and
    // the product is the one the shader made.
    float tap_lo[2];       // src_origin + 0.5
    float tap_hi[2];       // src_origin + src_size - 0.5
    float edge_lo[2];      // src_origin - 0.5: the tap at -1 is (b - 1) + src_origin + 0.5
    float edge_hi[2];      // src_origin + 2.5: the tap at +2
    std::int32_t origin[2];  // int(src_origin)
    std::int32_t last[2];    // int(src_size) - 1
    float sharpen;           // 3 * sharpness, the same single-precision product
    std::int32_t both;       // the second image (the real frame's output) takes every store too: 1 as is, 2 B, G, R
    std::int32_t groups[2];  // of the walk: walk_columns and walk_strips, or the strips from this dispatch's first one on
    std::int32_t first_edge;  // groups of "Smooth edges" before this dispatch's first, less than a strip's
    std::int32_t unused;
};
static_assert(sizeof(Params) == 128 && sizeof(Params) % 16 == 0);
// The std140 offsets the shaders read them at.
static_assert(offsetof(Params, tap_lo) == 56 && offsetof(Params, origin) == 88 && offsetof(Params, last) == 96
    && offsetof(Params, sharpen) == 104 && offsetof(Params, both) == 108 && offsetof(Params, groups) == 112);

// The walk (shaders/upscale/walk.glsl): a group takes 32 columns of the
// output down through 32 rows of the crop. The strips are counted from the
// crop's end and the first one begins above the crop: there is always at
// least one row before its first.
[[nodiscard]] constexpr std::uint32_t walk_columns(const std::uint32_t dst_width) noexcept {
    return (dst_width + 31U) / 32U;
}
[[nodiscard]] constexpr std::uint32_t walk_strips(const std::uint32_t crop_height) noexcept {
    return (crop_height + 32U) / 32U;
}
// With "Smooth edges" the walk leaves a word for each of its invocations, and
// shaders/upscale/edges.comp follows with four groups a strip.
inline constexpr std::uint32_t edge_groups = 4;
[[nodiscard]] constexpr std::uint32_t marks_bytes(const std::uint32_t dst_width, const std::uint32_t crop_height) noexcept {
    return walk_columns(dst_width) * walk_strips(crop_height) * 32U * 4U;
}

struct Inputs {
    std::uint32_t crop_x, crop_y, crop_width, crop_height;  // the game's rectangle in the source texture
    std::uint32_t src_width, src_height;                    // the source texture
    std::uint32_t dst_width, dst_height;                    // the output
    float sharpness;
    float flat;
    std::int32_t both;  // 0, 1, or 2 (B, G, R order)
};

[[nodiscard]] inline Params params(const Inputs& in) noexcept {
    const float origin_x = static_cast<float>(in.crop_x);
    const float origin_y = static_cast<float>(in.crop_y);
    const float size_x = static_cast<float>(in.crop_width);
    const float size_y = static_cast<float>(in.crop_height);
    return Params{
        {size_x, size_y},
        {origin_x, origin_y},
        {1.0F / static_cast<float>(in.src_width), 1.0F / static_cast<float>(in.src_height)},
        {1.0F / static_cast<float>(in.dst_width), 1.0F / static_cast<float>(in.dst_height)},
        {static_cast<std::int32_t>(in.dst_width), static_cast<std::int32_t>(in.dst_height)},
        {0, 0},
        in.sharpness,
        in.flat,
        {origin_x + 0.5F, origin_y + 0.5F},
        {origin_x + size_x - 0.5F, origin_y + size_y - 0.5F},
        {origin_x - 0.5F, origin_y - 0.5F},
        {origin_x + 2.5F, origin_y + 2.5F},
        {static_cast<std::int32_t>(in.crop_x), static_cast<std::int32_t>(in.crop_y)},
        {static_cast<std::int32_t>(in.crop_width) - 1, static_cast<std::int32_t>(in.crop_height) - 1},
        3.0F * in.sharpness,
        in.both,
        {static_cast<std::int32_t>(walk_columns(in.dst_width)), static_cast<std::int32_t>(walk_strips(in.crop_height))},
        0,
        0,
    };
}

} // namespace lsfg::plugin::framegen::mako
