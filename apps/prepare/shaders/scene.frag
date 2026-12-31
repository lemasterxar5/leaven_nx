// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The preview's windmill: each material's pattern and a sun. No
// antialiasing on purpose, as in many of the games the upscaler is for.

#version 460

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) flat in float in_material;
layout(location = 4) in vec3 in_colour;

layout(location = 0) out vec4 out_colour;

layout(std140, binding = 0) uniform Scene {
    mat4 to_clip;
    mat4 model;
    vec4 sun;
    vec4 eye;
} s;

float hash(vec2 p)
{
    p = fract(p * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    return fract((p.x + p.y) * p.x);
}

float noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),
        mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

vec3 sky_at(float height)
{
    return mix(vec3(0.98, 0.86, 0.70), vec3(0.36, 0.60, 0.82), clamp(height, 0.0, 1.0));
}

void main()
{
    int material = int(in_material + 0.5);
    if (material == 10) {
        out_colour = vec4(sky_at(in_uv.y * 1.05 - 0.02), 1.0);
        return;
    }

    vec3 colour = in_colour * in_colour;
    vec3 normal = normalize(in_normal);
    float shine = 0.0;
    float soft = 0.0;

    if (material == 1) {
        vec2 at = in_uv * vec2(3.4, 7.4);
        at.x += 0.5 * mod(floor(at.y), 2.0);
        vec2 cell = floor(at);
        vec2 in_cell = fract(at);
        float mortar = step(0.055, in_cell.x) * step(0.10, in_cell.y);
        float tone = hash(cell + 7.0);
        colour *= 0.66 + 0.52 * tone;
        colour = mix(vec3(0.66, 0.58, 0.48), colour, mortar);
    } else if (material == 2) {
        float plank = floor(in_uv.x * 7.0);
        float grain = noise(vec2(in_uv.x * 46.0 + plank * 9.0, in_uv.y * 3.0));
        colour *= 0.74 + 0.42 * grain;
        colour *= mix(0.55, 1.0, step(0.07, fract(in_uv.x * 7.0)));
    } else if (material == 3) {
        float blades = noise(in_position.xz * 9.0 + in_position.y * 5.0);
        float patches = noise(in_position.xz * 1.3 + in_position.y);
        colour *= 0.62 + 0.42 * blades + 0.34 * patches;
    } else if (material == 4) {
        vec2 at = vec2(in_uv.x * 4.6, in_uv.y * 8.5);
        at.x += 0.5 * mod(floor(at.y), 2.0);
        float tone = hash(floor(at) + 3.0);
        float edge = smoothstep(0.0, 0.22, fract(at.y)) * step(0.05, fract(at.x));
        colour *= (0.70 + 0.55 * tone) * mix(0.42, 1.0, edge);
    } else if (material == 5) {
        float weave = 0.5 + 0.5 * sin(in_uv.y * 24.0);
        colour *= 0.86 + 0.10 * weave + 0.08 * noise(in_uv * 14.0);
        soft = 0.35;
    } else if (material == 6) {
        shine = 1.0;
    } else if (material == 7) {
        colour *= 0.55 + 0.62 * clamp(in_position.y * 1.3, 0.0, 1.0);
        soft = 0.6;
    } else if (material == 8) {
        colour *= 0.62 + 0.62 * noise(in_position.xy * 3.1 + in_position.zz * 2.3);
    } else if (material == 9) {
        soft = 0.75;
    }

    vec3 to_eye = normalize(s.eye.xyz - in_position);
    float sun = dot(normal, s.sun.xyz);
    sun = mix(max(sun, 0.0), 0.5 + 0.5 * sun, soft);
    // Darker near the ground and under what sticks out.
    float open = 0.72 + 0.28 * clamp(in_position.y * 0.8 + 0.6, 0.0, 1.0);
    vec3 ambient = mix(vec3(0.34, 0.27, 0.22), vec3(0.44, 0.55, 0.70), 0.5 + 0.5 * normal.y) * open;
    vec3 lit = colour * (ambient * 0.85 + vec3(1.25, 1.08, 0.84) * sun);
    if (shine > 0.0) {
        float glance = pow(1.0 - max(dot(normal, to_eye), 0.0), 3.0);
        vec3 half_way = normalize(to_eye + s.sun.xyz);
        lit += sky_at(0.6 + 0.4 * normal.y) * (0.16 + 0.7 * glance) + vec3(1.0, 0.9, 0.7) * pow(max(dot(normal, half_way), 0.0), 60.0);
    }

    // Further away, more of the air's colour.
    float far = clamp((length(s.eye.xyz - in_position) - 19.0) / 34.0, 0.0, 0.62);
    vec3 shown = sqrt(clamp(lit, 0.0, 1.0));
    out_colour = vec4(mix(shown, sky_at(0.45), far), 1.0);
}
