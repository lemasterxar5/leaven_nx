// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// One triangle that covers the target; the fragment stage maps it onto the
// source rectangle.

#version 460

layout(location = 0) out vec2 out_uv;

void main()
{
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    // deko3d's clip space has y up: the texture's first row goes to the
    // bottom of the target unless the coordinate is turned (the generated
    // frames came out upside down on the console).
    out_uv = vec2(corner.x, 1.0 - corner.y);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
