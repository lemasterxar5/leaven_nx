// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "symbols.hpp"

#include <switch.h>

#include <saltysd_dynamic.h>

#include <cstring>
#include <elf.h>
#include <string_view>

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
// goes: the address of its GOT entry, 0 for anything else.
[[nodiscard]] std::uintptr_t plt_slot(const std::uintptr_t target) noexcept {
    if (!readable(target, 16)) {
        return 0;
    }
    const auto* const code = reinterpret_cast<const std::uint32_t*>(target);
    if ((code[0] & 0x9F00001FU) != 0x90000010U || (code[1] & 0xFFC003FFU) != 0xF9400211U || code[3] != 0xD61F0220U) {
        return 0;
    }
    const std::uint64_t immediate = (((code[0] >> 5U) & 0x7FFFFU) << 2U) | ((code[0] >> 29U) & 3U);
    const auto pages = static_cast<std::int64_t>(immediate << 43U) >> 31;  // sign-extended, times 4 KiB
    const std::uintptr_t slot = (target & ~std::uintptr_t{0xFFF}) + static_cast<std::uintptr_t>(pages)
        + ((code[1] >> 10U) & 0xFFFU) * 8U;
    return readable(slot, sizeof(std::uintptr_t)) ? slot : 0;
}

// The name the module at base (its code's start) imports into slot, from its
// PLT relocations; nullptr when there is none.
[[nodiscard]] const char* import_name(const std::uintptr_t base, const std::uintptr_t slot) noexcept {
    const std::uintptr_t mod = base + (readable(base, 8) ? reinterpret_cast<const std::uint32_t*>(base)[1] : 0U);
    if (mod == base || !readable(mod, 8) || *reinterpret_cast<const std::uint32_t*>(mod) != 0x30444F4DU) {  // MOD0
        return nullptr;
    }
    const std::uintptr_t dynamic
        = mod + static_cast<std::uintptr_t>(std::int64_t{reinterpret_cast<const std::int32_t*>(mod)[1]});
    std::uintptr_t relocations = 0;
    std::uintptr_t symbols = 0;
    std::uintptr_t strings = 0;
    std::size_t bytes = 0;
    for (std::uintptr_t at = dynamic; readable(at, sizeof(Elf64_Dyn)); at += sizeof(Elf64_Dyn)) {
        const auto& entry = *reinterpret_cast<const Elf64_Dyn*>(at);
        if (entry.d_tag == DT_NULL) {
            break;
        }
        switch (entry.d_tag) {
        case DT_JMPREL:
            relocations = base + entry.d_un.d_ptr;
            break;
        case DT_PLTRELSZ:
            bytes = entry.d_un.d_val;
            break;
        case DT_SYMTAB:
            symbols = base + entry.d_un.d_ptr;
            break;
        case DT_STRTAB:
            strings = base + entry.d_un.d_ptr;
            break;
        default:
            break;
        }
    }
    if (relocations == 0 || symbols == 0 || strings == 0 || !readable(relocations, bytes)) {
        return nullptr;
    }
    const auto* const list = reinterpret_cast<const Elf64_Rela*>(relocations);
    for (std::size_t index = 0; index < bytes / sizeof(Elf64_Rela); ++index) {
        if (base + list[index].r_offset != slot) {
            continue;
        }
        const std::uintptr_t symbol = symbols + ELF64_R_SYM(list[index].r_info) * sizeof(Elf64_Sym);
        if (!readable(symbol, sizeof(Elf64_Sym))) {
            return nullptr;
        }
        const std::uintptr_t name = strings + reinterpret_cast<const Elf64_Sym*>(symbol)->st_name;
        return readable(name, 1) ? reinterpret_cast<const char*>(name) : nullptr;
    }
    return nullptr;
}

} // namespace

bool in_module(const std::uintptr_t address, const char* const name) noexcept {
    std::uintptr_t start = 0;
    std::size_t size = 0;
    // Zero, the name's length, the name (a path in some builds).
    if (!executable(address, &start, &size) || !readable(start + size, 8)) {
        return false;
    }
    const auto* const header = reinterpret_cast<const std::uint32_t*>(start + size);
    const std::size_t length = header[1];
    if (header[0] != 0 || length == 0 || length > 512 || !readable(start + size, 8 + length)) {
        return false;
    }
    const std::string_view path{reinterpret_cast<const char*>(header + 2), length};
    return path.find(name) != std::string_view::npos;
}

bool calls_any(const std::uintptr_t function, const std::size_t instructions, const std::uintptr_t* const targets,
    const char* const* const names, const std::size_t count) noexcept {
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
        const std::uintptr_t slot = plt_slot(direct);
        const std::uintptr_t target = slot != 0 ? *reinterpret_cast<const std::uintptr_t*>(slot) : direct;
        const char* const name = slot != 0 ? import_name(start, slot) : nullptr;
        for (std::size_t which = 0; which < count; ++which) {
            if ((targets[which] != 0 && (targets[which] == target || targets[which] == direct))
                || (name != nullptr && std::strcmp(name, names[which]) == 0)) {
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
