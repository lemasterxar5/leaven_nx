// Copyright 2026 lsfg switch contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base)
// SPDX-License-Identifier: GPL-3.0-or-later

// Port of renut's tools/tests/mako_upscale_test.py to C++ (no numpy on the
// build machines), extended to the compute form in shaders/mako:
//   - the nine-sample form equals MAKO's plain 4x4 cubic (tension 0.8);
//   - the fast form (eight samples, the middle tap from the four loaded
//     texels) equals the nine-sample form without the flat test, and stays
//     within twice the threshold with it;
//   - clamping sample coordinates to the crop's texel centres is exactly
//     MAKO's clamp to edge, for a crop smaller than its texture;
//   - FP16 accumulation (renut_mako_fp16) stays within half-precision error;
//   - what the arithmetic promises: flat stays flat, sharpness 0 stays in the
//     2x2 range, the result inside MAKO's envelope and never below 0;
//   - the fast form's rewrite does the same single-precision arithmetic: its
//     whole-texel tap positions and clamp bounds are the old ones bit for
//     bit, and the group table the CPU works out (mako_params.hpp) puts
//     every texel its pixels fetch in the group's tile up to 1.4 times the
//     output;
//   - a pixel whose four texels are one colour stores that colour: the whole
//     filter in single precision, in every order a compiler may take, rounds
//     to the same 8-bit value for all 256 of them;
//   - the straightened edges (shaders/upscale/edges.glsl, compiled here as
//     C++): the tile holds every texel they and the filters after them read,
//     and none from outside the crop; a stepped line comes out nearer to the
//     true one, and corners, single texels, straight borders and edges the
//     game smoothed stay where they are;
//   - the shader sources carry MAKO's and FSR 1's constants and the expected
//     taps.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "framegen/mako_params.hpp"
#include "glsl.hpp"

// The shader's own file. Its uniforms and shared memory are plain variables
// here, and its literals double.
namespace edges {
using namespace glsl;
struct {
    vec2 src_origin;
    vec2 tex_inv;
    ivec2 origin;
    ivec2 last;
} p;
sampler2D src;
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#endif
#define layout(...)
#define uniform struct
#define shared static
#include "upscale/edges.glsl"
#undef shared
#undef uniform
#undef layout
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
} // namespace edges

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

// The compute shader's tap(): crop-relative tap position, clamped to the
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
    const double bx = std::floor(px);
    const double by = std::floor(py);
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
// samples); fast: mako_fast.comp; fast_fp16: mako_fp16.comp.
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

// The fast form's rewrite, in the shader's own single precision.
void test_fast_rewrite_exact() {
    // The taps at -1 and +2 with their + 0.5: ((b - 1) + origin) + 0.5 and
    // ((b + 2) + origin) + 0.5 were three additions, b + (origin - 0.5) and
    // b + (origin + 2.5) are one; the clamp bounds come from the CPU.
    bool same = true;
    for (int origin = 0; origin <= 2048 && same; origin += 1) {
        const float o = static_cast<float>(origin);
        for (int b = -2; b <= 2050; ++b) {
            const float bf = static_cast<float>(b);
            const float old_lo = ((bf - 1.0F) + o) + 0.5F;
            const float old_hi = ((bf + 2.0F) + o) + 0.5F;
            if (old_lo != bf + (o - 0.5F) || old_hi != bf + (o + 2.5F)) {
                same = false;
                break;
            }
        }
        for (int size = 1; size <= 4096; size += 7) {
            const float sz = static_cast<float>(size);
            const float tap_hi = o + sz - 0.5F;  // as Gpu::upscale writes it
            if (o + 0.5F != o + 0.5F || (o + sz) + (-0.5F) != tap_hi) {
                same = false;
                break;
            }
        }
    }
    require(same, "whole-texel taps and clamp bounds are the old values bit for bit");

    // Every pixel's two texels per axis inside its group's tile, from the
    // table Gpu::upscale pushes (mako_params.hpp): the tile holds every texel
    // from the group's base, each clamped to the crop, and a pixel takes it
    // from there when its base texel and the next are inside the span. Up to
    // 1.4 times the output none falls outside. Nothing but the speed depends
    // on it: a pixel outside fetches its own texels.
    struct Scale {
        int crop;
        int out;
        bool fits;
    };
    int outside = 0;
    int below = 0;
    bool spans = true;
    for (const Scale scale : {Scale{1280, 1920, true}, Scale{960, 1920, true}, Scale{720, 1080, true},
             Scale{1280, 1280, true}, Scale{1600, 1920, true}, Scale{1792, 1280, true}, Scale{1920, 1280, true}, Scale{2560, 1280, false},
             Scale{1366, 1920, true}, Scale{1, 1920, true}, Scale{900, 1080, true}, Scale{540, 1080, true}}) {
        const auto crop = static_cast<std::uint32_t>(scale.crop);
        const auto out = static_cast<std::uint32_t>(scale.out);
        const mako::Params params = mako::params(mako::Inputs{0, 0, crop, crop, crop, crop, out, out, 0.5F, 0.0F, 0});
        const mako::GroupTable table = mako::groups(params);
        int scale_outside = 0;
        for (std::uint32_t group = 0; group * 8U < out; ++group) {
            const mako::GroupLine& line = table[group];
            spans = spans && line.column_span <= mako::tile && line.column_span == line.row_span
                && line.column_base == line.row_base;
            for (std::uint32_t o = group * 8U; o < group * 8U + 8U && o < out; ++o) {
                // The shader's base texel: the product, then the fused
                // multiply-add (its final code's mad).
                const int b = mako::base_texel(o, params.out_inv[0], params.src_size[0]);
                const int a = b - line.column_base;
                below += a < 0 ? 1 : 0;
                scale_outside += a >= 0 && a + 1 < line.column_span ? 0 : 1;
            }
        }
        if (scale.fits) {
            outside += scale_outside;
        } else {
            require(scale_outside > 0, "at twice the output some pixels fetch for themselves");
        }
    }
    require(spans, "a group's span fits the tile, the same for its column and its row");
    require(below == 0, "no pixel's base texel is before its group's first");
    require(outside == 0, "the tile holds every texel up to 1.4 times the output");
    // The table Gpu::upscale pushes: as many entries as the dispatch has
    // group columns or rows, at most the 256 of the shader's MakoGroups (a
    // wider output's last groups read zeros: a span of 0, every pixel
    // fetches for itself).
    const mako::Params wide = mako::params(mako::Inputs{0, 0, 1400, 600, 1400, 600, 2100, 900, 0.5F, 0.0F, 0});
    require(mako::group_lines(wide) == mako::table_lines && mako::groups(wide)[255].column_span > 0,
        "a 2100-wide output pushes the whole table");
    const mako::Params hd = mako::params(mako::Inputs{0, 0, 1280, 720, 1280, 720, 1920, 1080, 0.5F, 0.0F, 0});
    require(mako::group_lines(hd) == 240 && mako::groups(hd)[134].row_span > 0 && mako::groups(hd)[135].row_span == 0,
        "1080p pushes 240 entries: 240 group columns, 135 group rows");
    // 3 * sharpness from the CPU: the product the shader made, at every
    // slider step.
    bool product = true;
    for (int milli = 0; milli <= 1000; ++milli) {
        const volatile float sharpness = static_cast<float>(milli) / 1000.0F;
        const volatile float three = 3.0F;
        product = product && three * sharpness == 3.0F * static_cast<float>(sharpness);
    }
    require(product, "3 * sharpness is the same product");
}

// The whole fast form for a pixel whose four texels are one colour c, in the
// shader's single precision: the reconstruction is clamped to [c, c] whatever
// the taps were, the contrast and the edges are 0, and what is left is the
// sharpening of c against the four texels' average. Each choice a compiler
// may make is tried: the order of the average's sum, the two ways to lower
// mix(), with and without the fused multiply-add.
float flat_pixel(const float c, const float taps, const float sharpen, const int order, const bool mix_lerp,
    const bool fused) {
    const auto mix = [mix_lerp, fused](const float a, const float b, const float t) {
        if (mix_lerp) {
            return fused ? std::fmaf(t, b - a, a) : a + t * (b - a);
        }
        return fused ? std::fmaf(b, t, a * (1.0F - t)) : a * (1.0F - t) + b * t;
    };
    const float rec = std::clamp(taps, c, c);
    const float bilinear = mix(mix(c, c, 0.37F), mix(c, c, 0.37F), 0.61F);
    const float l = c * 0.2126F + c * 0.7152F + c * 0.0722F;
    const float contrast = std::max(l, l) - std::min(l, l);
    const float t = std::clamp((contrast - 0.06F) / (0.30F - 0.06F), 0.0F, 1.0F);
    const float risk = t * t * (3.0F - 2.0F * t);
    const float base = mix(rec, bilinear, risk * 0.22F);
    float sum = 0.0F;
    switch (order) {
    case 0:
        sum = ((c + c) + c) + c;
        break;
    case 1:
        sum = (c + c) + (c + c);
        break;
    case 2:
        sum = c + (c + (c + c));
        break;
    default:
        sum = (c + (c + c)) + c;
        break;
    }
    const float average = 0.25F * sum;
    const float edges = std::abs(l - l) + std::abs(l - l);
    const float confidence = std::abs(edges - edges) / (edges + edges + 0.0001F);
    const float gain = sharpen * mix(0.18F, 0.32F, confidence) * mix(1.0F, 0.55F, risk);
    float sharpened = fused ? std::fmaf(base - average, gain, base) : base + (base - average) * gain;
    const float envelope = 3.0F * (0.02F + contrast * 0.08F);
    sharpened = std::clamp(sharpened, c - envelope, c + envelope);
    return std::max(sharpened, 0.0F);
}

// A store into RGBA8: clamped, times 255, to the nearest (D3D's rule, within
// 0.6 of a step: anything this close to a whole step rounds to it).
int store_unorm8(const float value) {
    return static_cast<int>(std::nearbyint(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

void test_one_colour_exact() {
    bool same = true;
    float worst = 0.0F;
    std::mt19937 rng(20261223);
    std::uniform_real_distribution<float> any(-4.0F, 4.0F);
    for (int k = 0; k <= 255 && same; ++k) {
        // The texel as the sampler returns it: k / 255 in single precision.
        const float c = static_cast<float>(k) / 255.0F;
        same = store_unorm8(c) == k;
        for (int milli = 0; milli <= 1000 && same; milli += 50) {
            const float sharpen = 3.0F * (static_cast<float>(milli) / 1000.0F);
            for (int order = 0; order < 4 && same; ++order) {
                for (int form = 0; form < 4 && same; ++form) {
                    const float out = flat_pixel(c, any(rng), sharpen, order, (form & 1) != 0, (form & 2) != 0);
                    worst = std::max(worst, std::abs(out - c) * 255.0F);
                    same = store_unorm8(out) == k;
                }
            }
        }
    }
    require(same, "a one-colour neighbourhood: the whole filter stores the colour itself, all 256 values");
    // How far from the colour the filter strays, in 8-bit steps: rounding
    // needs it under half a step.
    require(worst < 0.001F, "the one-colour filter stays within a thousandth of a step");
}

// A game's frame, one channel in all three, as a crop of a larger texture
// whose other texels hold something else.
struct Frame {
    int width;
    int height;
    int x;
    int y;
    int texture_width;
    int texture_height;
    std::vector<glsl::vec3> texels;

    template<typename Paint>
    Frame(const int w, const int h, const int ox, const int oy, Paint&& paint)
        : width(w), height(h), x(ox), y(oy), texture_width(w + 2 * ox), texture_height(h + 2 * oy),
          texels(static_cast<std::size_t>(texture_width) * static_cast<std::size_t>(texture_height),
              glsl::vec3{7.0F, 7.0F, 7.0F}) {
        for (int row = 0; row < h; ++row) {
            for (int column = 0; column < w; ++column) {
                const auto v = static_cast<float>(paint(column, row));
                texels[static_cast<std::size_t>((row + oy) * texture_width + column + ox)] = {v, v, v};
            }
        }
    }
    [[nodiscard]] float at(const int column, const int row) const {
        return texels[static_cast<std::size_t>((std::clamp(row, 0, height - 1) + y) * texture_width
                          + std::clamp(column, 0, width - 1) + x)].g;
    }
};

// Where each pixel of the output reads the frame, in texels from the centre
// of the crop's first one, before and after edge_move: the two main()s'
// lines around it. A texel of the tile that is not loaded holds any value,
// another for every seed.
struct Positions {
    int width;
    int height;
    std::vector<glsl::vec2> at;
    std::vector<glsl::vec2> move;
    bool tile_right = true;     // each loaded texel is the crop's, clamped
    bool within = true;         // nothing past the tile was asked for
    bool filter_right = true;   // EASU's twelve and Mako's four are the crop's
};

Positions positions(const Frame& frame, const int width, const int height, const unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> any(0.0F, 1.0F);
    const mako::Params params = mako::params(mako::Inputs{static_cast<std::uint32_t>(frame.x),
        static_cast<std::uint32_t>(frame.y), static_cast<std::uint32_t>(frame.width),
        static_cast<std::uint32_t>(frame.height), static_cast<std::uint32_t>(frame.texture_width),
        static_cast<std::uint32_t>(frame.texture_height), static_cast<std::uint32_t>(width),
        static_cast<std::uint32_t>(height), 0.5F, 0.0F, 0});
    const mako::GroupTable table = mako::groups(params);
    for (std::size_t line = 0; line < table.size(); ++line) {
        edges::g.group[line] = {table[line].column_base, table[line].column_span, table[line].row_base, table[line].row_span};
    }
    edges::p.src_origin = {params.src_origin[0], params.src_origin[1]};
    edges::p.tex_inv = {params.tex_inv[0], params.tex_inv[1]};
    edges::p.origin = {params.origin[0], params.origin[1]};
    edges::p.last = {params.last[0], params.last[1]};
    edges::src = {frame.texture_width, frame.texture_height, frame.texels.data()};

    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    Positions result{width, height, std::vector<glsl::vec2>(pixels), std::vector<glsl::vec2>(pixels)};
    constexpr int side = edges::tile;
    for (int gy = 0; gy * 8 < height; ++gy) {
        for (int gx = 0; gx * 8 < width; ++gx) {
            for (float* const cells : {edges::tile_r, edges::tile_g, edges::tile_b, edges::tile_luma}) {
                std::generate_n(cells, side * side, [&] { return any(rng); });
            }
            for (int l = 0; l < 64; ++l) {
                edges::load_tile({l % 8, l / 8}, {gx, gy});
            }
            const glsl::ivec2 first = edges::tile_first;
            const glsl::ivec2 inner = edges::inner_count;
            const int reach = edges::reach;
            result.within = result.within && reach >= 2 && inner.x + 2 * reach <= side && inner.y + 2 * reach <= side;
            const auto loaded_right = [&](const int cx, const int cy) {
                const float want = frame.at(first.x + cx, first.y + cy);
                const auto cell = static_cast<std::size_t>(cy * side + cx);
                return edges::tile_r[cell] == want && edges::tile_g[cell] == want && edges::tile_b[cell] == want
                    && std::abs(edges::tile_luma[cell] - want) < 1e-6F;
            };
            for (int cy = 0; cy < inner.y + 2 * reach; ++cy) {
                for (int cx = 0; cx < inner.x + 2 * reach; ++cx) {
                    result.tile_right = result.tile_right && loaded_right(cx, cy);
                }
            }
            for (int oy = gy * 8; oy < std::min(gy * 8 + 8, height); ++oy) {
                for (int ox = gx * 8; ox < std::min(gx * 8 + 8, width); ++ox) {
                    const float x = (static_cast<float>(ox) + 0.5F) * params.out_inv[0] * params.src_size[0] - 0.5F;
                    const float y = (static_cast<float>(oy) + 0.5F) * params.out_inv[1] * params.src_size[1] - 0.5F;
                    const int a = static_cast<int>(std::floor(x)) - edges::inner_first.x;
                    const int b = static_cast<int>(std::floor(y)) - edges::inner_first.y;
                    result.within = result.within && a >= 0 && a <= inner.x - 2 && b >= 0 && b <= inner.y - 2;
                    float fx = x - static_cast<float>(edges::inner_first.x + a);
                    float fy = y - static_cast<float>(edges::inner_first.y + b);
                    const int nx = fx >= 0.5F ? 1 : 0;
                    const int ny = fy >= 0.5F ? 1 : 0;
                    const glsl::vec2 move = edges::edge_move({fx - static_cast<float>(nx), fy - static_cast<float>(ny)},
                        (b + reach + ny) * side + a + reach + nx);
                    const auto pixel = static_cast<std::size_t>(oy * width + ox);
                    result.at[pixel] = {x, y};
                    result.move[pixel] = move;
                    result.within = result.within && std::abs(move.x) <= 0.5F && std::abs(move.y) <= 0.5F;
                    // The texels the filter that follows takes from the tile.
                    fx += move.x;
                    fy += move.y;
                    const int cx = a + reach + static_cast<int>(std::floor(fx));
                    const int cy = b + reach + static_cast<int>(std::floor(fy));
                    for (int dy = -1; dy <= 2; ++dy) {
                        for (int dx = -1; dx <= 2; ++dx) {
                            const bool corner = (dx == -1 || dx == 2) && (dy == -1 || dy == 2);
                            const bool in = cx + dx >= 0 && cy + dy >= 0 && cx + dx < side && cy + dy < side;
                            result.filter_right = result.filter_right && (corner || (in && loaded_right(cx + dx, cy + dy)));
                        }
                    }
                }
            }
        }
    }
    return result;
}

// The frame at a position, bilinear: the simplest filter there is after the
// move, so what the tests see is the move.
double sampled(const Frame& frame, const double x, const double y) {
    const int bx = static_cast<int>(std::floor(x));
    const int by = static_cast<int>(std::floor(y));
    const double fx = x - bx;
    const double fy = y - by;
    return (frame.at(bx, by) * (1.0 - fx) + frame.at(bx + 1, by) * fx) * (1.0 - fy)
        + (frame.at(bx, by + 1) * (1.0 - fx) + frame.at(bx + 1, by + 1) * fx) * fy;
}

void test_edges_tile() {
    // Straight and slanted shapes and single texels, over every scale the
    // form takes, in a crop with something else around it.
    std::mt19937 rng(20261226);
    std::uniform_int_distribution<int> any(0, 1 << 20);
    struct Scale {
        int width;
        int height;
        int out_width;
        int out_height;
    };
    std::size_t moved = 0;
    for (const Scale scale : {Scale{160, 90, 240, 135}, Scale{200, 113, 240, 135}, Scale{240, 135, 240, 135},
             Scale{120, 68, 240, 135}, Scale{80, 45, 240, 135}, Scale{224, 126, 160, 90}, Scale{171, 96, 240, 135},
             Scale{160, 135, 240, 135}, Scale{7, 5, 21, 40}}) {
        const std::string name = std::to_string(scale.width) + "x" + std::to_string(scale.height) + " to "
            + std::to_string(scale.out_width) + "x" + std::to_string(scale.out_height);
        require(mako::edges_fit(static_cast<std::uint32_t>(scale.width), static_cast<std::uint32_t>(scale.height),
                    static_cast<std::uint32_t>(scale.out_width), static_cast<std::uint32_t>(scale.out_height)),
            name + ": the sizes fit");
        std::array<std::array<double, 3>, 12> lines{};
        for (auto& line : lines) {
            const double angle = any(rng) * 6.283185307 / (1 << 20);
            line = {std::cos(angle), std::sin(angle),
                std::cos(angle) * (any(rng) % scale.width) + std::sin(angle) * (any(rng) % scale.height)};
        }
        const Frame frame(scale.width, scale.height, 5, 3, [&](const int x, const int y) {
            int sides = 0;
            for (const auto& line : lines) {
                sides += line[0] * x + line[1] * y > line[2] ? 1 : 0;
            }
            return any(rng) % 40 == 0 ? 0.5 : (sides % 3) * 0.45;
        });
        const Positions one = positions(frame, scale.out_width, scale.out_height, 1);
        const Positions other = positions(frame, scale.out_width, scale.out_height, 2);
        require(one.within, name + ": every texel asked for is in the tile, and no pixel moves over half a texel");
        require(one.tile_right, name + ": the tile holds the crop's own texels, clamped at its border");
        require(one.filter_right, name + ": and the ones the filter takes after the move");
        // The same moves whatever the cells nothing was loaded into hold.
        bool same = true;
        for (std::size_t pixel = 0; pixel < one.move.size(); ++pixel) {
            same = same && one.move[pixel].x == other.move[pixel].x && one.move[pixel].y == other.move[pixel].y;
            moved += one.move[pixel].x != 0.0F || one.move[pixel].y != 0.0F ? 1U : 0U;
        }
        require(same, name + ": no move depends on a texel that was not loaded");
    }
    require(moved > 5000, "the pictures have edges to straighten");

    require(mako::edges_fit(1280, 720, 1920, 1080) && mako::edges_fit(1600, 900, 1920, 1080)
            && mako::edges_fit(1920, 1080, 1920, 1080) && mako::edges_fit(1792, 1008, 1280, 720)
            && mako::edges_fit(1366, 768, 2048, 1152),
        "edges: what a console renders fits");
    require(!mako::edges_fit(1920, 1080, 1280, 720) && !mako::edges_fit(1280, 1080, 1280, 720)
            && !mako::edges_fit(1280, 720, 2049, 1080) && !mako::edges_fit(0, 720, 1280, 720)
            && !mako::edges_fit(1280, 720, 0, 720),
        "edges: over 1.4 times the output, past the table or empty does not");
    // Up to there no group's span is cut, at any size along an axis.
    bool whole = true;
    for (std::uint32_t out = 8; out <= mako::table_lines * 8U; out += 40U) {
        for (std::uint32_t crop : {out * 7U / 5U, out, out * 2U / 3U, out / 3U + 1U}) {
            const mako::Params params = mako::params(mako::Inputs{0, 0, crop, crop, crop, crop, out, out, 0.5F, 0.0F, 0});
            const mako::GroupTable table = mako::groups(params);
            for (std::uint32_t group = 0; group * 8U < out; ++group) {
                const std::uint32_t last = std::min(group * 8U + 7U, out - 1U);
                whole = whole
                    && mako::base_texel(last, params.out_inv[0], params.src_size[0]) + 2 - table[group].column_base
                        == table[group].column_span;
            }
        }
    }
    require(whole, "no span is cut up to 1.4 times the output");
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
        const Positions all = positions(frame, out_width, out_height, 1);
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
    const std::string fast = read_file(dir + "/mako/mako_fast.comp");
    const std::string fp16 = read_file(dir + "/mako/mako_fp16.comp");
    const std::string plain = read_file(dir + "/mako/bilinear.comp");
    require(!fast.empty() && !fp16.empty() && !plain.empty(), "the Mako sources are readable");
    // Every form stores through put(): into Mako's image, and with both into
    // the real frame's output (gpu.cpp's UpscaleParams::both at offset 108).
    for (const std::string* const source : {&fast, &fp16, &plain}) {
        require(count(*source, "imageStore(") == 2 && source->find("if (p.both != 0) {") != std::string::npos,
            "the stores go through put(), the second one only with both");
        require(source->find("    float sharpen;      // 3.0 * sharpness\n    int both;") != std::string::npos,
            "both follows sharpen (std140 offset 108)");
        require(source->find("layout(binding = 1, rgba8) uniform writeonly image2D dst2;") != std::string::npos,
            "the real frame's output at image binding 1");
        // gpu.cpp's 2: the RGBA8 view of a BGRX8 or BGRA8 output.
        require(source->find("imageStore(dst2, at, p.both == 2 ? v.bgra : v);") != std::string::npos,
            "the second store in B, G, R order with both 2");
    }
    // The one-colour store before any tap or weight.
    {
        const std::size_t exit = fp16.find("if (all(equal(lmin, lmax))) {\n        put(o + p.out_origin, t00);");
        require(exit != std::string::npos, "the one-colour store");
        require(exit < fp16.find("vec4 bilinear = mix(") && exit < fp16.find("makoCubicWeights(fr")
                && exit < fp16.find("vec4 centre = mix("),
            "the one-colour store comes before the bilinear mix, the weights and the taps");
    }
    {
        // The fast form's weights are the group's (worked out before the
        // tile's barrier): a pixel reads them after its one-colour store.
        const std::size_t exit = fast.find("if (all(equal(lmin, lmax))) {\n        put(o, t00);");
        require(exit != std::string::npos, "the fast form's one-colour store");
        require(exit < fast.find("vec4 cw = line_weights[l.x];") && exit < fast.find("textureLod(src")
                && exit < fast.find("vec3 centre = mix(") && exit < fast.find("vec4 centre = mix(")
                && exit < fast.find("vec3 bilinear = mix(") && fast.find("makoCubicWeights(wfr)") < fast.find("barrier();"),
            "the fast form's one-colour store comes before its pixel reads a weight or takes a tap");
    }
    for (const std::string* const source : {&fast, &fp16}) {
        require(count(*source, "uniform sampler2D src;") == 1, "a bound texture (TEXS / TLDS)");
        for (const char* const text : {"const float t = 0.8;", "vec3(0.2126, 0.7152, 0.0722)",
                 "smoothstep(0.06, 0.30, contrast)", "ringingRisk * 0.22", "mix(0.18, 0.32, confidence)",
                 "mix(1.0, 0.55, ringingRisk)", "3.0 * (0.02 + contrast * 0.08)", "< p.flat_threshold)",
                 "GPL-3.0-or-later"}) {
            require(source->find(text) != std::string::npos, std::string("MAKO's constant: ") + text);
        }
    }
    require(count(fp16, "texelFetch(src") == 4, "four texel loads");
    require(fp16.find("3.0 * p.sharpness") != std::string::npos, "MAKO's constant: 3.0 * p.sharpness");
    // The fast form: the group's tile (one load each) and the pixels' own
    // four loads for a tile too small; 3 * sharpness from the CPU.
    require(count(fast, "texelFetch(src") == 5, "the tile's load and four of a pixel's own");
    require(fast.find("shared float tile_r[tile * tile];") != std::string::npos && count(fast, "barrier();") == 1,
        "the fast form's tile by channel, loaded before one barrier");
    // What the CPU's table and the shader agree on.
    require(fast.find("const int tile = " + std::to_string(mako::tile) + ";") != std::string::npos,
        "the shader's tile is mako_params.hpp's");
    require(fast.find("layout(std140, binding = 1) uniform MakoGroups {\n    ivec4 group["
                + std::to_string(mako::table_lines) + "];") != std::string::npos,
        "the group table at uniform binding 1, as long as mako_params.hpp's");
    require(fast.find("    int both;           // the real frame's output (dst2) takes every store too: 1 as is, 2 in B, G, R order\n"
                "    // By axis") != std::string::npos
            && fast.find("    vec4 axis_scale[2];  // out_inv, src_size, src_origin, tex_inv\n    vec4 axis_taps[2];")
                != std::string::npos,
        "the values by axis follow both (std140 offsets 112 and 144)");
    // The alpha sum only where a warp has a pixel whose alphas differ.
    require(fast.find("#extension GL_ARB_shader_group_vote : require") != std::string::npos
            && count(fast, "if (allInvocationsARB(lmin.a == lmax.a)) {") == 1,
        "the alpha sum skipped by a warp's vote");
    require(fast.find("float gain = p.sharpen * mix(0.18, 0.32, confidence)") != std::string::npos,
        "the fast form's gain from 3 * sharpness");
    require(fast.find("if (p.flat_threshold > 0.0) {") != std::string::npos, "the flat test only when on");
    require(count(fast, "rgb += textureLod(src") == 8 && count(fast, "rec += textureLod(src") == 8,
        "the fast form sums eight taps on either path");
    require(fast.find("dk_h2op(") == std::string::npos, "the FP32 form has no packed halves");
    require(count(fp16, "MAKO_TAP(") + count(fp16, "MAKO_TAP_FIRST(") == 10, "the FP16 form sums eight taps");
    require(fp16.find("rec = clamp(rec, lmin, lmax);") != std::string::npos, "the FP16 clamps stay in f32");

    // The forms that straighten edges, and FSR 1.
    const std::string common = read_file(dir + "/upscale/common.glsl");
    const std::string pieces = read_file(dir + "/upscale/edges.glsl");
    const std::string smooth = read_file(dir + "/mako/mako_edges.comp");
    const std::string fsr = read_file(dir + "/fsr/fsr1.comp");
    require(!common.empty() && !pieces.empty() && !smooth.empty() && !fsr.empty(), "the new sources are readable");
    require(params_block(common) == params_block(fast) && params_block(fast).size() > 200,
        "the shared parameter block is mako_fast.comp's, member by member");
    require(count(common, "imageStore(") == 2 && common.find("if (p.both != 0) {") != std::string::npos
            && common.find("imageStore(dst2, at, p.both == 2 ? v.bgra : v);") != std::string::npos
            && common.find("layout(binding = 1, rgba8) uniform writeonly image2D dst2;") != std::string::npos,
        "their stores go through the same put()");
    for (const std::string* const source : {&smooth, &fsr}) {
        require(source->find("\n//@include \"../upscale/common.glsl\"\n") != std::string::npos
                && source->find("\n//@include \"../upscale/edges.glsl\"\n") != std::string::npos
                && count(*source, "imageStore(") == 0 && source->find("GPL-3.0-or-later") != std::string::npos,
            "the pieces come from the include lines");
    }
    require(pieces.find("layout(std140, binding = 1) uniform MakoGroups {\n    ivec4 group["
                + std::to_string(mako::table_lines) + "];") != std::string::npos,
        "their group table is mako_params.hpp's");
    for (const char* const text : {"const float t = 0.8;", "smoothstep(0.06, 0.30, contrast)", "ringingRisk * 0.22",
             "mix(0.18, 0.32, confidence)", "mix(1.0, 0.55, ringingRisk)", "3.0 * (0.02 + contrast * 0.08)",
             "< p.flat_threshold)", "rec = clamp(rec, lmin, lmax);", "float gain = p.sharpen *"}) {
        require(smooth.find(text) != std::string::npos, std::string("MAKO's constant, with edges: ") + text);
    }
    require(count(smooth, "rec += textureLod(src") == 7 && count(smooth, "vec4 above = textureLod(src") == 1,
        "eight taps with edges too");
    for (const char* const text : {"Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.",
             "Permission is hereby granted, free of charge", "0x7ef07ebbu", "1.0 / 32768.0", "0.5 - 0.29 * len",
             "-0.1875, 0.0) * p.sharpness"}) {
        require(fsr.find(text) != std::string::npos, std::string("AMD's: ") + text);
    }
    require(count(fsr, "    tap(") == 12, "EASU's twelve taps");
}

} // namespace

int main() {
    test_nine_samples_equal_mako();
    test_fast_form();
    test_crop_clamp();
    test_fp16();
    test_promises();
    test_fast_rewrite_exact();
    test_one_colour_exact();
    test_edges_tile();
    test_edges_move();
    test_sources();
    if (g_failures != 0) {
        std::printf("mako_tests: %d failures\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("mako_tests: OK\n");
    return EXIT_SUCCESS;
}
