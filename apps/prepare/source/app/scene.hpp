// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the previews show: a car driving through a city at night. Made here,
// with no file to load. The street goes by sideways, which is where 30 and
// 60 frames differ the most: lamp posts, signs with letters and lit windows
// cross the picture while the car stays in its place to be looked at.

#include "maths.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace leaven::app::scene {

// As the shaders read it (shaders/scene.vert).
struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
    float material;
    std::uint8_t colour[4];
};
static_assert(sizeof(Vertex) == 40);

// What is drawn, in order: the same stretch of street three times, one after
// another, then what does not go by.
inline constexpr std::size_t streets = 3;
inline constexpr std::size_t draws = streets + 3;  // the car, the road, the sky

struct Range {
    std::uint32_t first{};
    std::uint32_t count{};
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::array<Range, draws> parts{};
};

[[nodiscard]] Mesh build();

// Where to look from.
struct View {
    float yaw{};    // added to the slow swing, by the right stick
    float pitch{};
    float shift{};  // the car to one side of the picture (Mat4::perspective)
};

// The points of the car a preview can hold in its middle.
inline constexpr Vec3 middle{0.0F, 0.95F, 0.0F};
inline constexpr Vec3 tail{-0.45F, 1.22F, -1.75F};     // its wing, with the street going by behind
inline constexpr Vec3 letters{-0.965F, 0.52F, 0.0F};    // the name on its door
inline constexpr Vec3 passing{4.0F, 2.55F, 1.2F};         // over its roof: what goes by

// std140, the block of both shaders.
struct Uniforms {
    Mat4 to_clip;
    Mat4 model;
    float road[4];  // how far the street has gone by, in metres
    float eye[4];   // and the height of a pixel, one metre away
};

struct Frame {
    std::array<Uniforms, draws> parts;
    Mat4 to_clip;
};

// Everything as it stands at that time, in seconds, for a picture of that
// size.
[[nodiscard]] Frame at(double seconds, float width, float height, const View& view) noexcept;

} // namespace leaven::app::scene
