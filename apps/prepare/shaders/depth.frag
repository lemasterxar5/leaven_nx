// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The street's first pass: only how far everything is, so the second one
// works out no colour that something else hides.

#version 460

layout(location = 0) out vec4 out_colour;

void main()
{
    out_colour = vec4(0.0);
}
