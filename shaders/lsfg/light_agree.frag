// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// LSFG's light form with less ghosting, second of its two draws: light.frag's
// blend along the chain's motion field and, where the two real frames do not
// show the same along it, the blend along the motion they agree on
// (agree.frag) as well, each weighed by how much its two texels agree.
// Weighed, never picked: a choice by pixel breaks thin things up.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform LightParams {
    vec4 reach;   // the motion field's unit in texture coordinates: xy to the frame before, zw to the new one
    vec2 weight;  // each frame's share
    vec2 cell;
    vec2 texel;
} p;

layout(binding = 0) uniform sampler2D before;
layout(binding = 1) uniform sampler2D now;
layout(binding = 2) uniform sampler2D motion;
layout(binding = 3) uniform sampler2D agreed;

// The blend, and in w how far apart its two texels are (0 to 3).
vec4 along(vec4 way)
{
    vec4 at = way * p.reach + in_uv.xyxy;
    vec3 a = textureLod(before, at.xy, 0.0).rgb;
    vec3 b = textureLod(now, at.zw, 0.0).rgb;
    vec3 apart = abs(a - b);
    return vec4(a * p.weight.x + b * p.weight.y, apart.r + apart.g + apart.b);
}

void main()
{
    vec4 own = along(textureLod(motion, in_uv, 0.0));
    vec3 colour = own.rgb;
    if (own.w > 0.03) {
        vec4 other = along(textureLod(agreed, in_uv, 0.0));
        // exp2(-3 apart) each, the agreed one's half as much again: the
        // other's share is 1 / (1 + exp2(3 (other - own)) / 1.5).
        float share = 1.0 / (1.0 + exp2(3.0 * (other.w - own.w)) * (2.0 / 3.0));
        colour = mix(colour, other.rgb, share);
    }
    out_colour = vec4(colour, 1.0);
}
