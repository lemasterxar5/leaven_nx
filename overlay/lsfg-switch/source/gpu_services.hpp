// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Which of the GPU driver's services the console has, for the dump. A game
// opens memory another process lends it only through a session that may
// import any of the driver's handles (issue 2: Hyrule Warriors has no memory
// left to generate with). nvdrv:s may, but lacks five of the permissions
// the games' nvdrv has (bits 0, 5, 11, 13, 15 of 0xA83B); only nvdrv:t, the
// factory's, has every one. sm, asked for a service nobody registered,
// waits for it forever; Atmosphère's sm says whether one is registered
// (AtmosphereHasService, 65100) without waiting. Asked on a session of its
// own: whatever sm makes of the request, the overlay's session stays whole.

#include <switch.h>

#include <cstdint>
#include <cstdio>

namespace lsfg_switch::gpu_services {

inline constexpr const char* names[] = {"nvdrv", "nvdrv:a", "nvdrv:s", "nvdrv:t"};
inline constexpr std::uint32_t register_client = 0;
inline constexpr std::uint32_t atmosphere_has_service = 65100;

inline void write(std::FILE* const file) {
    Handle handle = INVALID_HANDLE;
    Result result = svcConnectToNamedPort(&handle, "sm:");
    if (R_FAILED(result)) {
        std::fprintf(file, "GPU driver services: not asked (sm: 0x%x)\n", static_cast<unsigned>(result));
        return;
    }
    TipcService sm{};
    tipcCreate(&sm, handle);
    // The process's id first, as libnx's smInitialize sends it.
    TipcDispatchParams with_pid{};
    with_pid.in_send_pid = true;
    result = tipcDispatchImpl(&sm, register_client, nullptr, 0, nullptr, 0, with_pid);
    std::fprintf(file, "GPU driver services (Atmosphere's sm):");
    for (const char* const name : names) {
        std::uint8_t registered = 0;
        if (R_SUCCEEDED(result)) {
            const SmServiceName service = smEncodeName(name);
            result = tipcDispatchImpl(&sm, atmosphere_has_service, &service, sizeof(service), &registered,
                sizeof(registered), TipcDispatchParams{});
        }
        if (R_SUCCEEDED(result)) {
            std::fprintf(file, " %s %s", name, (registered & 1U) != 0 ? "yes" : "no");
        } else {
            std::fprintf(file, " %s unknown (0x%x)", name, static_cast<unsigned>(result));
        }
    }
    std::fprintf(file, "\n");
    tipcClose(&sm);
}

} // namespace lsfg_switch::gpu_services
