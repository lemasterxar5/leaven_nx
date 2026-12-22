// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nv_memory.hpp"

#include "imports.hpp"
#include "nv_session.hpp"


namespace lsfg::plugin::nv_memory {
namespace {

constexpr const char* symbol = "_ZN2nv18InitializeGraphicsEPvm";

using InitializeGraphics = void (*)(void*, std::size_t);

InitializeGraphics g_original{};
void* g_region{};
std::size_t g_size{};

void initialize_graphics(void* const memory, const std::size_t size) {
    const bool larger = g_region != nullptr && g_size > size;
    nv_session::begin_graphics_init();
    g_original(larger ? g_region : memory, larger ? g_size : size);
    nv_session::end_graphics_init();
}

} // namespace

void set_region(void* const region, const std::size_t size) noexcept {
    g_region = region;
    g_size = region != nullptr ? size & ~std::size_t{0xFFF} : 0;
}

bool arm() noexcept {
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
