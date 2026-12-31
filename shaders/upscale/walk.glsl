// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// How mako.comp and fsr1.comp go over the picture. Included after
// common.glsl.
//
// Each invocation takes one column of the output and walks down it through 32
// rows of the crop. A filter reads four rows of texels, and a pixel's are the
// ones the pixel above read, or all but one: each row is fetched once, and
// what the filter needs of it (summed across, its brightness) is worked out
// once and stays in registers. What depends on the column alone (the weights
// across, the texels' columns) is worked out once for the whole walk.
//
// The registers take turns: a macro's arguments 0 to 3 are the places of the
// rows above, before, after and below the pixels, and the next row down is
// the same macro with its arguments moved by one. Nothing is copied. That is
// what the macros are for.
//
// A group is 32 columns, one warp. The strips of 32 rows are counted from the
// crop's end, so that only the last cell of the last strip ends elsewhere
// than at a texel; the first strip begins above the crop, where every row is
// the crop's first.

#ifdef LSFG_EDGES
// "Smooth edges": the texels with contrast around them, for edges.comp. A
// word for every column of every strip: a bit for each of its 32 rows, the
// first one the highest, about the texel nearest to that column's pixels.
layout(std430, binding = 0) writeonly buffer Marks { uint marks[]; };

// The contrast that counts as an edge: a share of the brightest of the texel
// and the four around it, and a floor for dark scenes.
const float edge_share = 0.33;
const float edge_floor = 0.08;

int marked(int found, float dark, float bright)
{
    return found * 2 + ((bright - max(edge_floor, bright * edge_share) >= dark) ? 1 : 0);
}

// Neither the rows above the crop nor the columns past the output count.
void store_marks(int found, int first_row)
{
    bool counts = gl_GlobalInvocationID.x < uint(p.out_size.x) && first_row > -32;
    marks[(gl_WorkGroupID.y * uint(p.groups.x) + gl_WorkGroupID.x) * 32u + gl_LocalInvocationID.x]
        = counts ? uint(found) & 0xffffffffu >> max(-first_row, 0) : 0u;
}
#endif

// The strip's first row; the strips there are from this one on.
int strips_left() { return p.groups.y - int(gl_WorkGroupID.y); }
int strip_row() { return p.last.y + 1 - 32 * strips_left(); }

// The first of the output's rows from there on, and where it is, in texels
// below it.
vec2 strip_start(int first_row, float step_y)
{
    float row = max(ceil((float(first_row) + 0.5) / step_y - 0.501), 0.0);
    float below = (row + 0.5) * step_y - 0.5 - float(first_row);
    if (below < -tie) {
        row += 1.0;
        below += step_y;
    }
    return vec2(row, below);
}
