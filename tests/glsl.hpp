// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// As much of GLSL as shaders/upscale/edges.glsl uses, so the tests compile
// that file itself as C++ and run what the plugin runs. Literals without a
// suffix are double here: a sum may differ from the GPU's in its last bits.
#pragma once

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace glsl {

struct vec2 {
    float x{};
    float y{};
    vec2() = default;
    explicit vec2(const double v) : x(static_cast<float>(v)), y(static_cast<float>(v)) {}
    vec2(const double vx, const double vy) : x(static_cast<float>(vx)), y(static_cast<float>(vy)) {}
    template<typename Whole>
        requires requires(Whole v) { v.x + v.y; }
    explicit vec2(const Whole v) : x(static_cast<float>(v.x)), y(static_cast<float>(v.y)) {}
};
struct vec3 {
    float r{};
    float g{};
    float b{};
};
// Named both ways, as a gather's result is read (x, y, z, w).
struct vec4 {
    float x{};
    float y{};
    float z{};
    float w{};
};
struct ivec2 {
    int x{};
    int y{};
    ivec2() = default;
    explicit ivec2(const int v) : x(v), y(v) {}
    ivec2(const int vx, const int vy) : x(vx), y(vy) {}
    int& operator[](const int axis) { return axis == 0 ? x : y; }
};
struct ivec4 {
    int x{};
    int y{};
    int z{};
    int w{};
};

inline vec2 operator+(const vec2 a, const vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline vec2 operator-(const vec2 a, const vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline vec2 operator*(const vec2 a, const vec2 b) { return {a.x * b.x, a.y * b.y}; }
inline vec4 operator+(const vec4 a, const vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
inline vec4 operator*(const vec4 a, const double k) {
    const auto f = static_cast<float>(k);
    return {a.x * f, a.y * f, a.z * f, a.w * f};
}
inline ivec2 operator+(const ivec2 a, const ivec2 b) { return {a.x + b.x, a.y + b.y}; }
inline ivec2 operator+(const ivec2 a, const int b) { return {a.x + b, a.y + b}; }
inline ivec2 operator-(const ivec2 a, const int b) { return {a.x - b, a.y - b}; }
inline ivec2 operator*(const ivec2 a, const int b) { return {a.x * b, a.y * b}; }

template<typename A, typename B>
    requires(std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
auto max(const A a, const B b) {
    using Common = std::common_type_t<A, B>;
    return std::max(static_cast<Common>(a), static_cast<Common>(b));
}
template<typename A, typename B>
    requires(std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
auto min(const A a, const B b) {
    using Common = std::common_type_t<A, B>;
    return std::min(static_cast<Common>(a), static_cast<Common>(b));
}
template<typename V, typename A, typename B>
    requires(std::is_arithmetic_v<V> && std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
auto clamp(const V v, const A low, const B high) {
    return min(max(v, low), high);
}
inline ivec2 clamp(const ivec2 v, const ivec2 low, const ivec2 high) {
    return {clamp(v.x, low.x, high.x), clamp(v.y, low.y, high.y)};
}
template<typename A>
    requires std::is_arithmetic_v<A>
auto abs(const A a) {
    return std::abs(a);
}

// A picture as a sampler sees it; what lies past it repeats its border.
struct sampler2D {
    int width{};
    int height{};
    const vec3* texels{};
    [[nodiscard]] vec3 at(const int x, const int y) const {
        return texels[std::clamp(y, 0, height - 1) * width + std::clamp(x, 0, width - 1)];
    }
};
struct Fetched {
    vec3 rgb;
};
inline Fetched texelFetch(const sampler2D& from, const ivec2 at, int) {
    return {from.at(at.x, at.y)};
}
// The four texels around a point, in a gather's order: (0, 1), (1, 1),
// (1, 0), (0, 0).
inline vec4 textureGather(const sampler2D& from, const vec2 at, const int channel) {
    const int x = static_cast<int>(std::floor(at.x * static_cast<float>(from.width) - 0.5F));
    const int y = static_cast<int>(std::floor(at.y * static_cast<float>(from.height) - 0.5F));
    const auto one = [&](const int dx, const int dy) {
        const vec3 c = from.at(x + dx, y + dy);
        return channel == 0 ? c.r : channel == 1 ? c.g : c.b;
    };
    return {one(0, 1), one(1, 1), one(1, 0), one(0, 0)};
}

} // namespace glsl
