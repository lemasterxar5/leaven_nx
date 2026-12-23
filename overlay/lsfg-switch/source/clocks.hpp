// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The console's clocks and the GPU's load, for the status and the dumps: a
// drop with the GPU full is the console's limit, one without it is not.

#include <switch.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace lsfg_switch::clocks {

inline constexpr std::array<PcvModuleId, 3> modules{PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC};
inline std::array<ClkrstSession, modules.size()> g_sessions{};
inline std::array<bool, modules.size()> g_open{};
inline bool g_service{};
inline std::uint32_t g_gpu{};  // nvhost-ctrl-gpu
inline bool g_gpu_open{};
inline bool g_gpu_tried{};
inline std::uint32_t g_load{};  // tenths of %, smoothed over about a second

// With sm at hand (the overlay's initServices).
inline void open() {
    g_service = R_SUCCEEDED(clkrstInitialize());
    for (std::size_t index = 0; g_service && index < modules.size(); ++index) {
        g_open[index] = R_SUCCEEDED(clkrstOpenSession(&g_sessions[index], modules[index], 3));
    }
}

inline void close() {
    for (std::size_t index = 0; index < modules.size(); ++index) {
        if (g_open[index]) {
            clkrstCloseSession(&g_sessions[index]);
            g_open[index] = false;
        }
    }
    if (g_service) {
        clkrstExit();
        g_service = false;
    }
    if (g_gpu_open) {
        nvClose(g_gpu);
        g_gpu_open = false;
    }
}

// Each frame of the page: the load now, into the average.
inline void sample() {
    if (!g_gpu_tried) {
        // The overlay's own framebuffer has nvdrv open.
        g_gpu_tried = true;
        g_gpu_open = R_SUCCEEDED(nvOpen(&g_gpu, "/dev/nvhost-ctrl-gpu"));
    }
    std::uint32_t load = 0;
    constexpr std::uint32_t get_gpu_load = 0x80044715;  // NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD
    if (g_gpu_open && R_SUCCEEDED(nvIoctl(g_gpu, get_gpu_load, &load))) {
        g_load = g_load == 0 ? load : (g_load * 31U + load) / 32U;
    }
}

inline std::uint32_t mhz(const std::size_t index) {
    std::uint32_t hz = 0;
    return g_open[index] && R_SUCCEEDED(clkrstGetClockRate(&g_sessions[index], &hz)) ? hz / 1'000'000U : 0U;
}

// 0: not read.
inline void describe(char* const text, const std::size_t size) {
    std::snprintf(text, size, "CPU %u MHz, GPU %u MHz (load %u%%), RAM %u MHz", static_cast<unsigned>(mhz(0)),
        static_cast<unsigned>(mhz(1)), static_cast<unsigned>(g_load / 10U), static_cast<unsigned>(mhz(2)));
}

} // namespace lsfg_switch::clocks
