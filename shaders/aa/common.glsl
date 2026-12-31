// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the antialiasing passes share (Gpu::antialias, aa::Params): they work on the picture itself, in
// tiles of 32 x 32 pixels, and write over it.
layout(std140, binding = 0) uniform AaParams {
    ivec2 size;     // the picture's, and the texture's
    vec2 tex_inv;   // 1 / size
    uint across;    // tiles in a row of them, and one more
    uint room;      // pixels the list holds
    uint more;      // and its second part (FXAA)
    vec4 luma;      // a colour's brightness, of 65535 (its channels in B, G, R order in some windows)
} p;
layout(binding = 0) uniform sampler2D src;
