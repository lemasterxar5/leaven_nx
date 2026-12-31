// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The preview's street at night: lamps that go by, wet asphalt, lit windows.
// No antialiasing on purpose, as in many of the games the upscaler is for.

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
    vec4 road;  // metres gone by; between lamps; a lamp's x and y
    vec4 eye;   // and the height of a pixel, one metre away
} s;

const vec3 lamp_colour = vec3(1.0, 0.80, 0.56);
const vec3 air = vec3(0.020, 0.030, 0.055);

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
    return mix(vec3(0.055, 0.060, 0.105), vec3(0.004, 0.006, 0.016), clamp(height, 0.0, 1.0));
}

void main()
{
    int material = int(in_material + 0.5);
    if (material == 6) {
        out_colour = vec4(sqrt(sky_at(in_uv.y * 1.7 - 0.62)), 1.0);
        return;
    }

    vec3 base = in_colour * in_colour;
    if (material == 3) {
        // A light: its own colour, whatever falls on it.
        float far_light = clamp((length(s.eye.xyz - in_position) - 25.0) / 150.0, 0.0, 0.85);
        out_colour = vec4(sqrt(mix(base * 1.1 + 0.03, air, far_light)), 1.0);
        return;
    }

    vec3 normal = normalize(in_normal);
    vec3 to_eye = normalize(s.eye.xyz - in_position);
    float along = in_position.z + s.road.x;
    vec3 glow = vec3(0.0);
    float gloss = 24.0;
    float wet = 0.12;

    if (material == 4) {
        float grain = noise(vec2(in_position.x * 3.6, along * 1.3));
        base = vec3(0.020, 0.022, 0.026) * (0.6 + 0.8 * grain);
        // Two lines of dashes and two whole ones.
        float dash = step(fract(along / 8.0), 0.42) * step(abs(abs(in_position.x) - 1.9), 0.065);
        float edge = step(abs(abs(in_position.x) - 5.55), 0.06);
        base = mix(base, vec3(0.42, 0.44, 0.47), max(dash, edge) * 0.9);
        gloss = 60.0;
        wet = 0.35 + 0.5 * smoothstep(0.35, 0.75, noise(vec2(in_position.x * 0.55, along * 0.16)));
        // What the car's own lights leave on the ground.
        float behind = max(-in_position.z - 2.1, 0.0);
        glow += vec3(0.50, 0.015, 0.02) * exp(-behind * 1.1 - in_position.x * in_position.x * 0.9) * smoothstep(-1.9, -2.5, in_position.z);
        float ahead = max(in_position.z - 2.2, 0.0);
        float across = in_position.x / (0.9 + ahead * 0.16);
        float beam = exp(-across * across) * smoothstep(2.0, 2.8, in_position.z);
        glow += vec3(0.20, 0.23, 0.28) * beam * exp(-ahead * 0.10) * (0.5 + 0.8 * grain);
        float beside = max(abs(in_position.x) - 0.85, 0.0) * 3.2;
        glow += vec3(0.05, 0.16, 0.28) * exp(-beside * sqrt(beside)) * smoothstep(2.3, 0.9, abs(in_position.z));
        // Under the car.
        vec2 under = abs(in_position.xz) - vec2(0.72, 2.0);
        float shade = smoothstep(-0.3, 0.8, max(under.x, under.y));
        base *= shade;
        wet *= 0.3 + 0.7 * shade;
    } else if (material == 5) {
        // Of each building: which windows are lit, how dark its wall is and
        // the light of its shop, if it has one.
        float seed = floor(in_colour.r * 255.0 + 0.5);
        bool shop = in_uv.y < 3.1 && in_colour.b > 0.25;
        vec2 at = in_uv / vec2(1.7, 3.1);
        vec2 cell = floor(at);
        vec2 in_cell = fract(at);
        bool front = abs(normal.y) < 0.5;
        // Far away a window is less than a pixel: their average instead.
        // Not fwidth: uam multiplies dFdy by a constant deko3d never sets, and
        // it is 0. The walls are upright, so how far they are is enough.
        vec2 size = abs(dFdx(at));
        size.y += s.eye.w / (gl_FragCoord.w * 3.1);
        float sharp = 1.0 - clamp(max(size.x, size.y) * 2.2 - 0.5, 0.0, 1.0);
        float pane = smoothstep(0.14 - size.x, 0.14 + size.x, in_cell.x) * smoothstep(0.86 + size.x, 0.86 - size.x, in_cell.x)
            * smoothstep(0.24 - size.y, 0.24 + size.y, in_cell.y) * smoothstep(0.82 + size.y, 0.82 - size.y, in_cell.y);
        float chance = hash(cell + vec2(seed * 3.0, seed * 7.0));
        float lit = step(0.62, chance);
        vec3 tint = fract(chance * 37.0) < 0.55 ? vec3(1.0, 0.70, 0.40) : vec3(0.55, 0.75, 1.0);
        tint *= 0.10 + 0.42 * fract(chance * 291.0);
        if (shop) {
            tint = (in_colour.b < 0.75 ? vec3(0.62, 0.40, 0.20) : vec3(0.22, 0.42, 0.60)) * (0.75 + 0.5 * in_cell.y);
            lit = 1.0;
        }
        base = vec3(0.10, 0.11, 0.14) * (0.5 + in_colour.g);
        // The city lights them from below.
        glow += vec3(0.010, 0.012, 0.021) * (0.6 + 0.8 * in_colour.g);
        if (front) {
            glow += mix(vec3(0.035, 0.034, 0.038), tint * lit * pane, sharp);
            base *= 1.0 - 0.6 * pane * sharp;
        }
    } else if (material == 1) {
        gloss = 90.0;
        wet = 0.55;
    } else if (material == 2) {
        gloss = 160.0;
        wet = 0.8;
    }

    // The nearest lamps.
    vec3 lit = vec3(0.0);
    vec3 shine = vec3(0.0);
    // The two it is between, on each side of the road: where one takes
    // another's place, both are as far. Nothing of theirs gets higher than
    // they are, and those of this side do not reach the walls.
    float first = (floor(along / s.road.y - 0.5) + 0.5) * s.road.y - s.road.x;
    int lamps = in_position.y > s.road.w ? 0 : material == 5 ? 2 : 4;
    for (int index = 0; index < lamps; ++index) {
        vec3 to_lamp = vec3(index < 2 ? s.road.z : -s.road.z, s.road.w, first + float(index & 1) * s.road.y) - in_position;
        float distance2 = dot(to_lamp, to_lamp);
        to_lamp *= inversesqrt(distance2);
        // They point down.
        float power = 34.0 * smoothstep(0.10, 0.75, to_lamp.y) / (6.0 + distance2);
        lit += power * max(dot(normal, to_lamp), 0.0);
        // Those of this side are behind who looks: the road does not mirror them.
        if (material < 4 || (material == 4 && index < 2)) {
            shine += power * pow(max(dot(normal, normalize(to_lamp + to_eye)), 0.0), gloss);
        }
    }
    lit = lamp_colour * lit + vec3(0.010, 0.013, 0.022) * (0.6 + 0.4 * normal.y);
    if (material == 5) {
        // A wall mirrors nothing.
        float away = clamp((length(s.eye.xyz - in_position) - 25.0) / 150.0, 0.0, 0.85);
        out_colour = vec4(sqrt(clamp(mix(base * lit + glow, air, away), 0.0, 1.0)), 1.0);
        return;
    }
    shine *= lamp_colour * gloss * 0.05;
    // The city's own light, on what is polished: brighter near the horizon.
    float facing = 1.0 - max(dot(normal, to_eye), 0.0);
    float mirror = 0.04 + 0.96 * facing * facing * facing * facing;
    vec3 seen = reflect(-to_eye, normal);
    float bands = 0.35;
    if (material == 1 || material == 2) {
        bands = smoothstep(0.35, 0.75, noise(vec2(seen.z * 5.0 + s.road.x * 0.22, seen.y * 9.0)));
    }
    vec3 city = mix(vec3(0.16, 0.19, 0.27), vec3(0.010, 0.014, 0.030), clamp(seen.y * 2.2, 0.0, 1.0)) * (0.35 + 1.5 * bands);

    vec3 shown = base * lit + glow + (shine + city * (0.25 + 2.4 * mirror)) * wet * (material == 1 ? base * 2.0 + 0.10 : vec3(0.22));
    float away = clamp((length(s.eye.xyz - in_position) - 25.0) / 150.0, 0.0, 0.85);
    out_colour = vec4(sqrt(clamp(mix(shown, air, away), 0.0, 1.0)), 1.0);
}
