// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The little 3D arithmetic the preview's scene needs. Matrices are by
// columns, as the shaders read them; the clip space is deko3d's, y up and
// depth from 0 to 1.

#include <array>
#include <cmath>

namespace leaven::app {

struct Vec3 {
    float x{};
    float y{};
    float z{};
};

[[nodiscard]] constexpr Vec3 operator+(const Vec3 a, const Vec3 b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
[[nodiscard]] constexpr Vec3 operator-(const Vec3 a, const Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
[[nodiscard]] constexpr Vec3 operator*(const Vec3 a, const float s) noexcept {
    return {a.x * s, a.y * s, a.z * s};
}
[[nodiscard]] constexpr float dot(const Vec3 a, const Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
[[nodiscard]] constexpr Vec3 cross(const Vec3 a, const Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] inline Vec3 normalize(const Vec3 a) noexcept {
    const float length = std::sqrt(dot(a, a));
    return length > 0.0F ? a * (1.0F / length) : Vec3{0.0F, 1.0F, 0.0F};
}

struct Mat4 {
    std::array<float, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    [[nodiscard]] static Mat4 translate(const Vec3 by) noexcept {
        Mat4 out;
        out.m[12] = by.x;
        out.m[13] = by.y;
        out.m[14] = by.z;
        return out;
    }
    [[nodiscard]] static Mat4 rotate_z(const float angle) noexcept {
        Mat4 out;
        out.m[0] = std::cos(angle);
        out.m[1] = std::sin(angle);
        out.m[4] = -out.m[1];
        out.m[5] = out.m[0];
        return out;
    }
    [[nodiscard]] static Mat4 look_at(const Vec3 eye, const Vec3 target) noexcept {
        const Vec3 back = normalize(eye - target);
        const Vec3 right = normalize(cross({0.0F, 1.0F, 0.0F}, back));
        const Vec3 up = cross(back, right);
        Mat4 out;
        out.m = {right.x, up.x, back.x, 0, right.y, up.y, back.y, 0, right.z, up.z, back.z, 0,
            -dot(right, eye), -dot(up, eye), -dot(back, eye), 1};
        return out;
    }
    // shift moves the picture sideways, in halves of its width.
    [[nodiscard]] static Mat4 perspective(const float fov_y, const float aspect, const float near_plane,
        const float far_plane, const float shift) noexcept {
        const float scale = 1.0F / std::tan(fov_y * 0.5F);
        Mat4 out;
        out.m = {scale / aspect, 0, 0, 0, 0, scale, 0, 0, -shift, 0, far_plane / (near_plane - far_plane), -1, 0, 0,
            near_plane * far_plane / (near_plane - far_plane), 0};
        return out;
    }
};

[[nodiscard]] inline Mat4 operator*(const Mat4& a, const Mat4& b) noexcept {
    Mat4 out;
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            float sum = 0.0F;
            for (std::size_t index = 0; index < 4; ++index) {
                sum += a.m[index * 4 + row] * b.m[column * 4 + index];
            }
            out.m[column * 4 + row] = sum;
        }
    }
    return out;
}

// Where a point falls in the picture, from 0 to 1 and y down.
struct Spot {
    float x{0.5F};
    float y{0.5F};
};
[[nodiscard]] inline Spot project(const Mat4& to_clip, const Vec3 p) noexcept {
    const auto& m = to_clip.m;
    const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
    if (w <= 0.0F) {
        return {};
    }
    const float x = (m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / w;
    const float y = (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / w;
    return {x * 0.5F + 0.5F, 0.5F - y * 0.5F};
}

} // namespace leaven::app
