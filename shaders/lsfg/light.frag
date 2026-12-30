// Copyright 2026 KazekiKitten (fh1-nx), ChanseyIsTheBest (renut_nx_ultimate_base), lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// LSFG's light form (runtime/backend light.hpp, renut's port 1210): the
// generated frame drawn from the two real frames along the chain's motion
// field, in place of the chain's last passes. Drawn with present.vert into
// the frame's output, at the output's size.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform LightParams {
    vec4 reach;   // the motion field's unit in texture coordinates: xy to the frame before, zw to the new one
    vec2 weight;  // each frame's share
} p;

layout(binding = 0) uniform sampler2D before;
layout(binding = 1) uniform sampler2D now;
layout(binding = 2) uniform sampler2D motion;

void main()
{
    vec4 at = textureLod(motion, in_uv, 0.0) * p.reach + in_uv.xyxy;
    out_colour = vec4(textureLod(before, at.xy, 0.0).rgb * p.weight.x + textureLod(now, at.zw, 0.0).rgb * p.weight.y, 1.0);
}
