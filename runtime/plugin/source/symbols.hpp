// Copyright 2026 leaven_nx contributors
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

// Whether that many bytes from address can be read, in one region of memory.
[[nodiscard]] bool readable(std::uintptr_t address, std::size_t bytes) noexcept;

// Whether address is in the code of the module named name ("nnSdk"), from
// the name at the start of its read-only data, where Atmosphere reads it too.
// Not from the module of one of its functions: SaltyNX's lookup may give the
// game's own stub for that function, in the game's module.
[[nodiscard]] bool in_module(std::uintptr_t address, const char* name) noexcept;

// Whether the code at function calls (bl, directly or through its module's
// PLT stub) one of targets, or imports one of names there, within its first
// instructions. By name too since plugins load before the game's rtld has
// filled the stubs' slots: until then they hold no function's address.
[[nodiscard]] bool calls_any(std::uintptr_t function, std::size_t instructions, const std::uintptr_t* targets,
    const char* const* names, std::size_t count) noexcept;

} // namespace lsfg::plugin::symbols
