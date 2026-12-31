// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
//
// EASU and RCAS, from AMD FidelityFX Super Resolution 1.0 (ffx_fsr1.h
// v1.20210629):
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

// FSR 1 at one place of the crop, for the pixels edges.comp moves: EASU and
// RCAS term by term, as fsr1.comp does them for every other pixel (it says
// how RCAS goes in the same pass). Included after common.glsl.

// The twelve texels, named as in ffx_fsr1.h, f the pixel's base texel:
//     b c
//   e f g h
//   i j k l
//     n o
vec3 tb;
vec3 tc;
vec3 te;
vec3 tf;
vec3 tg;
vec3 th;
vec3 ti;
vec3 tj;
vec3 tk;
vec3 tl;
vec3 tn;
vec3 to;

// AMD's: green, and half of red and blue.
float brightness(vec3 c)
{
    return c.b * 0.5 + (c.r * 0.5 + c.g);
}

// AMD's APrxLoRcpF1.
float approximate_rcp(float x)
{
    return uintBitsToFloat(0x7ef07ebbu - floatBitsToUint(x));
}

// FsrEasuSetF along one axis: how much of an edge the two differences beside
// a texel make, 1 where they go the same way, 0 where they turn back.
float straightness(float whole, float one, float other)
{
    float s = clamp(abs(whole) * approximate_rcp(max(abs(one), abs(other))), 0.0, 1.0);
    return s * s;
}

vec3 colour_sum;
float weight_sum;

// FsrEasuTapF, with the kernel's terms folded: v is the tap's place with the
// window's end at 1.
void tap(vec2 v, float k, vec3 c)
{
    float s = clamp(dot(v, v), 0.0, 1.0);
    float window = s - 1.0;
    float base = s * k - 1.25;
    float w = (base * base - 0.5625) * window * window;
    colour_sum += c * w;
    weight_sum += w;
}

// f: the pixel from its base texel.
vec3 easu(vec2 f)
{
    float lb = brightness(tb);
    float lc = brightness(tc);
    float le = brightness(te);
    float lf = brightness(tf);
    float lg = brightness(tg);
    float lh = brightness(th);
    float li = brightness(ti);
    float lj = brightness(tj);
    float lk = brightness(tk);
    float ll = brightness(tl);
    float ln = brightness(tn);
    float lo = brightness(to);
    float w00 = (1.0 - f.x) * (1.0 - f.y);
    float w10 = f.x * (1.0 - f.y);
    float w01 = (1.0 - f.x) * f.y;
    float w11 = f.x * f.y;
    float gf = lg - lf;
    float jf = lj - lf;
    float kg = lk - lg;
    float kj = lk - lj;
    vec4 across = vec4(lg - le, lh - lf, lk - li, ll - lj);
    vec4 down = vec4(lj - lb, lk - lc, ln - lf, lo - lg);
    vec4 weights = vec4(w00, w10, w01, w11);
    vec2 dir = vec2(dot(across, weights), dot(down, weights));
    float len = (straightness(across.x, gf, lf - le) + straightness(down.x, jf, lf - lb)) * w00
        + (straightness(across.y, lh - lg, gf) + straightness(down.y, kg, lg - lc)) * w10
        + (straightness(across.z, kj, lj - li) + straightness(down.z, ln - lj, jf)) * w01
        + (straightness(across.w, ll - lk, kj) + straightness(down.w, lo - lk, kg)) * w11;

    float square = dot(dir, dir);
    if (square < 1.0 / 32768.0) {
        dir = vec2(1.0, dir.y);
    } else {
        dir *= inversesqrt(square);
    }
    len = len * 0.5;
    len *= len;
    float stretch = 1.0 / max(abs(dir.x), abs(dir.y));
    vec2 scale = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lobe = 0.5 - 0.29 * len;
    // The window ends at a square distance of 1 / lobe: the distances come
    // in that unit.
    scale *= sqrt(lobe);
    vec2 dx = vec2(dir.x * scale.x, -dir.y * scale.y);
    vec2 dy = vec2(dir.y * scale.x, dir.x * scale.y);
    float k = 0.5 / lobe;
    vec2 v = -(f.x * dx + f.y * dy);
    colour_sum = vec3(0.0);
    weight_sum = 0.0;
    tap(v - dy, k, tb);
    tap(v + dx - dy, k, tc);
    tap(v - dx, k, te);
    tap(v, k, tf);
    tap(v + dx, k, tg);
    tap(v + 2.0 * dx, k, th);
    tap(v - dx + dy, k, ti);
    tap(v + dy, k, tj);
    tap(v + dx + dy, k, tk);
    tap(v + 2.0 * dx + dy, k, tl);
    tap(v + 2.0 * dy, k, tn);
    tap(v + dx + 2.0 * dy, k, to);
    // Within the four nearest texels: no ringing.
    vec3 lmin = min(min(tf, tg), min(tj, tk));
    vec3 lmax = max(max(tf, tg), max(tj, tk));
    return min(lmax, max(lmin, colour_sum / weight_sum));
}

// FsrRcasF: e the pixel, the others its neighbours in the output.
vec3 rcas(vec3 e, vec3 b, vec3 d, vec3 f, vec3 h)
{
    vec3 ring_min = min(min(b, d), min(f, h));
    vec3 ring_max = max(max(b, d), max(f, h));
    // Never so much that a channel would pass 0 or 1.
    vec3 hit_min = min(ring_min, e) / max(4.0 * ring_max, 1e-6);
    vec3 hit_max = (1.0 - max(ring_max, e)) / max(4.0 - 4.0 * ring_min, 1e-6);
    vec3 lobes = max(-hit_min, -hit_max);
    float lobe = clamp(max(lobes.r, max(lobes.g, lobes.b)), -0.1875, 0.0) * p.sharpness;
    return clamp((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 0.0, 1.0);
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
    ivec4 x = clamp(ivec4(int(b.x)) + ivec4(-1, 0, 1, 2), 0, p.last.x) + p.origin.x;
    ivec4 y = clamp(ivec4(int(b.y)) + ivec4(-1, 0, 1, 2), 0, p.last.y) + p.origin.y;
    tb = texelFetch(src, ivec2(x.y, y.x), 0).rgb;
    tc = texelFetch(src, ivec2(x.z, y.x), 0).rgb;
    te = texelFetch(src, ivec2(x.x, y.y), 0).rgb;
    tf = texelFetch(src, ivec2(x.y, y.y), 0).rgb;
    tg = texelFetch(src, ivec2(x.z, y.y), 0).rgb;
    th = texelFetch(src, ivec2(x.w, y.y), 0).rgb;
    ti = texelFetch(src, ivec2(x.x, y.z), 0).rgb;
    tj = texelFetch(src, ivec2(x.y, y.z), 0).rgb;
    tk = texelFetch(src, ivec2(x.z, y.z), 0).rgb;
    tl = texelFetch(src, ivec2(x.w, y.z), 0).rgb;
    tn = texelFetch(src, ivec2(x.y, y.w), 0).rgb;
    to = texelFetch(src, ivec2(x.z, y.w), 0).rgb;
    vec2 centre = b + f + 0.5 + p.src_origin;
    vec2 pixel = p.out_inv * p.src_size;
    vec4 up = textureLod(src, clamp(centre - vec2(0.0, pixel.y), p.tap_lo, p.tap_hi) * p.tex_inv, 0.0);
    vec3 left = textureLod(src, clamp(centre - vec2(pixel.x, 0.0), p.tap_lo, p.tap_hi) * p.tex_inv, 0.0).rgb;
    vec3 right = textureLod(src, clamp(centre + vec2(pixel.x, 0.0), p.tap_lo, p.tap_hi) * p.tex_inv, 0.0).rgb;
    vec3 down = textureLod(src, clamp(centre + vec2(0.0, pixel.y), p.tap_lo, p.tap_hi) * p.tex_inv, 0.0).rgb;
    vec3 bilinear = mix(mix(tf, tg, f.x), mix(tj, tk, f.x), f.y);
    vec3 e = easu(f);
    vec3 change = 0.5 * (e - bilinear);
    e = rcas(e, clamp(up.rgb + change, 0.0, 1.0), clamp(left + change, 0.0, 1.0), clamp(right + change, 0.0, 1.0),
        clamp(down + change, 0.0, 1.0));
    put(o, vec4(e, up.a));
}
