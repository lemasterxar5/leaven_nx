// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::symbols {

// The game's function name, or nullptr. SaltyNX's lookup returns the first
// module's symbol with any value, without its section: an import's, a
// variable's. Minecraft's atexit came back as 0x105cd520, nothing the plugin
// could run (Instruction Abort in main, tester's report): an address outside
// executable memory is no function.
[[nodiscard]] void* function(const char* name) noexcept;

// Whether address lies in executable memory; that region's start and size.
[[nodiscard]] bool executable(std::uintptr_t address, std::uintptr_t* start = nullptr,
    std::size_t* size = nullptr) noexcept;

// Whether the code at function calls (bl, directly or through its module's
// PLT stub) one of targets within its first instructions.
[[nodiscard]] bool calls_any(std::uintptr_t function, std::size_t instructions, const std::uintptr_t* targets,
    std::size_t count) noexcept;

} // namespace lsfg::plugin::symbols
