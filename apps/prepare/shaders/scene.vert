// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The preview's street at night (source/app/scene.cpp).

#version 460

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in float in_material;
layout(location = 4) in vec4 in_colour;

layout(location = 0) out vec3 out_position;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) flat out float out_material;
layout(location = 4) out vec3 out_colour;

layout(std140, binding = 0) uniform Scene {
    mat4 to_clip;
    mat4 model;
    vec4 road;
    vec4 eye;
} s;

void main()
{
    vec4 world = s.model * vec4(in_position, 1.0);
    out_position = world.xyz;
    out_normal = mat3(s.model) * in_normal;
    out_uv = in_uv;
    out_material = in_material;
    out_colour = in_colour.rgb;
    gl_Position = s.to_clip * world;
}
