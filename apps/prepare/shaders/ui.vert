// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The app's pages (source/app/canvas.hpp).

#version 460

layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_across;
layout(location = 3) in vec2 in_half;
layout(location = 4) in vec4 in_style;
layout(location = 5) in vec4 in_colour;
layout(location = 6) in vec4 in_more;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec2 out_across;
layout(location = 2) flat out vec2 out_half;
layout(location = 3) flat out vec4 out_style;
layout(location = 4) out vec4 out_colour;
layout(location = 5) flat out vec4 out_more;

void main()
{
    out_uv = in_uv;
    out_across = in_across;
    out_half = in_half;
    out_style = in_style;
    out_colour = in_colour;
    out_more = in_more;
    gl_Position = vec4(in_position.x / 640.0 - 1.0, 1.0 - in_position.y / 360.0, 0.0, 1.0);
}
