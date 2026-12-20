// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Writes a source rectangle into the whole target through the 3D engine, so
// it works on the game's window textures whatever their format and whether or
// not they are compressed (renut's 2D blits into compressed swap images hung
// the console, its port 750). Linear filtering scales; at the same size the
// samples fall on texel centres and the copy is exact.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform PresentParams {
    vec2 src_origin;  // texels
    vec2 src_size;    // texels
    vec2 tex_inv;     // 1 / the texture's size
} p;

layout(binding = 0) uniform sampler2D src;

void main()
{
    vec2 pos = p.src_origin + in_uv * p.src_size;
    vec2 c = clamp(pos, p.src_origin + 0.5, p.src_origin + p.src_size - 0.5);
    out_colour = textureLod(src, c * p.tex_inv, 0.0);
}
