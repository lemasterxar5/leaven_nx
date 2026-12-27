// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What fsr1.comp and mako_edges.comp share with mako_fast.comp: the same
// parameter block, texture and images (runtime/plugin/source/framegen/
// mako_params.hpp and gpu.cpp fill them once for whichever runs).

layout(std140, binding = 0) uniform MakoParams {
    vec2 src_size;      // the crop's size in texels
    vec2 src_origin;    // the crop's top-left texel
    vec2 tex_inv;       // 1 / the source texture's size
    vec2 out_inv;       // 1 / the output's size
    ivec2 out_size;
    ivec2 out_origin;   // always 0 (unread here, kept for the layout)
    float sharpness;    // the slider, 0 to 1
    float flat_threshold; // 0 disables the early exit
    vec2 tap_lo;        // src_origin + 0.5
    vec2 tap_hi;        // src_origin + src_size - 0.5
    vec2 edge_lo;       // src_origin - 0.5: the tap at -1 is (b - 1) + src_origin + 0.5
    vec2 edge_hi;       // src_origin + 2.5: the tap at +2
    ivec2 origin;       // ivec2(src_origin)
    ivec2 last;         // ivec2(src_size) - 1
    float sharpen;      // 3.0 * sharpness
    int both;           // the real frame's output (dst2) takes every store too: 1 as is, 2 in B, G, R order
    // By axis (0 x, 1 y):
    vec4 axis_scale[2];  // out_inv, src_size, src_origin, tex_inv
    vec4 axis_taps[2];   // tap_lo, tap_hi, edge_lo, edge_hi
    ivec4 axis_texel[2]; // origin, last (unread here, kept for the layout)
} p;

layout(binding = 0) uniform sampler2D src;
layout(binding = 0, rgba8) uniform writeonly image2D dst;
layout(binding = 1, rgba8) uniform writeonly image2D dst2;

void put(ivec2 at, vec4 v)
{
    imageStore(dst, at, v);
    if (p.both != 0) {
        imageStore(dst2, at, p.both == 2 ? v.bgra : v);
    }
}
