// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The chain's dispatches in waves (renut's lsfg_order.h, renut_lsfg_waves, A/B 640).
//
// Recorded in the graph's order the chain needs a barrier before nearly every
// dispatch, because the graph lists its work one pyramid level after another:
// 84 a generated frame. Sorted into waves by what each dispatch reads and
// writes, one barrier between two waves is enough: 41 for either network and
// any number of generated frames. A dispatch goes into the first wave after
// every earlier dispatch (in graph order) that wrote an image it reads, read an
// image it writes, or wrote an image it writes, so every dispatch still sees
// exactly the texels the graph's order gives it.
//
// No deko3d here, so the host tests check every phase of every chain.

#include <lsfg/common/image_graph.hpp>

#include <cstdint>
#include <vector>

namespace lsfg::backend::order {

struct Step {
    std::uint32_t dispatch{};
    // A barrier before this dispatch: it opens a wave.
    bool wait{};
    // That barrier also invalidates the texture cache, because the wave
    // samples an image stored into after it was sampled, since the last
    // invalidation: only then can the cache hold a stale line of it (the
    // chain's shaders only store into their storage images, and stores go
    // to the L2).
    bool invalidate{};
};

struct Access {
    const std::uint32_t* reads{};
    const std::uint32_t* writes{};
    std::uint32_t read_count{};
    std::uint32_t write_count{};
};

// The images one dispatch samples and stores at a phase. False when the
// graph's tables do not hold it.
[[nodiscard]] bool access_of(
    const graph::Graph& graph, std::uint32_t dispatch, std::uint32_t phase, Access& out) noexcept;

// Every stage, for the stage arguments below.
inline constexpr int all_stages = -1;

// The dispatches left out, by index: 1 not run (LSFG's light form, light.hpp).
// Null, for the arguments below, runs them all; with one, the orders and the
// checks are those of the dispatches that stay.
using Skip = std::vector<std::uint8_t>;

// The phase's dispatches in waves. False, with out empty, when the graph cannot
// be read; the caller then keeps the graph's own order. With a stage, only
// that stage's dispatches, in waves among themselves.
[[nodiscard]] bool waves(
    const graph::Graph& graph, std::uint32_t phase, std::vector<Step>& out, int stage = all_stages,
    const Skip* skip = nullptr);

// The graph's own order with the executor's barrier rule, as steps.
[[nodiscard]] bool graph_order(
    const graph::Graph& graph, std::uint32_t phase, std::vector<Step>& out, const Skip* skip = nullptr);

[[nodiscard]] std::uint32_t waits(const std::vector<Step>& steps) noexcept;

// The steps' invalidations of the texture cache.
[[nodiscard]] std::uint32_t invalidations(const std::vector<Step>& steps) noexcept;

// Each wave's dispatches, the most pixels first, its barrier on the first:
// the GPU runs a wave's dispatches side by side and the largest no longer
// starts behind the small ones. Within a wave no dispatch touches an image
// another stores into, so any order gives the same texels.
void largest_first(const graph::Graph& graph, graph::Extent output, std::vector<Step>& steps);

// Whether the steps give every dispatch the texels the graph's order gives it:
// every dispatch once, no two dispatches between two barriers touching an
// image one of them stores into, a sampled image stored into after it was
// sampled since the last invalidation invalidated first, and every input and
// final writer the graph order's. check_cache false leaves the texture cache rule out (the graph
// order's own barriers are looser there).
// With a stage, the steps are that stage's dispatches and the graph's order
// they are checked against is that stage's alone.
[[nodiscard]] bool same_result(
    const graph::Graph& graph,
    std::uint32_t phase,
    const std::vector<Step>& steps,
    bool check_cache = true,
    int stage = all_stages,
    const Skip* skip = nullptr);

// Whether a frame of the prepass alone leaves every later frame as the whole
// chain would: no prepass dispatch samples an image a later stage wrote
// earlier in the frame, and no image a frame samples before storing into it
// (what one frame hands the next) is last stored into by a later stage.
[[nodiscard]] bool prepass_alone_suffices(
    const graph::Graph& graph, std::uint32_t cycle, const Skip* skip = nullptr);

// renut_lsfg_skip_unshown (648): the prepass's waves for every phase, for a
// frame whose generated frames nobody will see. Empty when the prepass alone
// does not suffice or a phase fails its check.
[[nodiscard]] bool build_prepass(
    const graph::Graph& graph, std::uint32_t cycle, std::vector<std::vector<Step>>& out,
    const Skip* skip = nullptr);

// renut_lsfg_direct_out's check: where the passes that store the generated
// frames start, when they close the graph's order. Each stores into
// generated frames alone, no dispatch samples a generated frame, and no
// dispatch of another kind comes after them: run again after the chain,
// they sample what they sampled the first time and store the same texels.
// False when the graph ends otherwise.
[[nodiscard]] bool generate_tail(const graph::Graph& graph, std::uint32_t phase, std::uint32_t& first) noexcept;

// Waves for every phase of a cycle, each checked against the graph's order. On
// any failure out is cleared and the caller records in graph order.
[[nodiscard]] bool build_checked(
    const graph::Graph& graph,
    std::uint32_t cycle,
    std::vector<std::vector<Step>>& out,
    std::uint32_t* graph_waits = nullptr,
    std::uint32_t* wave_waits = nullptr,
    const Skip* skip = nullptr);

} // namespace lsfg::backend::order
