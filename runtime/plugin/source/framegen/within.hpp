// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the upscaler needs to work within one texture (within_plan.hpp, and
// Gpu::upscale_within records it): a strip of rows and the steps' parameters.
// Made only while the upscaler runs without Frame Generation.

#include "frame_gen.hpp"
#include "within_plan.hpp"

#include <deko3d.h>

#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen {

class Within {
public:
    // width: the texture's.
    [[nodiscard]] static std::size_t bytes(std::uint32_t width) noexcept;
    [[nodiscard]] bool create(DkDevice device, std::uint32_t width) noexcept;
    [[nodiscard]] std::uint32_t width() const noexcept {
        return rows_.width();
    }

private:
    friend class Gpu;
    static constexpr std::uint32_t region = 0x100;
    static constexpr std::uint32_t regions_per_step = 2;  // the walk's and "Smooth edges"'
    // A list still on the GPU keeps the parameters it was recorded with: at
    // most one other is recorded meanwhile.
    static constexpr std::uint32_t turns = 3;
    static constexpr std::uint32_t uniform_bytes
        = region * regions_per_step * static_cast<std::uint32_t>(within::most_steps) * turns;

    // The steps for a picture and their parameters, written when something
    // changed. False: it cannot be done within its texture.
    [[nodiscard]] bool ready(const within::Ask& ask, const mako::Params& params) noexcept;
    [[nodiscard]] DkGpuAddr parameters(const std::size_t step, const bool edges) const noexcept {
        return uniforms_.gpu() + place(step, edges);
    }
    [[nodiscard]] std::uint32_t place(const std::size_t step, const bool edges) const noexcept {
        return region
            * (regions_per_step * (turn_ * static_cast<std::uint32_t>(within::most_steps) + static_cast<std::uint32_t>(step))
                + (edges ? 1U : 0U));
    }

    OwnImage rows_;
    Block uniforms_;
    within::Ask ask_{};
    within::Plan plan_{};
    mako::Params params_{};
    std::uint32_t turn_{};
};

} // namespace lsfg::plugin::framegen
