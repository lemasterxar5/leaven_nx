// Copyright 2026 KazekiKitten (fh1-nx), ChanseyIsTheBest (renut_nx_ultimate_base), lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/backend/light.hpp>

#include <lsfg/common/shader_set.hpp>

#include <span>

namespace lsfg::backend::light {
namespace {

constexpr std::uint32_t none = 0xFFFF'FFFFU;

[[nodiscard]] std::string_view name_of(const graph::Graph& graph, const std::uint32_t dispatch) noexcept {
    const std::span<const shaders::ChainSlot> slots = shaders::chain_slots();
    const std::uint32_t slot = graph.dispatches[dispatch].slot;
    return slot < slots.size() ? std::string_view{slots[slot].name} : std::string_view{};
}

} // namespace

bool plan(const graph::Graph& graph, Plan& out) {
    out = Plan{};
    const auto refuse = [&out](const std::string_view why) {
        out = Plan{};
        out.why = why;
        return false;
    };
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    if (graph.config.generated_frames != 1 || count < 2U) {
        return refuse("not a chain of one generated frame");
    }
    const std::uint32_t last = count - 1U;
    if (name_of(graph, last) != "generate" || graph.dispatches[last].variant_count != graph::history_image_count) {
        return refuse("its last pass is not the blend this knows");
    }
    const std::uint32_t steps = steps_left_out(graph.config.flow_numerator, graph.config.flow_denominator);
    std::uint32_t alphas = 0;  // the motion search's steps begun so far
    std::uint32_t gammas = 0;
    bool moved = false;
    std::uint32_t start = none;  // the last left-out step's motion: what the first kept one starts from
    out.skip.assign(count, 0);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        const std::string_view name = name_of(graph, dispatch);
        if (name.empty()) {
            return refuse("a pass without a name");
        }
        alphas += name == "alpha.0" ? 1U : 0U;
        gammas += name == "gamma.0" ? 1U : 0U;
        const bool left_out = name == "generate" || name.starts_with("delta")
            || (name.starts_with("alpha") && alphas <= steps) || (name.starts_with("gamma") && gammas <= steps);
        out.skip[dispatch] = left_out ? 1U : 0U;
        out.kept += left_out ? 0U : 1U;
        if (name != "gamma.4") {
            continue;
        }
        order::Access access;
        if (!order::access_of(graph, dispatch, 0, access) || access.write_count != 1) {
            return refuse("a motion step with other outputs");
        }
        if (left_out) {
            start = access.writes[0];
        } else {
            moved = true;
            out.motion = access.writes[0];
        }
    }
    if (alphas != gammas || alphas <= steps || !moved || start == none) {
        return refuse("a motion search of another depth");
    }
    for (std::uint32_t phase = 0; phase < graph::history_image_count; ++phase) {
        order::Access access;
        if (!order::access_of(graph, last, phase, access) || access.read_count < 3
            || access.reads[0] != 1U - phase || access.reads[1] != phase || access.reads[2] != out.motion) {
            return refuse("the blend's inputs are others");
        }
    }
    // Every image a pass that stays samples is one that such a pass stores,
    // in this frame or an earlier one, or one nothing stores (the real
    // frames, the constant black), but for the first kept step's start,
    // which stays zero. The draw alone samples the motion field.
    std::vector<std::uint8_t> kept_store(graph.images.size(), 0);
    std::vector<std::uint8_t> left_out_store(graph.images.size(), 0);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        for (std::uint32_t variant = 0; variant < graph.dispatches[dispatch].variant_count; ++variant) {
            order::Access access;
            if (!order::access_of(graph, dispatch, variant, access)) {
                return refuse("its tables cannot be read");
            }
            for (std::uint32_t index = 0; index < access.write_count; ++index) {
                (out.skip[dispatch] != 0 ? left_out_store : kept_store)[access.writes[index]] = 1;
            }
        }
    }
    if (kept_store[start] != 0) {
        return refuse("the first step's start is written");
    }
    out.used.assign(graph.images.size(), 0);
    for (std::uint32_t image = 0; image < graph::history_image_count && image < out.used.size(); ++image) {
        out.used[image] = 1;
    }
    out.used[out.motion] = 1;
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        if (out.skip[dispatch] != 0) {
            continue;
        }
        for (std::uint32_t variant = 0; variant < graph.dispatches[dispatch].variant_count; ++variant) {
            order::Access access;
            static_cast<void>(order::access_of(graph, dispatch, variant, access));
            for (std::uint32_t index = 0; index < access.read_count; ++index) {
                const std::uint32_t image = access.reads[index];
                if (image == out.motion
                    || (left_out_store[image] != 0 && kept_store[image] == 0 && image != start)) {
                    return refuse("a pass that stays samples what one left out stores");
                }
                out.used[image] = 1;
            }
            for (std::uint32_t index = 0; index < access.write_count; ++index) {
                out.used[access.writes[index]] = 1;
            }
        }
    }
    for (std::size_t image = 0; image < graph.images.size(); ++image) {
        if (out.used[image] != 0
            && static_cast<graph::ImageRole>(graph.images[image].role) == graph::ImageRole::generated) {
            return refuse("a pass that stays stores the generated frame");
        }
    }
    return true;
}

std::uint64_t owned_memory_bytes(const graph::Graph& graph, const Plan& plan, const graph::Extent output) noexcept {
    const graph::Extent flow = graph::flow_extent(graph.config, output);
    std::uint64_t total = 0;
    for (std::size_t image = 0; image < graph.images.size(); ++image) {
        const graph::ImageDesc& desc = graph.images[image];
        const auto role = static_cast<graph::ImageRole>(desc.role);
        if (role == graph::ImageRole::history || role == graph::ImageRole::generated
            || (image < plan.used.size() && plan.used[image] == 0)) {
            continue;
        }
        const graph::Extent extent = graph::evaluate(desc, output, flow);
        total += std::uint64_t{extent.width} * extent.height
            * graph::bytes_per_pixel(static_cast<graph::Format>(desc.format));
    }
    return total;
}

Draw draw(const graph::Config& config, const graph::Extent generator, const float timestamp) noexcept {
    const float scale = graph::constant_buffer(1, config).resolution_inverse_scale;
    const float before = 2.0F * timestamp * scale;
    const float after = 2.0F * (1.0F - timestamp) * scale;
    const auto width = static_cast<float>(generator.width == 0 ? 1U : generator.width);
    const auto height = static_cast<float>(generator.height == 0 ? 1U : generator.height);
    return Draw{{before / width, before / height, after / width, after / height}, {1.0F - timestamp, timestamp}, {}};
}

} // namespace lsfg::backend::light
