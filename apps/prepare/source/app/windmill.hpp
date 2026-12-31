// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The model the previews show: a windmill on a small island. Made here, with
// no file to load, and full of what tells one setting from another: turning
// lattice sails, thin railings and wheat, brickwork, a sign with letters.

#include "maths.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace leaven::app::windmill {

// As the shaders read it (shaders/scene.vert).
struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
    float material;
    std::uint8_t colour[4];
};
static_assert(sizeof(Vertex) == 40);

enum class Part : std::uint8_t { ground, sails, clouds, sky };
inline constexpr std::size_t part_count = 4;

struct Range {
    std::uint32_t first{};
    std::uint32_t count{};
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::array<Range, part_count> parts{};
};

[[nodiscard]] Mesh build();

// Where to look from.
struct View {
    float yaw{};    // added to the slow swing, by the right stick
    float pitch{};
    float shift{};  // the mill to one side of the picture (Mat4::perspective)
};

// The points of the model a preview can hold in its middle.
inline constexpr Vec3 hub{0.0F, 5.35F, 2.05F};
inline constexpr Vec3 sign{-2.55F, 0.98F, 4.35F};
inline constexpr Vec3 middle{0.0F, 3.9F, 0.0F};

// std140, the block of both shaders.
struct Uniforms {
    Mat4 to_clip;
    Mat4 model;
    float sun[4];
    float eye[4];
};

struct Frame {
    std::array<Uniforms, part_count> parts;
    Mat4 to_clip;
};

// Everything as it stands at that time, in seconds.
[[nodiscard]] Frame at(double seconds, float aspect, const View& view) noexcept;

} // namespace leaven::app::windmill
