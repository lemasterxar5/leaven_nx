// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the CPU works out for mako_fast.comp, mako_edges.comp and fsr1.comp
// (and, in their first members, bilinear.comp and mako_fp16.comp): the
// std140 parameter block and the table of each group column's and group
// row's texels. No deko3d here, so the PC tests build it as it is.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen::mako {

// The tile each group loads, in texels a side (mako_fast.comp's tile).
inline constexpr std::int32_t tile = 12;
// Group columns and group rows the table holds: outputs up to 2048 a side.
// A group past them reads zeros (an unbound part of a uniform buffer), so
// its pixels fetch their own texels: the same values, only slower.
inline constexpr std::uint32_t table_lines = 256;

struct Params {
    float src_size[2];
    float src_origin[2];
    float tex_inv[2];
    float out_inv[2];
    std::int32_t out_size[2];
    std::int32_t out_origin[2];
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
    // The same values by axis (0 x, 1 y), for the invocations that work out
    // the group's columns (x) and rows (y) in one piece of code.
    float axis_scale[2][4];         // out_inv, src_size, src_origin, tex_inv
    float axis_taps[2][4];          // tap_lo, tap_hi, edge_lo, edge_hi
    std::int32_t axis_texel[2][4];  // origin, last, 0, 0
};
static_assert(sizeof(Params) == 208 && sizeof(Params) % 16 == 0);
// The std140 offsets the shaders read them at.
static_assert(offsetof(Params, tap_lo) == 56 && offsetof(Params, origin) == 88 && offsetof(Params, last) == 96
    && offsetof(Params, sharpen) == 104 && offsetof(Params, both) == 108 && offsetof(Params, axis_scale) == 112
    && offsetof(Params, axis_taps) == 144 && offsetof(Params, axis_texel) == 176);

// One entry per group column and per group row: entry i holds column i's
// first base texel and the texels its pixels span (x), and row i's (y).
struct GroupLine {
    std::int32_t column_base;
    std::int32_t column_span;
    std::int32_t row_base;
    std::int32_t row_span;
};
using GroupTable = std::array<GroupLine, table_lines>;
static_assert(sizeof(GroupTable) == table_lines * 16);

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
    Params p{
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
        {},
        {},
        {},
    };
    for (int axis = 0; axis < 2; ++axis) {
        p.axis_scale[axis][0] = p.out_inv[axis];
        p.axis_scale[axis][1] = p.src_size[axis];
        p.axis_scale[axis][2] = p.src_origin[axis];
        p.axis_scale[axis][3] = p.tex_inv[axis];
        p.axis_taps[axis][0] = p.tap_lo[axis];
        p.axis_taps[axis][1] = p.tap_hi[axis];
        p.axis_taps[axis][2] = p.edge_lo[axis];
        p.axis_taps[axis][3] = p.edge_hi[axis];
        p.axis_texel[axis][0] = p.origin[axis];
        p.axis_texel[axis][1] = p.last[axis];
        p.axis_texel[axis][2] = 0;
        p.axis_texel[axis][3] = 0;
    }
    return p;
}

// A pixel's base texel along one axis, as the shader works it out: the same
// single-precision operations (the product, then the fused multiply-add).
// The shader never depends on it being so: a texel the table leaves out of a
// group's tile is fetched by the pixel itself.
[[nodiscard]] inline std::int32_t base_texel(const std::uint32_t pixel, const float out_inv, const float src_size) noexcept {
    const float uv = (static_cast<float>(pixel) + 0.5F) * out_inv;
    return static_cast<std::int32_t>(std::floor(std::fma(uv, src_size, -0.5F)));
}

[[nodiscard]] inline GroupTable groups(const Params& p) noexcept {
    GroupTable table{};
    const auto line = [](const std::uint32_t group, const std::int32_t size, const float out_inv, const float src_size,
                          std::int32_t& base, std::int32_t& span) {
        const std::uint32_t first = group * 8U;
        const std::uint32_t last = std::min(first + 7U, static_cast<std::uint32_t>(size) - 1U);
        base = base_texel(first, out_inv, src_size);
        // The last pixel's base texel and the next one.
        span = std::min(base_texel(last, out_inv, src_size) + 2 - base, tile);
    };
    const std::uint32_t columns = std::min((static_cast<std::uint32_t>(p.out_size[0]) + 7U) / 8U, table_lines);
    const std::uint32_t rows = std::min((static_cast<std::uint32_t>(p.out_size[1]) + 7U) / 8U, table_lines);
    for (std::uint32_t group = 0; group < columns; ++group) {
        line(group, p.out_size[0], p.out_inv[0], p.src_size[0], table[group].column_base, table[group].column_span);
    }
    for (std::uint32_t group = 0; group < rows; ++group) {
        line(group, p.out_size[1], p.out_inv[1], p.src_size[1], table[group].row_base, table[group].row_span);
    }
    return table;
}

// Whether the forms that straighten edges (shaders/upscale/edges.glsl) can
// take a pass: they read the tile without asking whether a texel is in it,
// so the table has to have every group and no span may be cut short. True for
// every output up to 2048 a side and every crop up to 1.4 times the output.
[[nodiscard]] constexpr bool edges_fit(const std::uint32_t crop_width, const std::uint32_t crop_height,
    const std::uint32_t dst_width, const std::uint32_t dst_height) noexcept {
    const auto side = [](const std::uint32_t crop, const std::uint32_t dst) {
        return crop != 0 && dst != 0 && dst <= table_lines * 8U && std::uint64_t{crop} * 5U <= std::uint64_t{dst} * 7U;
    };
    return side(crop_width, dst_width) && side(crop_height, dst_height);
}

// The table entries a dispatch of this output reads.
[[nodiscard]] inline std::uint32_t group_lines(const Params& p) noexcept {
    const std::uint32_t columns = (static_cast<std::uint32_t>(p.out_size[0]) + 7U) / 8U;
    const std::uint32_t rows = (static_cast<std::uint32_t>(p.out_size[1]) + 7U) / 8U;
    return std::min(std::max(columns, rows), table_lines);
}

} // namespace lsfg::plugin::framegen::mako
