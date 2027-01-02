// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "start_log.hpp"

#include <switch.h>

#include <saltysd_core.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdio>

namespace lsfg::plugin::start_log {
namespace {

constexpr const char* flag = "sdmc:/SaltySD/flags/log.flag";
constexpr const char* path = "sdmc:/SaltySD/saltynx_core.log";  // SaltySDCore_printf's
constexpr std::size_t line_capacity = 256;

bool g_on{};
std::array<char, 4096> g_text{};
std::size_t g_size{};

} // namespace

Scope::Scope() noexcept {
    FILE* const file = SaltySDCore_fopen(flag, "r");
    g_on = file != nullptr;
    if (g_on) {
        SaltySDCore_fclose(file);
    }
}

Scope::~Scope() {
    write();
    g_on = false;
}

bool on() noexcept {
    return g_on;
}

void line(const char* const format, ...) noexcept {
    if (!g_on) {
        return;
    }
    if (g_text.size() - g_size < line_capacity) {
        write();
    }
    std::va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(g_text.data() + g_size, line_capacity, format, args);
    va_end(args);
    if (length > 0) {
        g_size += std::min(static_cast<std::size_t>(length), line_capacity - 1);
    }
}

void write() noexcept {
    if (g_size == 0) {
        return;
    }
    if (FILE* const file = SaltySDCore_fopen(path, "ab"); file != nullptr) {
        static_cast<void>(SaltySDCore_fwrite(g_text.data(), 1, g_size, file));
        SaltySDCore_fclose(file);
    }
    g_size = 0;
}

} // namespace lsfg::plugin::start_log
