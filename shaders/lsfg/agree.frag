// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// LSFG's light form with less ghosting (runtime/backend light.hpp), first of
// its two draws: for each cell of 16 of the generator's pixels, the motion the
// two real frames agree on best. The field's own, one of its neighbours' or
// none at all: at the edge of something that moves the field's is a mix of
// two motions, and along it neither frame shows what the other does, which is
// the double image. Each is tried on a patch of the brightness the chain
// itself works on, the cell's size, so a whole area takes the same one. The
// same pixels at any flow scale. Drawn with present.vert.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_motion;

layout(std140, binding = 0) uniform LightParams {
    vec4 reach;   // the motion field's unit in texture coordinates: xy to the frame before, zw to the new one
    vec2 weight;  // each frame's share
    vec2 cell;    // one cell of the image drawn, in texture coordinates
    vec2 texel;   // the patch's step, half a cell
} p;

layout(binding = 0) uniform sampler2D before;  // brightness of the frame before
layout(binding = 1) uniform sampler2D now;     // and of the new one
layout(binding = 2) uniform sampler2D motion;

// Another motion has to agree better than the field's own by this much, and
// where that one agrees to begin with nothing else is tried.
const float own_favour = 0.002;
const float still_favour = 0.003;
const float agrees = 0.005;

float at(vec2 a, vec2 b, vec2 offset)
{
    vec2 o = offset * p.texel;
    return abs(textureLod(before, a + o, 0.0).r - textureLod(now, b + o, 0.0).r);
}

float difference(vec4 way)
{
    vec4 ends = way * p.reach + in_uv.xyxy;
    vec2 a = ends.xy;
    vec2 b = ends.zw;
    float sum = at(a, b, vec2(0.0, 0.0));
    sum += at(a, b, vec2(1.0, 0.0));
    sum += at(a, b, vec2(-1.0, 0.0));
    sum += at(a, b, vec2(0.0, 1.0));
    sum += at(a, b, vec2(0.0, -1.0));
    sum += at(a, b, vec2(1.0, 1.0));
    sum += at(a, b, vec2(-1.0, -1.0));
    sum += at(a, b, vec2(1.0, -1.0));
    sum += at(a, b, vec2(-1.0, 1.0));
    return sum / 9.0;
}

vec4 best_way;
float best;

void consider(vec4 way, float favour)
{
    float found = difference(way) + favour;
    if (found < best) {
        best = found;
        best_way = way;
    }
}

void neighbour(vec2 cells)
{
    consider(textureLod(motion, in_uv + cells * p.cell, 0.0), own_favour);
}

void main()
{
    best_way = textureLod(motion, in_uv, 0.0);
    best = difference(best_way);
    if (best >= agrees) {
        neighbour(vec2(2.0, 1.0));
        neighbour(vec2(-1.0, 2.0));
        neighbour(vec2(-2.0, -1.0));
        neighbour(vec2(1.0, -2.0));
        neighbour(vec2(3.0, -1.0));
        neighbour(vec2(1.0, 3.0));
        neighbour(vec2(-3.0, 1.0));
        neighbour(vec2(-1.0, -3.0));
        consider(vec4(0.0), still_favour);
    }
    out_motion = best_way;
}
