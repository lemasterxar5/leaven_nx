// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base)
// SPDX-License-Identifier: GPL-3.0-or-later

// The upscaler's passes. The first part is a port of renut's
// tools/tests/mako_upscale_test.py to C++ (no numpy on the build machines),
// about the formula:
//   - the nine-sample form equals MAKO's plain 4x4 cubic (tension 0.8);
//   - the fast form (eight samples, the middle tap from the four loaded
//     texels: mako_at.glsl and mako_fp16.comp) equals the nine-sample form;
//   - clamping sample coordinates to the crop's texel centres is exactly
//     MAKO's clamp to edge, for a crop smaller than its texture;
//   - FP16 accumulation (renut_mako_fp16) stays within half-precision error;
//   - what the arithmetic promises: flat stays flat, sharpness 0 stays in the
//     2x2 range, the result inside MAKO's envelope and never below 0.
// The second runs the shaders themselves, compiled as C++ (glsl.hpp):
//   - the walk down the columns stores every pixel of the output, none
//     outside, and the same value where two groups do the same one; the
//     second image gets it too;
//   - mako.comp is MAKO's plain cubic, and fsr1.comp is EASU and RCAS as AMD
//     writes them (fsr1_at.glsl), with junk around the crop;
//   - a one-colour picture stays the same 256 values;
//   - "Smooth edges" moves the pixels a plain reading of the rule moves
//     (edge_move, below), as far, and leaves the others alone;
//   - that rule: a stepped line comes out nearer to the true one, and
//     corners, single texels, straight borders and edges the game smoothed
//     stay where they are.
// The third, the upscaler within one texture (within_plan.hpp): the same
// passes in its steps, over the picture they read, leave the same result as
// with an image of its own, whatever order a step's stores land in.
// And the shader sources carry MAKO's and FSR 1's constants.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "framegen/mako_params.hpp"
#include "framegen/within_plan.hpp"
#include "glsl.hpp"

// The shaders themselves, one namespace for each way they are built.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wparentheses"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused"
#endif
#include "walk_mako.inc"
#include "walk_mako_flat.inc"
#include "walk_mako_marks.inc"
#include "walk_mako_flat_marks.inc"
#include "walk_fsr1.inc"
#include "walk_fsr1_marks.inc"
#include "edges_mako.inc"
#include "edges_fsr1.inc"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {

namespace mako = lsfg::plugin::framegen::mako;

int g_failures = 0;

void require(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

using Pixel = std::array<double, 4>;

struct Image {
    int width{};
    int height{};
    std::vector<Pixel> pixels;

    Image(const int w, const int h) : width(w), height(h), pixels(static_cast<std::size_t>(w * h)) {}

    [[nodiscard]] std::size_t index(const int x, const int y) const {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
    }

    [[nodiscard]] Pixel& at(const int x, const int y) {
        return pixels[index(x, y)];
    }
    [[nodiscard]] const Pixel& at(const int x, const int y) const {
        return pixels[index(x, y)];
    }
};

// The crop the filter reads; the whole image by default.
struct Crop {
    int x{};
    int y{};
    int width{};
    int height{};
};

constexpr double tension = 0.8;
constexpr std::array<double, 3> luma{0.2126, 0.7152, 0.0722};

std::array<double, 4> cubic_weights(const double f) {
    const double t = tension;
    const double f2 = f * f;
    const double f3 = f2 * f;
    return {t * (-f + 2.0 * f2 - f3),
        1.0 + (t - 3.0) * f2 + (2.0 - t) * f3,
        t * f + (3.0 - 2.0 * t) * f2 + (t - 2.0) * f3,
        t * (-f2 + f3)};
}

double smoothstep(const double e0, const double e1, const double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

Pixel add(const Pixel& a, const Pixel& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]};
}
Pixel scale(const Pixel& a, const double s) {
    return {a[0] * s, a[1] * s, a[2] * s, a[3] * s};
}
Pixel lerp(const Pixel& a, const Pixel& b, const double t) {
    return add(scale(a, 1.0 - t), scale(b, t));
}
double lum(const Pixel& p) {
    return p[0] * luma[0] + p[1] * luma[1] + p[2] * luma[2];
}

// A texel of the crop, its coordinates clamped to the crop (MAKO's edge rule).
const Pixel& texel(const Image& img, const Crop& crop, const int x, const int y) {
    return img.at(crop.x + std::clamp(x, 0, crop.width - 1), crop.y + std::clamp(y, 0, crop.height - 1));
}

// A linear sample of the whole texture at texel-space (x, y), clamped to the
// texture's edge, as the GPU's sampler with clamp to edge does.
Pixel texture_sample(const Image& img, const double x, const double y) {
    const double px = x - 0.5;
    const double py = y - 0.5;
    const int x0 = static_cast<int>(std::floor(px));
    const int y0 = static_cast<int>(std::floor(py));
    const double tx = px - x0;
    const double ty = py - y0;
    const auto t = [&img](const int ix, const int iy) -> const Pixel& {
        // Clamped below, so never negative.
        return img.at(std::clamp(ix, 0, img.width - 1), std::clamp(iy, 0, img.height - 1));
    };
    return lerp(lerp(t(x0, y0), t(x0 + 1, y0), tx), lerp(t(x0, y0 + 1), t(x0 + 1, y0 + 1), tx), ty);
}

// A shader's tap: crop-relative tap position, clamped to the
// crop's texel centres, sampled from the whole texture.
Pixel shader_tap(const Image& img, const Crop& crop, const double x, const double y) {
    const double cx = std::clamp(x + crop.x + 0.5, crop.x + 0.5, crop.x + crop.width - 0.5);
    const double cy = std::clamp(y + crop.y + 0.5, crop.y + 0.5, crop.y + crop.height - 0.5);
    return texture_sample(img, cx, cy);
}

struct Position {
    double bx{};
    double by{};
    double fx{};
    double fy{};
};

Position position(const Crop& crop, const int out_w, const int out_h, const int ox, const int oy) {
    const double u = (ox + 0.5) / out_w;
    const double v = (oy + 0.5) / out_h;
    const double px = u * crop.width - 0.5;
    const double py = v * crop.height - 0.5;
    // The shaders' tie: right on a texel's centre goes with what comes after.
    const double bx = std::floor(px + 0.0001);
    const double by = std::floor(py + 0.0001);
    return {bx, by, px - bx, py - by};
}

struct Finished {
    Pixel out{};
    Pixel lmin{};
    Pixel lmax{};
    double envelope{};
};

// MAKO's steps after the reconstruction.
Finished finish(const Image& img, const Crop& crop, const Position& p, Pixel rec, const double sharpness) {
    const int ix = static_cast<int>(p.bx);
    const int iy = static_cast<int>(p.by);
    const Pixel& c00 = texel(img, crop, ix, iy);
    const Pixel& c10 = texel(img, crop, ix + 1, iy);
    const Pixel& c01 = texel(img, crop, ix, iy + 1);
    const Pixel& c11 = texel(img, crop, ix + 1, iy + 1);
    const Pixel bilinear = lerp(lerp(c00, c10, p.fx), lerp(c01, c11, p.fx), p.fy);
    Finished f;
    for (std::size_t c = 0; c < 4; ++c) {
        f.lmin[c] = std::min(std::min(c00[c], c10[c]), std::min(c01[c], c11[c]));
        f.lmax[c] = std::max(std::max(c00[c], c10[c]), std::max(c01[c], c11[c]));
        rec[c] = std::clamp(rec[c], f.lmin[c], f.lmax[c]);
    }
    const double l00 = lum(c00);
    const double l10 = lum(c10);
    const double l01 = lum(c01);
    const double l11 = lum(c11);
    const double contrast = std::max(std::max(l00, l10), std::max(l01, l11))
        - std::min(std::min(l00, l10), std::min(l01, l11));
    const double risk = smoothstep(0.06, 0.30, contrast);
    const double h_edge = std::abs(l10 - l00) + std::abs(l11 - l01);
    const double v_edge = std::abs(l01 - l00) + std::abs(l11 - l10);
    const double confidence = std::abs(h_edge - v_edge) / (h_edge + v_edge + 0.0001);
    const double gain = 3.0 * sharpness * (0.18 + (0.32 - 0.18) * confidence) * (1.0 + (0.55 - 1.0) * risk);
    f.envelope = 3.0 * (0.02 + contrast * 0.08);
    for (std::size_t c = 0; c < 3; ++c) {
        const double base = rec[c] + (bilinear[c] - rec[c]) * (risk * 0.22);
        const double average = 0.25 * (c00[c] + c10[c] + c01[c] + c11[c]);
        double sharpened = base + (base - average) * gain;
        sharpened = std::clamp(sharpened, f.lmin[c] - f.envelope, f.lmax[c] + f.envelope);
        f.out[c] = std::max(sharpened, 0.0);
    }
    f.out[3] = std::clamp(rec[3], 0.0, 1.0);
    return f;
}

// MAKO's filter read plainly: the separable 4x4 cubic over clamped texels.
Pixel mako_reference(const Image& img, const Crop& crop, const Position& p, const double sharpness) {
    const auto wx = cubic_weights(p.fx);
    const auto wy = cubic_weights(p.fy);
    Pixel rec{};
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 4; ++i) {
            const Pixel& t = texel(img, crop, static_cast<int>(p.bx) - 1 + i, static_cast<int>(p.by) - 1 + j);
            rec = add(rec, scale(t, wx[static_cast<std::size_t>(i)] * wy[static_cast<std::size_t>(j)]));
        }
    }
    return finish(img, crop, p, rec, sharpness).out;
}

// Half precision: 11 significant bits, round to nearest even.
double to_half(const double value) {
    if (value == 0.0 || !std::isfinite(value)) {
        return value;
    }
    int exponent = 0;
    static_cast<void>(std::frexp(value, &exponent));
    exponent = std::max(exponent, -13);  // subnormals below 2^-14
    const double quantum = std::ldexp(1.0, exponent - 11);
    return std::nearbyint(value / quantum) * quantum;
}

enum class Form { nine, fast, fast_fp16 };

struct Result {
    Pixel out{};
    bool flat{};
    Finished finished{};
};

// The shaders' forms. nine: renut's ui_upscale_mako_ps (nine bilinear
// samples); fast: mako_at.glsl; fast_fp16: mako_fp16.comp.
Result shader_model(const Image& img, const Crop& crop, const Position& p, const double sharpness,
    const double flat, const Form form) {
    const auto wx = cubic_weights(p.fx);
    const auto wy = cubic_weights(p.fy);
    const std::array<double, 3> hw{wx[0], wx[1] + wx[2], wx[3]};
    const std::array<double, 3> vw{wy[0], wy[1] + wy[2], wy[3]};
    const double tx = wx[2] / hw[1];
    const double ty = wy[2] / vw[1];
    const std::array<double, 3> hc{p.bx - 1.0, p.bx + tx, p.bx + 2.0};
    const std::array<double, 3> vc{p.by - 1.0, p.by + ty, p.by + 2.0};

    const int ix = static_cast<int>(p.bx);
    const int iy = static_cast<int>(p.by);
    const Pixel& t00 = texel(img, crop, ix, iy);
    const Pixel& t10 = texel(img, crop, ix + 1, iy);
    const Pixel& t01 = texel(img, crop, ix, iy + 1);
    const Pixel& t11 = texel(img, crop, ix + 1, iy + 1);

    Result result;
    if (form != Form::nine) {
        double range = 0.0;
        for (std::size_t c = 0; c < 3; ++c) {
            const double lo = std::min(std::min(t00[c], t10[c]), std::min(t01[c], t11[c]));
            const double hi = std::max(std::max(t00[c], t10[c]), std::max(t01[c], t11[c]));
            range = std::max(range, hi - lo);
        }
        if (range < flat) {
            result.out = lerp(lerp(t00, t10, p.fx), lerp(t01, t11, p.fx), p.fy);
            result.flat = true;
            return result;
        }
    }

    Pixel rec{};
    Pixel half_sum{};
    for (std::size_t j = 0; j < 3; ++j) {
        for (std::size_t i = 0; i < 3; ++i) {
            const double weight = hw[i] * vw[j];
            if (form != Form::nine && i == 1 && j == 1) {
                continue;
            }
            const Pixel s = shader_tap(img, crop, hc[i], vc[j]);
            if (form == Form::fast_fp16) {
                for (std::size_t c = 0; c < 4; ++c) {
                    half_sum[c] = to_half(half_sum[c] + to_half(to_half(s[c]) * to_half(weight)));
                }
            } else {
                rec = add(rec, scale(s, weight));
            }
        }
    }
    if (form == Form::fast_fp16) {
        rec = half_sum;
    }
    if (form != Form::nine) {
        const Pixel centre = lerp(lerp(t00, t10, tx), lerp(t01, t11, tx), ty);
        rec = add(rec, scale(centre, hw[1] * vw[1]));
    }
    result.finished = finish(img, crop, p, rec, sharpness);
    result.out = result.finished.out;
    return result;
}

double max_difference(const Pixel& a, const Pixel& b, const int channels = 4) {
    double d = 0.0;
    for (int c = 0; c < channels; ++c) {
        d = std::max(d, std::abs(a[static_cast<std::size_t>(c)] - b[static_cast<std::size_t>(c)]));
    }
    return d;
}

Image noisy_image() {
    // A noisy image with hard edges, a gradient and an HDR corner.
    std::mt19937 rng(20261218);
    std::uniform_real_distribution<double> uniform(0.0, 1.0);
    Image img(48, 27);
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            Pixel& p = img.at(x, y);
            for (double& c : p) {
                c = uniform(rng);
            }
            if (x >= 20 && x < 24) {
                p[0] = p[1] = p[2] = 0.0;
            }
            if (y >= 10 && y < 12) {
                p[0] = p[1] = p[2] = 1.0;
            }
            p[3] = x / 47.0;
            if (x < 4 && y < 4) {
                p[0] = p[1] = p[2] = 2.5;
            }
        }
    }
    return img;
}

Image smooth_image() {
    // A smooth gradient with a few levels of noise (flat pixels), hard edges.
    std::mt19937 rng(1218);
    std::normal_distribution<double> noise(0.0, 2.0 / 255.0);
    Image img(80, 45);
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            Pixel& p = img.at(x, y);
            p = {x / 80.0 + noise(rng), y / 45.0 + noise(rng), 0.5 + noise(rng), 0.8 + noise(rng)};
            if (x >= 30 && x < 34) {
                p[0] = p[1] = p[2] = 0.05;
            }
            if (y >= 20 && y < 22) {
                p[0] = p[1] = p[2] = 0.95;
            }
        }
    }
    return img;
}

void test_nine_samples_equal_mako() {
    const Image img = noisy_image();
    const Crop crop{0, 0, img.width, img.height};
    for (const auto [w, h] : std::array<std::array<int, 2>, 5>{{{80, 45}, {64, 36}, {128, 72}, {48, 27}, {37, 21}}}) {
        for (const double sharpness : {0.0, 0.8, 1.0}) {
            double worst = 0.0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const Position p = position(crop, w, h, x, y);
                    worst = std::max(worst, max_difference(shader_model(img, crop, p, sharpness, 0.0, Form::nine).out,
                        mako_reference(img, crop, p, sharpness)));
                }
            }
            require(worst < 1e-9, "nine samples equal MAKO's 4x4 at " + std::to_string(w) + "x" + std::to_string(h));
        }
    }
}

void test_fast_form() {
    const Image img = smooth_image();
    const Crop crop{0, 0, img.width, img.height};
    for (const auto [w, h] : std::array<std::array<int, 2>, 3>{{{128, 72}, {107, 60}, {160, 90}}}) {
        for (const double sharpness : {0.0, 0.8, 1.0}) {
            double worst = 0.0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const Position p = position(crop, w, h, x, y);
                    worst = std::max(worst, max_difference(shader_model(img, crop, p, sharpness, 0.0, Form::fast).out,
                        shader_model(img, crop, p, sharpness, 0.0, Form::nine).out));
                }
            }
            require(worst < 1e-9, "eight samples equal nine without the flat test");
        }
    }
    for (const double flat : {1.0 / 64.0, 1.0 / 32.0, 1.0 / 16.0}) {
        double worst = 0.0;
        int flats = 0;
        int total = 0;
        for (int y = 0; y < 72; ++y) {
            for (int x = 0; x < 128; ++x) {
                const Position p = position(crop, 128, 72, x, y);
                const Result fast = shader_model(img, crop, p, 1.0, flat, Form::fast);
                flats += fast.flat ? 1 : 0;
                ++total;
                worst = std::max(worst, max_difference(fast.out, shader_model(img, crop, p, 1.0, 0.0, Form::nine).out, 3));
            }
        }
        require(flats > 0 && flats < total, "the flat test takes some pixels and not all");
        require(worst < 2.0 * flat, "the flat test stays within twice its threshold");
    }
}

void test_crop_clamp() {
    // The game's crop inside a larger window texture whose border holds
    // garbage: the compute form must read only the crop.
    const Image inner = noisy_image();
    Image texture(inner.width + 20, inner.height + 14);
    for (Pixel& p : texture.pixels) {
        p = {9.0, -4.0, 7.0, 3.0};
    }
    const Crop crop{6, 5, inner.width, inner.height};
    for (int y = 0; y < inner.height; ++y) {
        for (int x = 0; x < inner.width; ++x) {
            texture.at(crop.x + x, crop.y + y) = inner.at(x, y);
        }
    }
    const Crop whole{0, 0, inner.width, inner.height};
    double worst = 0.0;
    for (int y = 0; y < 45; ++y) {
        for (int x = 0; x < 80; ++x) {
            const Position p = position(crop, 80, 45, x, y);
            worst = std::max(worst, max_difference(shader_model(texture, crop, p, 0.8, 0.0, Form::fast).out,
                mako_reference(inner, whole, p, 0.8)));
        }
    }
    require(worst < 1e-9, "clamping to the crop's texel centres is MAKO's clamp to edge");
}

void test_fp16() {
    // An 8-bit source, as the game's RGBA8 window texture is.
    Image img = smooth_image();
    for (Pixel& p : img.pixels) {
        for (double& c : p) {
            c = std::nearbyint(std::clamp(c, 0.0, 1.0) * 255.0) / 255.0;
        }
    }
    const Crop crop{0, 0, img.width, img.height};
    double worst = 0.0;
    for (int y = 0; y < 72; ++y) {
        for (int x = 0; x < 128; ++x) {
            const Position p = position(crop, 128, 72, x, y);
            worst = std::max(worst, max_difference(shader_model(img, crop, p, 1.0, 0.0, Form::fast_fp16).out,
                shader_model(img, crop, p, 1.0, 0.0, Form::fast).out));
        }
    }
    std::printf("fp16 against fp32, worst channel difference: %.5f (%.2f of an 8-bit level)\n", worst, worst * 255.0);
    require(worst < 2.0 / 255.0, "FP16 stays within two 8-bit levels of FP32");
}

void test_promises() {
    Image flat_img(32, 18);
    for (Pixel& p : flat_img.pixels) {
        p = {0.37, 0.37, 0.37, 0.37};
    }
    const Crop flat_crop{0, 0, 32, 18};
    double worst = 0.0;
    for (int y = 0; y < 33; ++y) {
        for (int x = 0; x < 59; ++x) {
            const Pixel out = shader_model(flat_img, flat_crop, position(flat_crop, 59, 33, x, y), 0.8, 0.0, Form::fast).out;
            worst = std::max(worst, max_difference(out, {0.37, 0.37, 0.37, 0.37}));
        }
    }
    require(worst < 1e-12, "a flat image stays flat");

    const Image img = noisy_image();
    const Crop crop{0, 0, img.width, img.height};
    bool in_range = true;
    bool in_envelope = true;
    for (int y = 0; y < 45; ++y) {
        for (int x = 0; x < 80; ++x) {
            const Position p = position(crop, 80, 45, x, y);
            const Result none = shader_model(img, crop, p, 0.0, 0.0, Form::fast);
            const Result full = shader_model(img, crop, p, 1.0, 0.0, Form::fast);
            for (std::size_t c = 0; c < 3; ++c) {
                in_range = in_range && none.out[c] >= std::max(none.finished.lmin[c], 0.0) - 1e-12
                    && none.out[c] <= none.finished.lmax[c] + 1e-12;
                in_envelope = in_envelope && full.out[c] >= 0.0
                    && full.out[c] <= full.finished.lmax[c] + full.finished.envelope + 1e-12;
            }
            in_envelope = in_envelope && full.out[3] <= 1.0 && full.out[3] >= 0.0;
        }
    }
    require(in_range, "sharpness 0 stays inside the 2x2 range");
    require(in_envelope, "the result stays inside MAKO's envelope and above 0");

    double least = 2.0;
    double sum_error = 0.0;
    for (int i = 0; i <= 1000; ++i) {
        const auto w = cubic_weights(i / 1000.0);
        least = std::min(least, w[1] + w[2]);
        sum_error = std::max(sum_error, std::abs(w[0] + w[1] + w[2] + w[3] - 1.0));
    }
    require(least >= 1.0 - 1e-12, "the inner weights never sum below 1");
    require(sum_error < 1e-12, "the weights sum to 1");
}

std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    std::string read = text.str();
    // A Windows checkout ends its lines in CR LF.
    std::erase(read, '\r');
    return read;
}

std::size_t count(const std::string& text, const std::string_view what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}

// A game's frame as a crop of a larger texture whose other texels hold
// something else.
struct Frame {
    int width;
    int height;
    int x;
    int y;
    int texture_width;
    int texture_height;
    std::vector<glsl::vec4> texels;

    // paint(x, y): a texel's colour, or one value for its three channels.
    template<typename Paint>
    Frame(const int w, const int h, const int ox, const int oy, Paint&& paint)
        : width(w), height(h), x(ox), y(oy), texture_width(w + 2 * ox), texture_height(h + 2 * oy),
          texels(static_cast<std::size_t>(texture_width) * static_cast<std::size_t>(texture_height),
              glsl::vec4{7.0F, -5.0F, 9.0F, 3.0F}) {
        for (int row = 0; row < h; ++row) {
            for (int column = 0; column < w; ++column) {
                auto& to = texels[static_cast<std::size_t>((row + oy) * texture_width + column + ox)];
                if constexpr (std::is_arithmetic_v<decltype(paint(column, row))>) {
                    const double v = paint(column, row);
                    to = {v, v, v, 1.0F};
                } else {
                    to = paint(column, row);
                }
            }
        }
    }
    [[nodiscard]] const glsl::vec4& at(const int column, const int row) const {
        return texels[static_cast<std::size_t>((std::clamp(row, 0, height - 1) + y) * texture_width
            + std::clamp(column, 0, width - 1) + x)];
    }
    [[nodiscard]] float luma_at(const int column, const int row) const {
        return glsl::dot(at(column, row).rgb(), glsl::vec3{0.2126, 0.7152, 0.0722});
    }
    [[nodiscard]] glsl::sampler2D texture() const { return {texture_width, texture_height, texels.data()}; }
};

// Colours with hard borders, slopes and noise.
Frame colours(const int width, const int height, const int x, const int y) {
    std::mt19937 rng(20261231);
    std::uniform_real_distribution<double> any(0.0, 1.0);
    return Frame(width, height, x, y, [&](const int column, const int row) {
        const double shade = column * 3 + row * 5 > 4 * width ? 0.75 : 0.2;
        const double noise = (column / 9 + row / 7) % 3 == 0 ? any(rng) : 0.06 * any(rng);
        return glsl::vec4{std::min(1.0, shade + 0.25 * noise), std::min(1.0, noise + 0.3 * shade),
            std::min(1.0, 0.004 * column + 0.8 * noise * shade), 1.0};
    });
}

// One of the shaders as a build of them leaves it.
struct Shader {
    void* params;
    glsl::sampler2D* src;
    glsl::image2D* dst;
    glsl::image2D* dst2;
    glsl::Lane (*main_of_lane)();
    void (*filter_at)(glsl::ivec2, glsl::vec2);
};
template<typename Params>
void* block(Params& params) {
    static_assert(sizeof(Params) == sizeof(mako::Params) && std::is_trivially_copyable_v<Params>);
    return &params;
}
#define LSFG_SHADER(built, filter) \
    Shader{block(built::p), &built::src, &built::dst, &built::dst2, &built::main_of_lane, filter}
const Shader walk_mako_shader = LSFG_SHADER(walk_mako, nullptr);
const Shader walk_mako_flat_shader = LSFG_SHADER(walk_mako_flat, nullptr);
const Shader walk_mako_marks_shader = LSFG_SHADER(walk_mako_marks, nullptr);
const Shader walk_mako_flat_marks_shader = LSFG_SHADER(walk_mako_flat_marks, nullptr);
const Shader walk_fsr1_shader = LSFG_SHADER(walk_fsr1, nullptr);
const Shader walk_fsr1_marks_shader = LSFG_SHADER(walk_fsr1_marks, nullptr);
const Shader edges_mako_shader = LSFG_SHADER(edges_mako, &edges_mako::filter_at);
const Shader edges_fsr1_shader = LSFG_SHADER(edges_fsr1, &edges_fsr1::filter_at);
#undef LSFG_SHADER

struct Look {
    int width{};
    int height{};
    float sharpness{};
    float flat{};
    int both{};
};
mako::Params params_of(const Frame& frame, const Look& look) {
    const auto whole = [](const int v) { return static_cast<std::uint32_t>(v); };
    return mako::params(mako::Inputs{whole(frame.x), whole(frame.y), whole(frame.width), whole(frame.height),
        whole(frame.texture_width), whole(frame.texture_height), whole(look.width), whole(look.height), look.sharpness,
        look.flat, look.both});
}
void bind(const Shader& shader, const Frame& frame, const Look& look, glsl::Target& first, glsl::Target& second) {
    const mako::Params params = params_of(frame, look);
    std::memcpy(shader.params, &params, sizeof(params));
    *shader.src = frame.texture();
    shader.dst->to = &first;
    shader.dst2->to = &second;
}

struct Drawn {
    glsl::Target first;
    glsl::Target second;
    bool together = true;  // no invocation left the others waiting
    explicit Drawn(const Look& look) : first(look.width, look.height), second(look.width, look.height) {}
};
// As Gpu::upscale: the walk, and with "Smooth edges" the pass that follows.
Drawn draw(const Frame& frame, const Look& look, const Shader& walk, const Shader* const edges = nullptr) {
    Drawn drawn(look);
    const std::uint32_t columns = mako::walk_columns(static_cast<std::uint32_t>(look.width));
    const std::uint32_t strips = mako::walk_strips(static_cast<std::uint32_t>(frame.height));
    glsl::past_the_end = false;
    glsl::marks.words.assign(mako::marks_bytes(static_cast<std::uint32_t>(look.width),
                                 static_cast<std::uint32_t>(frame.height)) / 4U, 0xDEADBEEFU);
    bind(walk, frame, look, drawn.first, drawn.second);
    drawn.together = glsl::dispatch(walk.main_of_lane, columns, strips);
    if (edges != nullptr) {
        for (glsl::Target* const target : {&drawn.first, &drawn.second}) {
            std::fill(target->stores.begin(), target->stores.end(), 0);
        }
        bind(*edges, frame, look, drawn.first, drawn.second);
        drawn.together = glsl::dispatch(edges->main_of_lane, columns, strips * mako::edge_groups) && drawn.together;
    }
    drawn.together = drawn.together && !glsl::past_the_end;
    return drawn;
}

std::string named(const Frame& frame, const Look& look) {
    return std::to_string(frame.width) + "x" + std::to_string(frame.height) + " to " + std::to_string(look.width) + "x"
        + std::to_string(look.height);
}

struct Size {
    int crop_width;
    int crop_height;
    int width;
    int height;
};
// Enlarged by the consoles' amounts and by odd ones, reduced, as it is, and
// smaller than a group.
constexpr std::array<Size, 16> sizes{{{160, 90, 240, 135}, {200, 113, 240, 135}, {120, 68, 240, 135}, {80, 45, 240, 135},
    {213, 120, 320, 180}, {240, 135, 240, 135}, {224, 126, 160, 90}, {240, 270, 160, 90}, {64, 64, 65, 97},
    {33, 31, 33, 31}, {32, 32, 48, 48}, {31, 33, 47, 50}, {7, 5, 21, 40}, {2, 3, 33, 31}, {1, 1, 64, 64}, {50, 40, 192, 30}}};

void test_walk_covers() {
    const auto covers = [](const Frame& frame, const Look& look, const Shader& walk) {
        const Drawn drawn = draw(frame, look, walk);
        const std::string name = named(frame, look);
        require(drawn.together, name + ": a group's invocations go together, inside its memory");
        for (const glsl::Target* const target : {&drawn.first, &drawn.second}) {
            require(target->outside == 0 && target->changed == 0, name + ": no store outside the output, none over another");
            bool once = true;
            for (std::size_t i = 0; i < target->stores.size(); ++i) {
                const bool last = i % static_cast<std::size_t>(look.width) == static_cast<std::size_t>(look.width) - 1U;
                once = once && (last ? target->stores[i] >= 1 : target->stores[i] == 1);
            }
            require(once, name + ": every pixel stored, once each but the last column's");
        }
        bool turned = true;
        for (std::size_t i = 0; i < drawn.first.pixels.size(); ++i) {
            const glsl::vec4& a = drawn.first.pixels[i];
            const glsl::vec4& b = drawn.second.pixels[i];
            turned = turned && a.x == b.z && a.y == b.y && a.z == b.x;
        }
        require(turned, name + ": the second image gets the same, in B, G, R order");
    };
    for (const Size& size : sizes) {
        const Frame frame = colours(size.crop_width, size.crop_height, 5, 3);
        covers(frame, Look{size.width, size.height, 0.6F, 0.0F, 2}, walk_mako_shader);
        covers(frame, Look{size.width, size.height, 0.6F, 0.0F, 2}, walk_fsr1_shader);
    }
    // The rows alone, for every height a game may render: a column is enough.
    for (int height = 1; height <= 1080; height += height < 100 ? 1 : 7) {
        for (const int out : {720, 1080}) {
            const Frame frame(1, height, 0, 0, [](int, const int row) { return row % 2 * 0.5; });
            const Look look{1, out, 0.0F, 0.0F, 0};
            const Drawn drawn = draw(frame, look, walk_mako_shader);
            require(drawn.first.outside == 0 && drawn.first.changed == 0
                    && std::ranges::all_of(drawn.first.stores, [](const int n) { return n == 32; }),
                named(frame, look) + ": every row of the output once");
        }
    }
}

// The largest difference in the three colours, and how many pixels differ by
// more than an 8-bit step's half.
struct Apart {
    double most{};
    int pixels{};
};
template<typename Reference>
Apart apart(const glsl::Target& target, Reference&& reference) {
    Apart found;
    for (int y = 0; y < target.height; ++y) {
        for (int x = 0; x < target.width; ++x) {
            const glsl::vec4& is = target.pixels[static_cast<std::size_t>(y * target.width + x)];
            const glsl::vec3 should = reference(x, y);
            const double off = std::max({std::abs(static_cast<double>(std::max(is.x, 0.0F)) - std::max(should.x, 0.0F)),
                std::abs(static_cast<double>(std::max(is.y, 0.0F)) - std::max(should.y, 0.0F)),
                std::abs(static_cast<double>(std::max(is.z, 0.0F)) - std::max(should.z, 0.0F))});
            found.most = std::max(found.most, off);
            found.pixels += off > 0.5 / 255.0 ? 1 : 0;
        }
    }
    return found;
}

void test_walk_is_mako() {
    for (const Size& size : sizes) {
        const Frame frame = colours(size.crop_width, size.crop_height, 5, 3);
        Image image(frame.texture_width, frame.texture_height);
        for (std::size_t i = 0; i < image.pixels.size(); ++i) {
            const glsl::vec4& t = frame.texels[i];
            image.pixels[i] = {t.x, t.y, t.z, t.w};
        }
        const Crop crop{frame.x, frame.y, frame.width, frame.height};
        for (const float sharpness : {0.0F, 0.8F}) {
            const Look look{size.width, size.height, sharpness, 0.0F, 0};
            const auto reference = [&](const int x, const int y) {
                const Pixel p = mako_reference(image, crop, position(crop, look.width, look.height, x, y), sharpness);
                return glsl::vec3{p[0], p[1], p[2]};
            };
            const double plain = apart(draw(frame, look, walk_mako_shader).first, reference).most;
            require(plain < 5e-5, named(frame, look) + ": the walk is MAKO's 4 x 4 cubic, to " + std::to_string(plain));
            const double marked = apart(draw(frame, look, walk_mako_marks_shader).first, reference).most;
            require(marked < 5e-5, named(frame, look) + ": and so is the one that leaves marks, to " + std::to_string(marked));
            const Look skipping{size.width, size.height, sharpness, 1.0F / 32.0F, 0};
            const double skipped = apart(draw(frame, skipping, walk_mako_flat_shader).first, [&](const int x, const int y) {
                const Pixel p = shader_model(image, crop, position(crop, look.width, look.height, x, y), sharpness,
                    1.0 / 32.0, Form::fast).out;
                return glsl::vec3{p[0], p[1], p[2]};
            }).most;
            require(skipped < 5e-5, named(frame, look) + ": \"Skip flat areas\" gives the bilinear mix there and MAKO's elsewhere, to "
                    + std::to_string(skipped));
        }
    }
}

// The filter as edges.comp has it, a pixel at a time.
template<typename Move>
glsl::Target one_by_one(const Frame& frame, const Look& look, const Shader& shader, Move&& move) {
    glsl::Target first(look.width, look.height);
    glsl::Target second(look.width, look.height);
    bind(shader, frame, look, first, second);
    for (int y = 0; y < look.height; ++y) {
        for (int x = 0; x < look.width; ++x) {
            shader.filter_at({x, y}, move(x, y));
        }
    }
    return first;
}

void test_walk_is_fsr() {
    for (const Size& size : sizes) {
        const Frame frame = colours(size.crop_width, size.crop_height, 5, 3);
        for (const float sharpness : {0.0F, 0.8F}) {
            const Look look{size.width, size.height, sharpness, 0.0F, 0};
            const glsl::Target plain = one_by_one(frame, look, edges_fsr1_shader, [](int, int) { return glsl::vec2{}; });
            const auto reference = [&](const int x, const int y) {
                return plain.pixels[static_cast<std::size_t>(y * look.width + x)].rgb();
            };
            for (const Shader* const walk : {&walk_fsr1_shader, &walk_fsr1_marks_shader}) {
                // EASU turns its kernel at once where the slope is next to
                // nothing: a rounding may tell there, in a pixel or two.
                const Apart found = apart(draw(frame, look, *walk).first, reference);
                require(found.most < 0.05 && found.pixels <= 2, named(frame, look) + ": the walk is AMD's EASU and RCAS, to "
                        + std::to_string(found.most) + ", " + std::to_string(found.pixels) + " pixels apart");
            }
        }
    }
}

// What an RGBA8 image stores for value.
int store_unorm8(const float value) {
    return static_cast<int>(std::nearbyint(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

void test_one_colour_exact() {
    // A colour comes out as it went in, at any place and sharpness, whatever
    // is around the crop.
    bool same = true;
    float worst = 0.0F;
    for (int k = 0; k <= 255; ++k) {
        const float c = static_cast<float>(k) / 255.0F;
        const Frame frame(9, 6, 2, 3, [c](int, int) { return c; });
        for (const float sharpness : {0.0F, 0.35F, 1.0F}) {
            for (const Shader* const walk : {&walk_mako_shader, &walk_mako_flat_shader, &walk_mako_marks_shader, &walk_fsr1_shader}) {
                const Look look{14, 9, sharpness, walk == &walk_mako_flat_shader ? 0.02F : 0.0F, 0};
                for (const glsl::vec4& pixel : draw(frame, look, *walk).first.pixels) {
                    for (const float channel : {pixel.x, pixel.y, pixel.z}) {
                        same = same && store_unorm8(channel) == k;
                        worst = std::max(worst, std::abs(channel - c) * 255.0F);
                    }
                }
            }
        }
    }
    require(same, "a one-colour picture comes out the same, all 256 values");
    require(worst < 0.01F, "and the filters stay within a hundredth of a step of it");
}

// "Smooth edges" read plainly, for one pixel: how far it moves, in texels.
// o: the pixel from the centre of its nearest texel (column, row).
glsl::vec2 edge_move(const Frame& frame, const double ox, const double oy, const int column, const int row) {
    constexpr double tie = 0.0001;
    const auto luma_of = [&](const int x, const int y) { return static_cast<double>(frame.luma_at(column + x, row + y)); };
    const double m = luma_of(0, 0);
    const double u = luma_of(0, -1);
    const double d = luma_of(0, 1);
    const double l = luma_of(-1, 0);
    const double r = luma_of(1, 0);
    // Contrast: a third of the brightest, 0.08 at least.
    const double brightest = std::max({m, u, d, l, r});
    if (brightest - std::min({m, u, d, l, r}) < std::max(0.08, brightest * 0.33)) {
        return {};
    }
    // Which way it runs; level when it is a corner and both are the same.
    const double ul = luma_of(-1, -1);
    const double ur = luma_of(1, -1);
    const double dl = luma_of(-1, 1);
    const double dr = luma_of(1, 1);
    const bool level = tie + std::abs(ul + dl - 2.0 * l) + 2.0 * std::abs(u + d - 2.0 * m) + std::abs(ur + dr - 2.0 * r)
        >= std::abs(ul + ur - 2.0 * u) + 2.0 * std::abs(l + r - 2.0 * m) + std::abs(dl + dr - 2.0 * d);
    const double o_across = level ? oy : ox;
    const double o_along = level ? ox : oy;
    // The boundary: the pixel's side, unless the other has twice its contrast.
    const double before = std::abs((level ? u : l) - m);
    const double after = std::abs((level ? d : r) - m);
    const int side = (o_across < -tie ? before >= 0.5 * after : after < 0.5 * before) ? -1 : 0;
    // across 0: the texel before the boundary; 1: the one after.
    const auto at = [&](const int across, const int along) {
        return level ? luma_of(along, side + across) : luma_of(side + across, along);
    };
    const double change = at(1, 0) - at(0, 0);
    const auto goes_on = [&](const int along) {
        return (at(1, along) - at(0, along)) * change >= 0.53 * change * change;
    };
    if (!goes_on(-1) && !goes_on(1)) {
        return {};
    }
    // Smoothed by the game already?
    const double way = change > 0.0 ? 1.0 : -1.0;
    const double past = std::max(0.0, way * (at(2, 0) - at(1, 0))) + std::max(0.0, way * (at(0, 0) - at(-1, 0)));
    const double hard = std::clamp((0.5 * std::abs(change) - past) / (0.35 * std::abs(change) + 1e-6), 0.0, 1.0);
    if (hard <= 0.0) {
        return {};
    }
    // The ends, up to four texels away.
    int steps_a = 1;
    while (steps_a <= 4 && goes_on(-steps_a)) {
        ++steps_a;
    }
    int steps_b = 1;
    while (steps_b <= 4 && goes_on(steps_b)) {
        ++steps_b;
    }
    const double to_a = steps_a - 0.5 + o_along;
    const double to_b = steps_b - 0.5 - o_along;
    const int end = to_a < to_b ? -steps_a : steps_b;
    if (std::abs(end) > 4) {
        return {};
    }
    // A step, or a corner?
    const double middle = 0.5 * (at(0, 0) + at(1, 0));
    const bool grew = way * (at(0, end) - middle) > 0.0;
    if ((way * (at(1, end) - middle) > 0.0) != grew || (way * (at(grew ? -1 : 2, end) - middle) > 0.0) == grew) {
        return {};
    }
    const double aside = (grew ? 0.5 : -0.5) * (1.0 - 2.0 * std::min(to_a, to_b) / (steps_a + steps_b - 1)) * hard;
    const double to = (std::clamp(o_along, 1.0 - steps_a, steps_b - 1.0) - o_along) * hard;
    return level ? glsl::vec2{to, aside} : glsl::vec2{aside, to};
}

// Where each pixel of the output reads the frame, in texels from the centre
// of the crop's first one, and how far "Smooth edges" moves it.
struct Positions {
    std::vector<glsl::vec2> at;
    std::vector<glsl::vec2> move;
};
Positions positions(const Frame& frame, const int out_width, const int out_height) {
    Positions all;
    for (int y = 0; y < out_height; ++y) {
        for (int x = 0; x < out_width; ++x) {
            const double px = (x + 0.5) * frame.width / out_width - 0.5;
            const double py = (y + 0.5) * frame.height / out_height - 0.5;
            const double column = std::floor(px + 0.5 + 0.0001);
            const double row = std::floor(py + 0.5 + 0.0001);
            all.at.emplace_back(px, py);
            all.move.push_back(edge_move(frame, px - column, py - row, static_cast<int>(column), static_cast<int>(row)));
        }
    }
    return all;
}

// The crop's bilinear sample at (x, y), in texels from the first one's centre.
double sampled(const Frame& frame, const double x, const double y) {
    const int bx = static_cast<int>(std::floor(x));
    const int by = static_cast<int>(std::floor(y));
    const double fx = x - bx;
    const double fy = y - by;
    const auto at = [&frame](const int column, const int row) { return static_cast<double>(frame.at(column, row).y); };
    return (at(bx, by) * (1.0 - fx) + at(bx + 1, by) * fx) * (1.0 - fy)
        + (at(bx, by + 1) * (1.0 - fx) + at(bx + 1, by + 1) * fx) * fy;
}

void test_edges_pass() {
    // Straight and slanted shapes and single texels, over every scale, in a
    // crop with something else around it. A little noise: no two contrasts
    // the rule compares are one a multiple of the other.
    std::mt19937 rng(20261226);
    std::uniform_int_distribution<int> any(0, 1 << 20);
    std::size_t moved = 0;
    for (const Size& size : sizes) {
        std::array<std::array<double, 3>, 12> lines{};
        for (auto& line : lines) {
            const double angle = any(rng) * 6.283185307 / (1 << 20);
            line = {std::cos(angle), std::sin(angle),
                std::cos(angle) * (any(rng) % size.crop_width) + std::sin(angle) * (any(rng) % size.crop_height)};
        }
        const Frame frame(size.crop_width, size.crop_height, 5, 3, [&](const int x, const int y) {
            int sides = 0;
            for (const auto& line : lines) {
                sides += line[0] * x + line[1] * y > line[2] ? 1 : 0;
            }
            const double noise = 0.02 * any(rng) / (1 << 20);
            return noise + (any(rng) % 40 == 0 ? 0.5 : (sides % 3) * 0.45);
        });
        const Look look{size.width, size.height, 0.6F, 0.0F, 2};
        const std::string name = named(frame, look);
        const Positions should = positions(frame, look.width, look.height);
        struct Pair {
            const Shader& walk;
            const Shader& plain;
            const Shader& edges;
        };
        for (const Pair& pair : {Pair{walk_mako_marks_shader, walk_mako_shader, edges_mako_shader},
                 Pair{walk_mako_flat_marks_shader, walk_mako_flat_shader, edges_mako_shader},
                 Pair{walk_fsr1_marks_shader, walk_fsr1_shader, edges_fsr1_shader}}) {
            const glsl::Target still = draw(frame, look, pair.plain).first;
            const Drawn drawn = draw(frame, look, pair.walk, &pair.edges);
            const glsl::Target slid = one_by_one(frame, look, pair.edges, [&](const int x, const int y) {
                return should.move[static_cast<std::size_t>(y * look.width + x)];
            });
            require(drawn.together, name + ": the groups of the second pass go together, inside their lists");
            require(drawn.first.outside == 0 && drawn.first.changed == 0, name + ": and store inside the output, once");
            int wrong = 0;
            double most = 0.0;
            for (std::size_t i = 0; i < should.move.size(); ++i) {
                const bool moves = should.move[i].x != 0.0F || should.move[i].y != 0.0F;
                moved += moves ? 1U : 0U;
                // A move of nothing may be stored again: it changes nothing.
                wrong += drawn.first.stores[i] == 0 && moves ? 1 : 0;
                wrong += drawn.first.stores[i] != 0 && !moves && drawn.first.pixels[i].y != still.pixels[i].y
                        && std::abs(drawn.first.pixels[i].y - still.pixels[i].y) > 1e-3F ? 1 : 0;
                const glsl::vec4& expected = moves ? slid.pixels[i] : still.pixels[i];
                most = std::max(most, static_cast<double>(std::abs(std::max(drawn.first.pixels[i].y, 0.0F) - std::max(expected.y, 0.0F))));
                wrong += drawn.second.pixels[i].y != drawn.first.pixels[i].y ? 1 : 0;
            }
            require(wrong == 0, name + ": the pixels that move are the rule's, " + std::to_string(wrong) + " are not");
            require(most < 1e-3, name + ": and as far as it says, to " + std::to_string(most));
        }
    }
    require(moved > 5000, "the pictures have edges to smooth");
}

void test_edges_move() {
    constexpr int width = 96;
    constexpr int height = 72;
    constexpr int out_width = 144;
    constexpr int out_height = 108;
    struct Seen {
        double before{};  // the output's mean square error against the true picture
        double after{};
        double moved{};   // how far the pixels moved, on average
    };
    // paint(x, y): the picture at a point, in texels from the first one's
    // centre. samples: how many points a side the game takes in a texel.
    const auto see = [&](auto&& paint, const int samples) {
        const auto area = [&](const double x, const double y, const double side, const int points) {
            double sum = 0.0;
            for (int j = 0; j < points; ++j) {
                for (int i = 0; i < points; ++i) {
                    sum += paint(x + ((i + 0.5) / points - 0.5) * side, y + ((j + 0.5) / points - 0.5) * side);
                }
            }
            return sum / (points * points);
        };
        const Frame frame(width, height, 0, 0, [&](const int x, const int y) { return area(x, y, 1.0, samples); });
        const Positions all = positions(frame, out_width, out_height);
        Seen seen;
        double pixels = 0.0;
        for (int y = 6; y < out_height - 6; ++y) {
            for (int x = 6; x < out_width - 6; ++x) {
                const auto pixel = static_cast<std::size_t>(y * out_width + x);
                const glsl::vec2 at = all.at[pixel];
                const glsl::vec2 move = all.move[pixel];
                const double truth = area(at.x, at.y, static_cast<double>(width) / out_width, 5);
                const double before = sampled(frame, at.x, at.y) - truth;
                const double after = sampled(frame, at.x + move.x, at.y + move.y) - truth;
                seen.before += before * before;
                seen.after += after * after;
                seen.moved += std::abs(static_cast<double>(move.x)) + std::abs(static_cast<double>(move.y));
                pixels += 1.0;
            }
        }
        seen.before /= pixels;
        seen.after /= pixels;
        seen.moved /= pixels;
        return seen;
    };
    const auto line = [](const double slope, const bool steep) {
        return [slope, steep](const double x, const double y) {
            const double along = steep ? y - 36.0 : x - 48.0;
            const double across = steep ? x - 48.3 : y - 36.3;
            return across > slope * along ? 0.85 : 0.1;
        };
    };

    // Lines drawn without antialiasing, level and steep, both ways.
    for (const double slope : {1.0 / 2.0, 1.0 / 2.7, 1.0 / 3.0, 1.0 / 5.3}) {
        for (const bool steep : {false, true}) {
            for (const double way : {1.0, -1.0}) {
                const Seen seen = see(line(slope * way, steep), 1);
                const std::string name = std::string(steep ? "a steep" : "a level") + " line of slope "
                    + std::to_string(slope * way) + ": " + std::to_string(seen.before) + " to "
                    + std::to_string(seen.after);
                require(seen.after < 0.6 * seen.before, name + ", nearer to the true one");
            }
        }
    }
    // The same line, smoothed by the game: nothing lost, and it moves less.
    for (const double slope : {1.0 / 2.7, 1.0 / 5.3, 1.0 / 8.0}) {
        const double stepped = see(line(slope, false), 1).moved;
        for (const int samples : {2, 8}) {
            const Seen seen = see(line(slope, false), samples);
            require(seen.after < 1.1 * seen.before && seen.moved < 0.6 * stepped,
                "a line the game smoothed is left as good as it was");
        }
    }
    // A border along the texels, a window, single texels and a stroke one
    // texel wide: nothing moves.
    const auto still = [&](const std::string& what, auto&& paint) {
        require(see(paint, 1).moved == 0.0, what + " stays where it is");
    };
    still("a level border", [](double, const double y) { return y > 36.5 ? 0.9 : 0.2; });
    still("an upright border", [](const double x, double) { return x > 48.5 ? 0.9 : 0.2; });
    still("a window", [](const double x, const double y) {
        return std::abs(x - 48.0) < 11.5 && std::abs(y - 36.0) < 6.5 ? 0.9 : 0.2;
    });
    still("windows two texels apart", [](const double x, const double y) {
        const int column = static_cast<int>(std::floor(x + 0.5));
        const int row = static_cast<int>(std::floor(y + 0.5));
        return column % 7 < 5 && row % 9 < 7 ? 0.9 : 0.2;
    });
    still("single texels", [](const double x, const double y) {
        const int column = static_cast<int>(std::floor(x + 0.5));
        const int row = static_cast<int>(std::floor(y + 0.5));
        return column % 5 == 2 && row % 4 == 1 ? 0.9 : 0.2;
    });
    still("strokes one texel wide", [](const double x, const double y) {
        const int column = static_cast<int>(std::floor(x + 0.5));
        const int row = static_cast<int>(std::floor(y + 0.5));
        return (column % 8 == 3 && row % 12 < 9) || (row % 12 == 4 && column % 8 < 6) ? 0.9 : 0.2;
    });
    still("a slow gradient", [](const double x, const double y) { return 0.3 + 0.002 * x + 0.001 * y; });
    still("a line under the contrast", [](const double x, const double y) {
        return y - 36.3 > (x - 48.0) / 4.0 ? 0.60 : 0.45;
    });
}

// The members of a shader's MakoParams block, in order, without comments.
// The picture in a texture of the window's and the result over it, step by
// step as Gpu::upscale_within does it. Before each step all it will store is
// spoilt in the texture: none of it may be read from there.
namespace within = lsfg::plugin::framegen::within;
struct Within {
    int window_width;
    int window_height;
    int crop_x;
    int crop_y;
    int crop_width;
    int crop_height;
    int width;
    int height;
};
void within_is_the_same(const Within& size, const Shader& walk, const Shader* const edges, const float flat,
    std::size_t& most_steps) {
    const Frame whole = colours(size.crop_width, size.crop_height, 0, 0);
    const Look look{size.width, size.height, 0.6F, flat, 0};
    const std::string name = named(whole, look) + (size.crop_y != 0 ? " from the bottom" : "") + (edges != nullptr ? " with edges" : "");
    const glsl::Target should = [&] {
        Drawn drawn = draw(whole, look, walk);
        if (edges != nullptr) {
            const glsl::Target moved = draw(whole, look, walk, edges).first;
            return moved;
        }
        return drawn.first;
    }();

    const auto place = [&size](const int x, const int y) { return static_cast<std::size_t>(y * size.window_width + x); };
    std::vector<glsl::vec4> window(place(0, size.window_height), glsl::vec4{7.0F, -5.0F, 9.0F, 3.0F});
    for (int y = 0; y < size.crop_height; ++y) {
        for (int x = 0; x < size.crop_width; ++x) {
            window[place(size.crop_x + x, size.crop_y + y)] = whole.at(x, y);
        }
    }
    std::vector<glsl::vec4> apart(place(0, within::rows_apart), glsl::vec4{5.0F, 8.0F, -6.0F, 2.0F});

    const within::Ask ask{size.crop_y, size.crop_height, size.height, true, edges != nullptr};
    const within::Plan plan = within::plan(ask);
    require(plan.fits, name + ": it can be done within the texture");
    most_steps = std::max(most_steps, plan.count);
    const auto u = [](const int v) { return static_cast<std::uint32_t>(v); };
    const mako::Params params = mako::params(mako::Inputs{u(size.crop_x), u(size.crop_y), u(size.crop_width),
        u(size.crop_height), u(size.window_width), u(size.window_height), u(size.width), u(size.height), look.sharpness,
        flat, 0});
    const std::uint32_t columns = mako::walk_columns(u(size.width));
    std::vector<glsl::uint> marks(mako::marks_bytes(u(size.width), u(size.crop_height)) / 4U, 0xDEADBEEFU);
    bool together = true;
    const auto run = [&](const Shader& shader, const mako::Params& with, const bool from_apart, glsl::Target& into,
                         const std::size_t first_strip, const std::uint32_t rows) {
        std::memcpy(shader.params, &with, sizeof(with));
        *shader.src = from_apart ? glsl::sampler2D{size.window_width, within::rows_apart, apart.data()}
                                 : glsl::sampler2D{size.window_width, size.window_height, window.data()};
        shader.dst->to = &into;
        shader.dst2->to = &into;
        // The marks from that strip on.
        const auto begin = marks.begin() + static_cast<std::ptrdiff_t>(first_strip * columns * 32U);
        glsl::marks.words.assign(begin, marks.end());
        glsl::past_the_end = false;
        together = glsl::dispatch(shader.main_of_lane, columns, rows) && !glsl::past_the_end && together;
        std::copy(glsl::marks.words.begin(), glsl::marks.words.end(), begin);
    };
    const auto merged = [&](const glsl::Target& from) {
        for (std::size_t i = 0; i < from.stores.size(); ++i) {
            if (from.stores[i] != 0) {
                window[place(static_cast<int>(i) % size.width, static_cast<int>(i) / size.width)] = from.pixels[i];
            }
        }
    };
    for (std::size_t index = 0; index < plan.count; ++index) {
        const within::Step& step = plan.steps[index];
        if (step.apart) {
            within::keep(step, [&](const int from, const int to, const int rows) {
                require(from >= 0 && to >= 0 && std::max(from, to) + rows <= within::rows_apart
                        && std::abs(from - to) >= rows, name + ": the rows kept move without running into each other");
                std::copy_n(apart.begin() + static_cast<std::ptrdiff_t>(place(0, from)), place(0, rows),
                    apart.begin() + static_cast<std::ptrdiff_t>(place(0, to)));
            });
            require(step.copied.from + step.origin >= 0 && step.copied.to + step.origin <= within::rows_apart,
                name + ": the rows copied fit in the memory apart");
            for (int y = step.copied.from; y < step.copied.to; ++y) {
                for (int x = 0; x < size.crop_width; ++x) {
                    apart[place(x, y + step.origin)] = window[place(size.crop_x + x, size.crop_y + y)];
                }
            }
        }
        const mako::Params with = within::step_params(params, plan, step, u(size.window_width), u(within::rows_apart));
        const auto strips = static_cast<std::uint32_t>(step.last - step.first);
        const std::vector<glsl::uint> marks_before = marks;
        const std::vector<glsl::vec4> window_before = window;
        for (const bool spoilt : {false, true}) {
            glsl::Target walked(size.width, size.height);
            marks = marks_before;
            run(walk, with, step.apart, walked, static_cast<std::size_t>(step.first), strips);
            glsl::Target edged(size.width, size.height);
            if (edges != nullptr && step.edge_last > step.edge_first) {
                run(*edges, within::edge_params(with, plan, step), step.apart, edged,
                    static_cast<std::size_t>(step.edge_first / within::edges_per_strip),
                    static_cast<std::uint32_t>(step.edge_last - step.edge_first));
            }
            require(walked.outside == 0 && edged.outside == 0, name + ": no store outside the output");
            if (spoilt) {
                window = window_before;
                merged(walked);
                merged(edged);
                continue;
            }
            for (glsl::Target* const target : {&walked, &edged}) {
                std::fill(target->pixels.begin(), target->pixels.end(), glsl::vec4{-9.0F, 6.0F, 8.0F, 0.0F});
                merged(*target);
            }
        }
    }
    require(together, name + ": the groups go together, inside their lists");
    double most = 0.0;
    for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
            const glsl::vec4& is = window[place(x, y)];
            const glsl::vec4& was = should.pixels[static_cast<std::size_t>(y * size.width + x)];
            most = std::max({most, static_cast<double>(std::abs(is.x - was.x)), static_cast<double>(std::abs(is.y - was.y)),
                static_cast<double>(std::abs(is.z - was.z))});
        }
    }
    require(most < 2e-3, name + ": the same picture as in an image of its own, to " + std::to_string(most));
}

void test_within() {
    // Heights a game may draw in a window of 1080 or 720 rows, a few columns
    // of each; the picture at the texture's top, and at its bottom.
    std::size_t most_steps = 0;
    for (const auto& [crop, height] : {std::pair{540, 1080}, {720, 1080}, {810, 1080}, {900, 1080}, {972, 1080},
             {1008, 1080}, {1060, 1080}, {1079, 1080}, {1080, 1080}, {360, 720}, {480, 720}, {540, 720}, {600, 720},
             {648, 720}, {719, 720}, {720, 720}, {45, 64}, {31, 33}, {33, 64}, {5, 40}, {1, 32}}) {
        for (const bool bottom : {false, true}) {
            const Within size{70, height, bottom ? 3 : 0, bottom ? height - crop : 0, 33, crop, 64, height};
            within_is_the_same(size, walk_mako_shader, nullptr, 0.0F, most_steps);
            within_is_the_same(size, walk_mako_flat_marks_shader, &edges_mako_shader, 0.02F, most_steps);
            within_is_the_same(size, walk_fsr1_marks_shader, &edges_fsr1_shader, 0.0F, most_steps);
        }
    }
    // Every height, and the passes that go pixel by pixel (a texel above the
    // pixels' and two below): the rows alone.
    std::size_t pixel_steps = 0;
    std::size_t usual_steps = 0;  // from half of the rows up
    for (const int height : {720, 1080}) {
        for (int crop = 90; crop <= height; ++crop) {
            for (const bool bottom : {false, true}) {
                const int crop_y = bottom ? height - crop : 0;
                for (const bool edges : {false, true}) {
                    const within::Plan plan = within::plan({crop_y, crop, height, true, edges});
                    require(plan.fits, std::to_string(crop) + " rows to " + std::to_string(height));
                    most_steps = std::max(most_steps, plan.count);
                    usual_steps = std::max(usual_steps, 2 * crop >= height ? plan.count : 0U);
                }
                const within::Plan plan = within::plan({crop_y, crop, height, false, false});
                require(plan.fits, std::to_string(crop) + " rows to " + std::to_string(height) + " by pixels");
                pixel_steps = std::max(pixel_steps, plan.count);
                constexpr int gone = -1;
                std::vector<int> window(static_cast<std::size_t>(height), gone);
                std::vector<int> apart(static_cast<std::size_t>(within::rows_apart), gone);
                for (int y = 0; y < crop; ++y) {
                    window[static_cast<std::size_t>(crop_y + y)] = y;
                }
                int done = 0;
                bool right = true;
                for (std::size_t index = 0; index < plan.count; ++index) {
                    const within::Step& step = plan.steps[index];
                    if (step.apart) {
                        within::keep(step, [&](const int from, const int to, const int rows) {
                            std::copy_n(apart.begin() + from, rows, apart.begin() + to);
                        });
                        for (int y = step.copied.from; y < step.copied.to; ++y) {
                            apart[static_cast<std::size_t>(y + step.origin)] = window[static_cast<std::size_t>(crop_y + y)];
                        }
                    }
                    const int from = step.first * within::group;
                    const int to = std::min(step.last * within::group, height);
                    for (int y = from; y < to; ++y) {
                        window[static_cast<std::size_t>(y)] = gone;
                    }
                    done += to - from;
                    for (int y = from; y < to; ++y) {
                        const int b = static_cast<int>(std::floor((y + 0.5) * crop / height - 0.5));
                        for (int row = b - 1; row <= b + 2; ++row) {
                            const int want = std::clamp(row, 0, crop - 1);
                            right = right && (step.apart ? apart[static_cast<std::size_t>(want + step.origin)]
                                                         : window[static_cast<std::size_t>(crop_y + want)]) == want;
                        }
                    }
                }
                require(right && done == height, std::to_string(crop) + " rows to " + std::to_string(height)
                    + " by pixels: each row read before it is written over, and all done");
            }
        }
    }
    std::printf("within: up to %zu steps, %zu from half of the rows up, %zu by pixels\n", most_steps, usual_steps, pixel_steps);
    require(!within::plan({10, 500, 720, true, false}).fits, "a picture in the middle of its texture stays as it is");
    require(!within::plan({0, 1080, 720, true, false}).fits, "and so does one larger than the result");
}

std::string params_block(const std::string& source) {
    const std::size_t from = source.find("uniform MakoParams {\n");
    const std::size_t to = source.find("} p;", from);
    if (from == std::string::npos || to == std::string::npos) {
        return {};
    }
    std::stringstream lines(source.substr(from, to - from));
    std::string members;
    for (std::string line; std::getline(lines, line);) {
        line.resize(std::min(line.size(), line.find("//")));
        std::erase(line, ' ');
        members += line;
    }
    return members;
}

void test_sources() {
    const std::string dir = LSFG_SHADERS_DIR;
    const std::string common = read_file(dir + "/upscale/common.glsl");
    const std::string fp16 = read_file(dir + "/mako/mako_fp16.comp");
    const std::string plain = read_file(dir + "/mako/bilinear.comp");
    require(!common.empty() && !fp16.empty() && !plain.empty(), "the upscaler's sources are readable");
    // Every form stores through put(): into Mako's image, and with both into
    // the real frame's output (gpu.cpp's UpscaleParams::both at offset 108).
    for (const std::string* const source : {&common, &fp16, &plain}) {
        require(count(*source, "imageStore(") == 2 && source->find("if (p.both != 0) {") != std::string::npos,
            "the stores go through put(), the second one only with both");
        require(params_block(*source).find("floatsharpen;intboth;") != std::string::npos,
            "both follows sharpen (std140 offset 108)");
        require(source->find("layout(binding = 1, rgba8) uniform writeonly image2D dst2;") != std::string::npos,
            "the real frame's output at image binding 1");
        // gpu.cpp's 2: the RGBA8 view of a BGRX8 or BGRA8 output.
        require(source->find("imageStore(dst2, at, p.both == 2 ? v.bgra : v);") != std::string::npos,
            "the second store in B, G, R order with both 2");
    }
    // The shorter blocks are the beginning of the shared one.
    for (const std::string* const source : {&fp16, &plain}) {
        require(source->find("ivec2 o = ivec2(gl_GlobalInvocationID.xy) + p.out_origin;") != std::string::npos,
            "the passes by pixels from the dispatch's first one on");
        const std::string block = params_block(*source);
        require(block.size() > 100 && params_block(common).starts_with(block), "the same parameters, member by member");
    }
    require(params_block(common).ends_with("intboth;ivec2groups;intfirst_edge;intunused;"), "the walk's groups last (std140 offset 112)");
    {
        const std::size_t exit = fp16.find("if (all(equal(lmin, lmax))) {\n        put(o, t00);");
        require(exit != std::string::npos, "the one-colour store");
        require(exit < fp16.find("vec4 bilinear = mix(") && exit < fp16.find("makoCubicWeights(fr")
                && exit < fp16.find("vec4 centre = mix("),
            "the one-colour store comes before the bilinear mix, the weights and the taps");
    }
    for (const char* const text : {"const float t = 0.8;", "vec3(0.2126, 0.7152, 0.0722)",
             "smoothstep(0.06, 0.30, contrast)", "ringingRisk * 0.22", "mix(0.18, 0.32, confidence)",
             "mix(1.0, 0.55, ringingRisk)", "3.0 * (0.02 + contrast * 0.08)", "< p.flat_threshold)",
             "GPL-3.0-or-later"}) {
        require(fp16.find(text) != std::string::npos, std::string("MAKO's constant: ") + text);
    }
    require(count(fp16, "uniform sampler2D src;") == 1 && count(common, "uniform sampler2D src;") == 1,
        "a bound texture (TEXS / TLDS)");
    require(count(fp16, "texelFetch(src") == 4, "four texel loads");
    require(fp16.find("3.0 * p.sharpness") != std::string::npos, "MAKO's constant: 3.0 * p.sharpness");
    require(count(fp16, "MAKO_TAP(") + count(fp16, "MAKO_TAP_FIRST(") == 10, "the FP16 form sums eight taps");
    require(fp16.find("rec = clamp(rec, lmin, lmax);") != std::string::npos, "the FP16 clamps stay in f32");

    // The walk: a row of texels is fetched once, and nothing else is.
    const std::string walk = read_file(dir + "/upscale/walk.glsl");
    const std::string mako_walk = read_file(dir + "/mako/mako.comp");
    const std::string fsr_walk = read_file(dir + "/fsr/fsr1.comp");
    require(count(mako_walk, "texelFetch(src") == 4 && count(mako_walk, "textureLod(") == 0,
        "Mako's walk fetches four texels a row and samples none");
    require(count(fsr_walk, "texelFetch(src") == 4, "and FSR 1's too");
    const std::string edges = read_file(dir + "/upscale/edges.comp");
    for (const std::string* const source : {&mako_walk, &fsr_walk}) {
        require(source->find("\n//@include \"../upscale/common.glsl\"\n") != std::string::npos
                && source->find("\n//@include \"../upscale/walk.glsl\"\n") != std::string::npos
                && count(*source, "imageStore(") == 0 && source->find("GPL-3.0-or-later") != std::string::npos,
            "the shared pieces come from the include lines");
    }
    // Both sides of the marks and of the dispatch.
    require(walk.find("layout(std430, binding = 0) writeonly buffer Marks { uint marks[]; };") != std::string::npos
            && edges.find("layout(std430, binding = 0) readonly buffer Marks { uint marks[]; };") != std::string::npos,
        "the marks at storage binding 0 of both passes");
    for (const std::string* const source : {&mako_walk, &fsr_walk, &edges}) {
        require(source->find("layout(local_size_x = 32, local_size_y = 1, local_size_z = 1) in;") != std::string::npos,
            "groups of one warp");
    }
    const std::string slices = std::to_string(mako::edge_groups);
    require(edges.find("group = gl_WorkGroupID.y + uint(p.first_edge);") != std::string::npos
            && edges.find("group / " + slices + "u") != std::string::npos
            && edges.find("group % " + slices + "u * " + std::to_string(32U / mako::edge_groups) + "u")
                != std::string::npos,
        "a strip is edge_groups of the second pass");
    // AMD's notice stays with what is AMD's.
    const std::string fsr_at = read_file(dir + "/fsr/fsr1_at.glsl");
    for (const std::string* const source : {&fsr_walk, &fsr_at}) {
        for (const char* const text : {"Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.",
                 "Permission is hereby granted, free of charge", "0x7ef07ebbu"}) {
            require(source->find(text) != std::string::npos, std::string("AMD's: ") + text);
        }
    }
    for (const char* const text : {"1.0 / 32768.0", "0.5 - 0.29 * len", "-0.1875, 0.0) * p.sharpness"}) {
        require(fsr_at.find(text) != std::string::npos, std::string("AMD's: ") + text);
    }
    require(count(fsr_at, "    tap(") == 12, "EASU's twelve taps");
}

} // namespace

int main() {
    test_nine_samples_equal_mako();
    test_fast_form();
    test_crop_clamp();
    test_fp16();
    test_promises();
    test_walk_covers();
    test_walk_is_mako();
    test_walk_is_fsr();
    test_one_colour_exact();
    test_edges_pass();
    test_edges_move();
    test_within();
    test_sources();
    if (g_failures != 0) {
        std::printf("mako_tests: %d failures\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("mako_tests: OK\n");
    return EXIT_SUCCESS;
}
