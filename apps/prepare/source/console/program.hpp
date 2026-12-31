// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The app's own shaders (a vertex and a fragment one) in a block of code.

#include "../../../../runtime/plugin/source/framegen/frame_gen.hpp"

#include <deko3d.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace leaven::console {

using lsfg::plugin::framegen::Block;

struct Program {
    Block code;
    DkShader vertex{};
    DkShader fragment{};

    [[nodiscard]] bool create(DkDevice device, std::span<const std::uint8_t> vertex_dksh,
        std::span<const std::uint8_t> fragment_dksh) noexcept;
};

// Memory both the CPU and the GPU see.
inline constexpr std::uint32_t shared_memory = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;

} // namespace leaven::console
