// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "symbols.hpp"

#include <switch.h>

#include <saltysd_dynamic.h>

namespace lsfg::plugin::symbols {

bool executable(const std::uintptr_t address, std::uintptr_t* const start, std::size_t* const size) noexcept {
    if (address == 0) {
        return false;
    }
    MemoryInfo info{};
    u32 page = 0;
    if (R_FAILED(svcQueryMemory(&info, &page, address)) || (info.perm & Perm_X) == 0) {
        return false;
    }
    if (start != nullptr) {
        *start = info.addr;
    }
    if (size != nullptr) {
        *size = info.size;
    }
    return true;
}

namespace {

constexpr std::uint32_t bl_mask = 0xFC000000U;
constexpr std::uint32_t bl_bits = 0x94000000U;

[[nodiscard]] bool readable(const std::uintptr_t address, const std::size_t bytes) noexcept {
    MemoryInfo info{};
    u32 page = 0;
    return R_SUCCEEDED(svcQueryMemory(&info, &page, address)) && (info.perm & Perm_R) != 0
        && address + bytes <= info.addr + info.size;
}

// Where a PLT stub (adrp x16; ldr x17, [x16, #o]; add x16, x16, #o; br x17)
// goes: its GOT entry. Anything else is its own target.
[[nodiscard]] std::uintptr_t through_plt(const std::uintptr_t target) noexcept {
    if (!readable(target, 16)) {
        return target;
    }
    const auto* const code = reinterpret_cast<const std::uint32_t*>(target);
    if ((code[0] & 0x9F00001FU) != 0x90000010U || (code[1] & 0xFFC003FFU) != 0xF9400211U || code[3] != 0xD61F0220U) {
        return target;
    }
    const std::uint64_t immediate = (((code[0] >> 5U) & 0x7FFFFU) << 2U) | ((code[0] >> 29U) & 3U);
    const auto pages = static_cast<std::int64_t>(immediate << 43U) >> 31;  // sign-extended, times 4 KiB
    const std::uintptr_t slot = (target & ~std::uintptr_t{0xFFF}) + static_cast<std::uintptr_t>(pages)
        + ((code[1] >> 10U) & 0xFFFU) * 8U;
    if (!readable(slot, sizeof(std::uintptr_t))) {
        return target;
    }
    return *reinterpret_cast<const std::uintptr_t*>(slot);
}

} // namespace

bool calls_any(const std::uintptr_t function, const std::size_t instructions, const std::uintptr_t* const targets,
    const std::size_t count) noexcept {
    std::uintptr_t start = 0;
    std::size_t size = 0;
    if (!executable(function, &start, &size)) {
        return false;
    }
    const std::size_t left = (start + size - function) / sizeof(std::uint32_t);
    const auto* const code = reinterpret_cast<const std::uint32_t*>(function);
    for (std::size_t index = 0; index < instructions && index < left; ++index) {
        if ((code[index] & bl_mask) != bl_bits) {
            continue;
        }
        const auto offset = static_cast<std::int64_t>(static_cast<std::uint64_t>(code[index] & 0x3FFFFFFU) << 38U) >> 36;
        const std::uintptr_t direct = function + index * sizeof(std::uint32_t) + static_cast<std::uintptr_t>(offset);
        const std::uintptr_t target = through_plt(direct);
        for (std::size_t which = 0; which < count; ++which) {
            if (targets[which] != 0 && (targets[which] == target || targets[which] == direct)) {
                return true;
            }
        }
    }
    return false;
}

void* function(const char* const name) noexcept {
    const std::uintptr_t address = SaltySDCore_FindSymbol(name);
    return executable(address) ? reinterpret_cast<void*>(address) : nullptr;
}

} // namespace lsfg::plugin::symbols
