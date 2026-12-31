// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Rounded boxes, their borders and shadows, letters and pictures.

#version 460

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec2 in_across;
layout(location = 2) flat in vec2 in_half;
layout(location = 3) flat in vec4 in_style;  // radius, border, softness, kind
layout(location = 4) in vec4 in_colour;

layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform Screen {
    vec4 scale;  // x: pixels of the screen for each of the 720 lines
} s;

layout(binding = 0) uniform sampler2D picture;

void main()
{
    int kind = int(in_style.w + 0.5);
    vec4 colour = in_colour;
    // How the picture moves from pixel to pixel, before any branch.
    vec2 step_x = dFdx(in_uv);

    if (kind == 1) {
        colour.a *= textureLod(picture, in_uv, 0.0).r;
    } else {
        vec2 corner = abs(in_across) - in_half + in_style.x;
        float away = length(max(corner, vec2(0.0))) + min(max(corner.x, corner.y), 0.0) - in_style.x;
        float cover;
        if (in_style.z > 0.0) {
            cover = 1.0 - smoothstep(-in_style.z, in_style.z, away);
        } else {
            cover = clamp(0.5 - away * s.scale.x, 0.0, 1.0);
            if (in_style.y > 0.0) {
                cover *= clamp(0.5 + (away + in_style.y) * s.scale.x, 0.0, 1.0);
            }
        }
        colour.a *= cover;
        if (kind == 2) {
            // Four samples: a picture shown smaller keeps its thin lines.
            // Pictures keep their shape, so down is as many texels as across.
            // (dFdy is always 0 here: uam multiplies it by a constant deko3d
            // never sets.)
            vec2 texels = vec2(textureSize(picture, 0));
            vec2 step_y = vec2(0.0, step_x.x * texels.x / texels.y);
            vec3 sum = textureLod(picture, in_uv + 0.25 * step_x + 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv - 0.25 * step_x + 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv + 0.25 * step_x - 0.25 * step_y, 0.0).rgb;
            sum += textureLod(picture, in_uv - 0.25 * step_x - 0.25 * step_y, 0.0).rgb;
            colour.rgb *= sum * 0.25;
        } else if (kind == 3) {
            vec2 size = vec2(textureSize(picture, 0));
            colour.rgb *= textureLod(picture, (floor(in_uv * size) + 0.5) / size, 0.0).rgb;
        }
    }
    out_colour = colour;
}
