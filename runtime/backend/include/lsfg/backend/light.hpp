// Copyright 2026 KazekiKitten (fh1-nx), ChanseyIsTheBest (renut_nx_ultimate_base), leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// LSFG's light form (renut's port 1210, lsfg_light.h, after fh1-nx's
// fh1_dk_lsfg_olas.h): what the chain does without, and what the generated
// frame is drawn from instead.
//
// Left out:
//   - "generate", the last pass, which blends the two real frames along the
//     motion field: a draw does it into the frame's output, at the output's
//     size, so neither the pass's image nor a copy of it is needed;
//   - every "delta" pass: a second motion field and the weights between the
//     two, for what one frame covers and the other does not. Two thirds of
//     the network's texels;
//   - the motion search's coarsest steps ("alpha" and "gamma" of the first
//     ones). The first step kept starts from an image nothing writes: zero,
//     no motion, what the graph gives its own coarsest step.
//
// The generated frame is not the whole chain's (docs/optimizaciones-gpu.md
// has it measured). The plan is refused unless the graph is the one this was
// made for, piece by piece: the whole chain runs then.
//
// No deko3d here, so the host tests make every plan.

#include <lsfg/backend/order.hpp>
#include <lsfg/common/image_graph.hpp>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace lsfg::backend::light {

inline constexpr std::uint32_t no_image = 0xFFFF'FFFFU;

struct Plan {
    order::Skip skip;                 // by dispatch: 1 left out
    std::vector<std::uint8_t> used;   // by image: 1 when what stays, or the draw, uses it
    std::uint32_t kept{};             // dispatches that run
    std::uint32_t motion{};           // the motion field's image: xy to the frame before, zw to the new one
    std::uint32_t luma{no_image};     // the new frame's brightness at the flow's size (see below)
    std::string_view why;             // when refused
};

// The motion search's steps left out at a flow scale: one at the full size,
// two at a half, three at a quarter, so that the first one kept covers as
// much of the screen with each cell. One fewer than renut's at each: the
// coarse steps cost little, and without that one the fastest motion was lost
// (docs/optimizaciones-gpu.md). A scale between two of them takes the lower
// number: a step more than needed, never one less.
[[nodiscard]] constexpr std::uint32_t steps_left_out(
    const std::uint32_t flow_numerator, const std::uint32_t flow_denominator) noexcept {
    const std::uint64_t numerator = flow_numerator == 0 ? 1U : flow_numerator;
    return flow_denominator >= 4U * numerator ? 3U : flow_denominator >= 2U * numerator ? 2U : 1U;
}

// False, with out.why, when this graph is not the one the light form was
// made for.
[[nodiscard]] bool plan(const graph::Graph& graph, Plan& out);

// graph::owned_memory_bytes of the images the plan uses.
[[nodiscard]] std::uint64_t owned_memory_bytes(
    const graph::Graph& graph, const Plan& plan, graph::Extent output) noexcept;

// What the images the chain owns take as deko3d lays them out, one after
// another in a block: the whole chain's, without a plan, or the plan's, with
// agree its two images more (below).
[[nodiscard]] std::uint64_t laid_out_bytes(
    const graph::Graph& graph, const Plan* plan, graph::Extent output, bool agree) noexcept;

// Less ghosting (opt_agree). The blend shows two images where the real
// frames do not agree along the motion field: at the edges of what moves,
// whose cells hold a mix of two motions. A small draw before it
// (shaders/lsfg/agree.frag) finds for each cell the motion the two frames'
// brightness agrees on best, and the blend (light_agree.frag) takes from that
// one where its own texels disagree. The brightness is what the chain's first
// pass makes to work on (Plan::luma); the last frame's is kept by writing two
// images by turns (FrameGen). no_image, and no such draw, when the graph's
// first pass is another.

// A cell of that draw: 16 texels of the generator's, the motion field's own
// at a flow of 1/4, and no finer at the others, where more cells cost more
// and showed no more.
inline constexpr std::uint32_t agree_cell = 16;
// The step between the brightness samples of a cell's patch, in the
// generator's texels.
inline constexpr float agree_step = 8.0F;

[[nodiscard]] constexpr graph::Extent agree_extent(const graph::Extent generator) noexcept {
    return graph::Extent{(generator.width + agree_cell - 1U) / agree_cell,
        (generator.height + agree_cell - 1U) / agree_cell};
}

// The draws' uniform (shaders/lsfg/light.frag, agree.frag, light_agree.frag,
// std140): how far the motion field reaches into each real frame, in texture
// coordinates, and each one's share. As "generate" has them for its first
// motion field: the frame before 2t of the field away and the new one 2(1-t),
// blended 1-t and t. Then agree.frag's cell and the step of its patch, in
// texture coordinates.
struct Draw {
    std::array<float, 4> reach{};
    std::array<float, 2> weight{};
    std::array<float, 2> cell{};
    std::array<float, 2> step{};
    std::array<float, 2> padding_{};
};
static_assert(sizeof(Draw) == 48);

[[nodiscard]] Draw draw(const graph::Config& config, graph::Extent generator, float timestamp) noexcept;

} // namespace lsfg::backend::light
