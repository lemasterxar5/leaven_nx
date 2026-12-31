// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// "Antialiasing" (off, FXAA or SMAA 1x) of a finished picture, in place. What
// it needs is made only while it is on: the passes' code, SMAA's table and,
// when the caller has no memory free at that point of the frame, a block for
// what one pass writes down for the next (aa::own_bytes). Gpu::antialias
// records it.

#include "antialias_plan.hpp"
#include "frame_gen.hpp"

#include <deko3d.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen {

class Antialias {
public:
    // own: bytes of memory of its own for the marks and the list, 0 for none.
    [[nodiscard]] bool create(DkDevice device, aa::Kind kind, std::size_t own) noexcept;

    [[nodiscard]] aa::Kind kind() const noexcept {
        return kind_;
    }
    [[nodiscard]] std::size_t own() const noexcept {
        return own_bytes_;
    }
    // Where a picture of this size writes its marks and list: the memory
    // given, or its own.
    [[nodiscard]] aa::Places places(
        std::uint32_t width, std::uint32_t height, aa::Scratch first, aa::Scratch second) const noexcept {
        return own_bytes_ != 0 ? aa::place(kind_, width, height, aa::Scratch{own_.gpu(), own_bytes_}, {})
                               : aa::place(kind_, width, height, first, second);
    }

    // What it takes of the pool besides its own memory: the code, the
    // parameters and the table, each block's alignment included.
    static constexpr std::size_t fixed_bytes = 88U << 10U;

private:
    friend class Gpu;
    static constexpr std::uint32_t region = 0x100;
    // A list still on the GPU keeps the parameters it was recorded with: at
    // most one other is recorded meanwhile.
    static constexpr std::uint32_t regions = 4;

    // The parameters' address for the list being recorded.
    [[nodiscard]] DkGpuAddr parameters(const aa::Params& params) noexcept;
    [[nodiscard]] DkGpuAddr count() const noexcept {
        return uniforms_.gpu() + region * regions;
    }

    aa::Kind kind_{};
    Block code_;
    std::array<DkShader, 3> passes_{};
    Block uniforms_;  // the parameters, and after them how much of the list is taken
    aa::Params params_{};
    std::uint32_t turn_{};
    Block area_memory_;
    DkImage area_{};
    Block own_;
    std::size_t own_bytes_{};
};

} // namespace lsfg::plugin::framegen
