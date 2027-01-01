// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What every pass of Mako and FSR 1 shares: the parameter block, the texture
// and the images (runtime/plugin/source/framegen/mako_params.hpp and gpu.cpp
// fill them once for whichever runs).

layout(std140, binding = 0) uniform MakoParams {
    vec2 src_size;      // the crop's size in texels
    vec2 src_origin;    // the crop's top-left texel
    vec2 tex_inv;       // 1 / the source texture's size
    vec2 out_inv;       // 1 / the output's size
    ivec2 out_size;
    ivec2 out_origin;   // the first pixel, for the passes that go pixel by pixel (unread here)
    float sharpness;    // the slider, 0 to 1
    float flat_threshold; // "Skip flat areas"; 0 with it off
    vec2 tap_lo;        // src_origin + 0.5
    vec2 tap_hi;        // src_origin + src_size - 0.5
    vec2 edge_lo;       // src_origin - 0.5: the tap at -1 is (b - 1) + src_origin + 0.5
    vec2 edge_hi;       // src_origin + 2.5: the tap at +2
    ivec2 origin;       // ivec2(src_origin)
    ivec2 last;         // ivec2(src_size) - 1
    float sharpen;      // 3.0 * sharpness
    int both;           // the real frame's output (dst2) takes every store too: 1 as is, 2 in B, G, R order
    ivec2 groups;       // the walk's groups: 32 columns of the output, 32 rows of the crop;
                        // down, the ones from this dispatch's first to the crop's end
    int first_edge;     // groups of edges.comp before this dispatch's first one, under a strip
    int unused;
} p;

layout(binding = 0) uniform sampler2D src;
layout(binding = 0, rgba8) uniform writeonly image2D dst;
layout(binding = 1, rgba8) uniform writeonly image2D dst2;

// A pixel right on a texel's centre goes with what comes after it, and so
// does one halfway between two, however its position rounds. No other gets
// this near: positions are whole multiples of 0.5 / the output's size.
const float tie = 0.0001;

const vec3 to_luma = vec3(0.2126, 0.7152, 0.0722);

void put(ivec2 at, vec4 v)
{
    imageStore(dst, at, v);
    if (p.both != 0) {
        imageStore(dst2, at, p.both == 2 ? v.bgra : v);
    }
}
