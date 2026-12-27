// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Smooth edges: what mako_edges.comp and fsr1.comp's second form do before
// they filter. Included after common.glsl.
//
// A game with no antialiasing draws a slanted edge as steps one texel high,
// and an upscaler only makes them bigger. But the steps say where the edge
// was: between two steps it crosses the texels' boundary halfway. So a pixel
// near such a boundary looks along it for its two ends, works out how far
// from the boundary the edge passes there (half a texel at a step, nothing
// halfway between two), and takes its colour from as far to the other side.
// Nothing is blurred: the filter that follows is the same, at a position
// moved by half a texel at most.
//
// Left as they are: an end where the edge does not go on one texel aside (a
// corner: windows, letters, boxes of the HUD), a boundary one texel long
// (texture, noise), one whose change is spread over more texels (the game
// smoothed it already), and one under the contrast below.
//
// It all comes out of a tile of texels the group loads once, 2 x 2 an
// invocation: the ones its pixels filter and up to four more on every side,
// as far as an end is looked for. No image, no pass and no memory more.

// Entry i: group column i's first base texel and the texels its pixels span
// (x, y), group row i's (z, w).
layout(std140, binding = 1) uniform MakoGroups {
    ivec4 group[256];
} g;

const int tile = 16;
shared float tile_r[tile * tile];
shared float tile_g[tile * tile];
shared float tile_b[tile * tile];
shared float tile_luma[tile * tile];

// The contrast that counts as an edge: a share of the brightest texel, and a
// floor for dark scenes.
const float edge_share = 0.33;
const float edge_floor = 0.08;

ivec2 inner_first;  // the group's first base texel (the crop's (0, 0) is 0)
ivec2 inner_count;  // the texels its pixels filter, on each axis
int reach;          // the texels more on every side: 4, or what the tile has room for (at least 2)
ivec2 tile_first;   // inner_first - reach: the tile's own first texel

void load_tile(ivec2 l, ivec2 gid)
{
    ivec4 column_group = g.group[gid.x];
    ivec4 row_group = g.group[gid.y];
    inner_first = ivec2(column_group.x, row_group.z);
    inner_count = ivec2(column_group.y, row_group.w);
    reach = min(4, (tile - max(inner_count.x, inner_count.y)) >> 1);
    tile_first = inner_first - reach;
    ivec2 count = inner_count + 2 * reach;
    ivec2 b = l * 2;
    if (b.x >= count.x || b.y >= count.y) {
        return;
    }
    ivec2 t = tile_first + b;
    // In a gather's order: (0, 1), (1, 1), (1, 0), (0, 0).
    vec4 red;
    vec4 green;
    vec4 blue;
    if (tile_first.x >= 0 && tile_first.y >= 0 && tile_first.x + count.x <= p.last.x
        && tile_first.y + count.y <= p.last.y) {
        vec2 c = (vec2(t + 1) + p.src_origin) * p.tex_inv;
        red = textureGather(src, c, 0);
        green = textureGather(src, c, 1);
        blue = textureGather(src, c, 2);
    } else {
        // Past the crop's border each texel is clamped on its own: outside
        // the crop the texture may hold anything.
        ivec2 k0 = clamp(t, ivec2(0), p.last) + p.origin;
        ivec2 k1 = clamp(t + 1, ivec2(0), p.last) + p.origin;
        vec3 t00 = texelFetch(src, k0, 0).rgb;
        vec3 t10 = texelFetch(src, ivec2(k1.x, k0.y), 0).rgb;
        vec3 t01 = texelFetch(src, ivec2(k0.x, k1.y), 0).rgb;
        vec3 t11 = texelFetch(src, k1, 0).rgb;
        red = vec4(t01.r, t11.r, t10.r, t00.r);
        green = vec4(t01.g, t11.g, t10.g, t00.g);
        blue = vec4(t01.b, t11.b, t10.b, t00.b);
    }
    vec4 luma = red * 0.2126 + green * 0.7152 + blue * 0.0722;
    int at = b.y * tile + b.x;
    tile_r[at] = red.w;
    tile_r[at + 1] = red.z;
    tile_r[at + tile] = red.x;
    tile_r[at + tile + 1] = red.y;
    tile_g[at] = green.w;
    tile_g[at + 1] = green.z;
    tile_g[at + tile] = green.x;
    tile_g[at + tile + 1] = green.y;
    tile_b[at] = blue.w;
    tile_b[at + 1] = blue.z;
    tile_b[at + tile] = blue.x;
    tile_b[at + tile + 1] = blue.y;
    tile_luma[at] = luma.w;
    tile_luma[at + 1] = luma.z;
    tile_luma[at + tile] = luma.x;
    tile_luma[at + tile + 1] = luma.y;
}

// How far to move a pixel, in texels: (0, 0) where there is no step. o: the
// pixel from the centre of its nearest texel; i: that texel in the tile.
vec2 edge_move(vec2 o, int i)
{
    float m = tile_luma[i];
    float u = tile_luma[i - tile];
    float d = tile_luma[i + tile];
    float l = tile_luma[i - 1];
    float r = tile_luma[i + 1];
    float brightest = max(m, max(max(u, d), max(l, r)));
    float darkest = min(m, min(min(u, d), min(l, r)));
    if (brightest - darkest < max(edge_floor, brightest * edge_share)) {
        return vec2(0.0);
    }

    // Which way the edge runs, as FXAA tells it.
    float ul = tile_luma[i - tile - 1];
    float ur = tile_luma[i - tile + 1];
    float dl = tile_luma[i + tile - 1];
    float dr = tile_luma[i + tile + 1];
    bool level = abs(ul + dl - 2.0 * l) + 2.0 * abs(u + d - 2.0 * m) + abs(ur + dr - 2.0 * r)
        >= abs(ul + ur - 2.0 * u) + 2.0 * abs(l + r - 2.0 * m) + abs(dl + dr - 2.0 * d);
    int across = level ? tile : 1;
    int along = level ? 1 : tile;
    float o_across = level ? o.y : o.x;
    float o_along = level ? o.x : o.y;

    // The boundary: on the pixel's side of its texel, unless the other one
    // shows over twice the contrast. From here on i is the texel before it
    // and i + across the one after.
    float before = abs((level ? u : l) - m);
    float after = abs((level ? d : r) - m);
    if (o_across < 0.0 ? before >= 0.5 * after : after < 0.5 * before) {
        i -= across;
    }
    float l0 = tile_luma[i];
    float l1 = tile_luma[i + across];
    float change = l1 - l0;

    // It goes on while its two sides keep over half of their difference, and
    // a little more for the rounding to 8 bits: exactly half is a texel the
    // game's 2x antialiasing covered in part, where the edge leaves.
    float half_change = 0.53 * change * change;
    int a = i - along;
    int b = i + along;
    bool on_a = (tile_luma[a + across] - tile_luma[a]) * change >= half_change;
    bool on_b = (tile_luma[b + across] - tile_luma[b]) * change >= half_change;
    if (!on_a && !on_b) {
        return vec2(0.0);
    }

    // All of a hard edge's change is between two texels; a smoothed one goes
    // on past them the same way. In full with under 0.15 of it past them,
    // not at all from 0.5.
    float way = change > 0.0 ? 1.0 : -1.0;
    float size = abs(change);
    float past = max(0.0, way * (tile_luma[i + 2 * across] - l1)) + max(0.0, way * (l0 - tile_luma[i - across]));
    float hard = clamp((0.5 * size - past) / (0.35 * size + 1e-6), 0.0, 1.0);
    if (hard <= 0.0) {
        return vec2(0.0);
    }

    int steps_a = 1;
    int steps_b = 1;
    for (int k = 2; k <= reach && (on_a || on_b); ++k) {
        if (on_a) {
            a -= along;
            steps_a = k;
            on_a = (tile_luma[a + across] - tile_luma[a]) * change >= half_change;
        }
        if (on_b) {
            b += along;
            steps_b = k;
            on_b = (tile_luma[b + across] - tile_luma[b]) * change >= half_change;
        }
    }
    // No end within reach: it is at least one texel further.
    steps_a += on_a ? 1 : 0;
    steps_b += on_b ? 1 : 0;

    // The nearer end. Past a step both sides are one colour, and the edge
    // goes on one texel aside, on the side that colour grew into. At a
    // corner it does not.
    float to_a = float(steps_a) - 0.5 + o_along;
    float to_b = float(steps_b) - 0.5 - o_along;
    bool nearer_a = to_a < to_b;
    if (nearer_a ? on_a : on_b) {
        return vec2(0.0);
    }
    int e = nearer_a ? a : b;
    float middle = 0.5 * (l0 + l1);
    bool grew = way * (tile_luma[e] - middle) > 0.0;
    if ((way * (tile_luma[e + across] - middle) > 0.0) != grew
        || (way * (tile_luma[grew ? e - across : e + 2 * across] - middle) > 0.0) == grew) {
        return vec2(0.0);
    }

    // Half a texel at the step, nothing halfway to the other end. And no
    // further along than the last texels before the ends: the ones past a
    // step belong to the next stretch.
    float aside = (grew ? 0.5 : -0.5) * (1.0 - 2.0 * min(to_a, to_b) / float(steps_a + steps_b - 1)) * hard;
    float back = (clamp(o_along, float(1 - steps_a), float(steps_b - 1)) - o_along) * hard;
    return level ? vec2(back, aside) : vec2(aside, back);
}
