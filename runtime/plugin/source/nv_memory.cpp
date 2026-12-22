// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nv_memory.hpp"

#include "imports.hpp"
#include "link.hpp"

#include <lsfg/common/protocol.hpp>

#include <cstdint>

namespace lsfg::plugin::nv_memory {
namespace {

constexpr const char* symbol = "_ZN2nv18InitializeGraphicsEPvm";

using InitializeGraphics = void (*)(void*, std::size_t);

InitializeGraphics g_original{};
void* g_region{};
std::size_t g_size{};

[[nodiscard]] std::uint32_t units(const std::size_t bytes) noexcept {
    const std::size_t value = bytes >> 16U;
    return static_cast<std::uint32_t>(value > 0xFFFFU ? 0xFFFFU : value);
}

void initialize_graphics(void* const memory, const std::size_t size) {
    const bool larger = g_region != nullptr && g_size > size;
    link::set(protocol::diag_nv_memory, (units(larger ? g_size : 0) << 16U) | units(size));
    if (larger) {
        g_original(g_region, g_size);
        return;
    }
    g_original(memory, size);
}

} // namespace

void set_region(void* const region, const std::size_t size) noexcept {
    g_region = region;
    g_size = region != nullptr ? size & ~std::size_t{0xFFF} : 0;
}

bool arm() noexcept {
    if (g_region == nullptr || g_size == 0) {
        return false;
    }
    const imports::Sites sites = imports::find(symbol);
    if (sites.empty() || sites.overflow != 0) {
        return false;
    }
    // Not the slot's value: lazily bound, it is rtld's resolver.
    void* const current = imports::bound_target(symbol);
    if (current == nullptr) {
        return false;
    }
    g_original = reinterpret_cast<InitializeGraphics>(current);
    imports::redirect(sites, reinterpret_cast<void*>(&initialize_graphics));
    return true;
}

} // namespace lsfg::plugin::nv_memory
