// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), eugeniosegala (MAKO)
// SPDX-License-Identifier: GPL-3.0-or-later

// MAKO's filter at one place of the crop, for the pixels edges.comp moves:
// renut's fast form (ui_upscale_mako_fast_ps.deko3d.glsl), eight bilinear
// samples and the four texels its clamps load, which are the ninth. The same
// formula as mako.comp. Included after common.glsl.

// makoCubicWeights, folded for the samples: -1, the middle two summed, +2,
// and the second one's share of the middle.
vec4 folded_weights(float f)
{
    const float t = 0.8;
    float f2 = f * f;
    float f3 = f2 * f;
    float w1 = 1.0 + (t - 3.0) * f2 + (2.0 - t) * f3;
    float w2 = t * f + (3.0 - 2.0 * t) * f2 + (t - 2.0) * f3;
    float inner = w1 + w2;
    return vec4(t * (-f + 2.0 * f2 - f3), inner, t * (-f2 + f3), w2 / inner);
}

// The output's pixel o, looking move texels aside.
void filter_at(ivec2 o, vec2 move)
{
    vec2 pos = (vec2(o) + 0.5) * (p.out_inv * p.src_size) - 0.5;
    vec2 b = floor(pos + tie);
    vec2 f = pos - b + move;
    // Many land right on a texel's centre.
    vec2 whole = floor(f + tie);
    b += whole;
    f = max(f - whole, 0.0);
    vec4 cw = folded_weights(f.x);
    vec4 rw = folded_weights(f.y);
    vec3 cx = clamp(vec3(b.x) + vec3(p.edge_lo.x, cw.w + p.tap_lo.x, p.edge_hi.x), p.tap_lo.x, p.tap_hi.x) * p.tex_inv.x;
    vec3 ry = clamp(vec3(b.y) + vec3(p.edge_lo.y, rw.w + p.tap_lo.y, p.edge_hi.y), p.tap_lo.y, p.tap_hi.y) * p.tex_inv.y;
    ivec2 k0 = clamp(ivec2(b), ivec2(0), p.last) + p.origin;
    ivec2 k1 = clamp(ivec2(b) + 1, ivec2(0), p.last) + p.origin;
    vec4 above = textureLod(src, vec2(cx.y, ry.x), 0.0);
    vec3 rec = above.rgb * (cw.y * rw.x);
    rec += textureLod(src, vec2(cx.x, ry.x), 0.0).rgb * (cw.x * rw.x);
    rec += textureLod(src, vec2(cx.z, ry.x), 0.0).rgb * (cw.z * rw.x);
    rec += textureLod(src, vec2(cx.x, ry.y), 0.0).rgb * (cw.x * rw.y);
    rec += textureLod(src, vec2(cx.z, ry.y), 0.0).rgb * (cw.z * rw.y);
    rec += textureLod(src, vec2(cx.x, ry.z), 0.0).rgb * (cw.x * rw.z);
    rec += textureLod(src, vec2(cx.y, ry.z), 0.0).rgb * (cw.y * rw.z);
    rec += textureLod(src, vec2(cx.z, ry.z), 0.0).rgb * (cw.z * rw.z);
    vec3 t00 = texelFetch(src, k0, 0).rgb;
    vec3 t10 = texelFetch(src, ivec2(k1.x, k0.y), 0).rgb;
    vec3 t01 = texelFetch(src, ivec2(k0.x, k1.y), 0).rgb;
    vec3 t11 = texelFetch(src, k1, 0).rgb;
    rec += mix(mix(t00, t10, cw.w), mix(t01, t11, cw.w), rw.w) * (cw.y * rw.y);
    vec3 lmin = min(min(t00, t10), min(t01, t11));
    vec3 lmax = max(max(t00, t10), max(t01, t11));
    rec = clamp(rec, lmin, lmax);
    float l00 = dot(t00, to_luma);
    float l10 = dot(t10, to_luma);
    float l01 = dot(t01, to_luma);
    float l11 = dot(t11, to_luma);
    float contrast = max(max(l00, l10), max(l01, l11)) - min(min(l00, l10), min(l01, l11));
    float ring = smoothstep(0.06, 0.30, contrast);
    float level = abs(l10 - l00) + abs(l11 - l01);
    float up = abs(l01 - l00) + abs(l11 - l10);
    float confidence = abs(level - up) / (level + up + 0.0001);
    float gain = p.sharpen * (0.18 + 0.14 * confidence) * (1.0 - 0.45 * ring);
    vec3 bilinear = mix(mix(t00, t10, f.x), mix(t01, t11, f.x), f.y);
    vec3 base = mix(rec, bilinear, ring * 0.22);
    vec3 sharp = base + (base - 0.25 * (t00 + t10 + t01 + t11)) * gain;
    float envelope = 0.06 + 0.24 * contrast;
    put(o, vec4(clamp(sharp, lmin - envelope, lmax + envelope), above.a));
}
