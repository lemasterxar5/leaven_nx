// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "frame_gen.hpp"

#include <lsfg/common/error.hpp>

#include <deko3d.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace lsfg::plugin::framegen {

// A compiled shader inside the plugin, and where it goes once loaded.
struct Program {
    const std::uint8_t* bytes;  // null: none
    std::size_t size;
    DkShader* shader;
};

// Every program into one block of code, made here. Refused when one needs
// more scratch than the queue gives.
[[nodiscard]] ErrorCode load_programs(DkDevice device, std::span<const Program> programs, Block& code) noexcept;

} // namespace lsfg::plugin::framegen
