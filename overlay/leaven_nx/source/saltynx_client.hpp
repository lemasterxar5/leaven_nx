// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// SaltyNX's service ("SaltySD"), the commands the overlay needs: its shared
// memory, where the runtime's link block lives, and the docked refresh. One
// session per call, ended with command 0, as SaltyNX expects of a client.
// Command numbers and payloads are SaltyNX's (masagrator, used with
// permission); the layout is CMIF's, which is what SaltyNX parses.

#include <switch.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace leaven_nx::saltynx {

// The refreshes SaltyNX knows, in the order of its allowed-refresh bit mask.
inline constexpr std::array<std::uint8_t, 14> refresh_values{40, 45, 50, 55, 60, 70, 72, 75, 80, 90, 95, 100, 110, 120};
using RefreshMask = std::uint32_t;  // bit i: refresh_values[i] allowed

[[nodiscard]] inline int refresh_index(const std::uint32_t hz) noexcept {
    for (std::size_t index = 0; index < refresh_values.size(); ++index) {
        if (refresh_values[index] == hz) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

[[nodiscard]] inline RefreshMask refresh_bit(const std::uint32_t hz) noexcept {
    const int index = refresh_index(hz);
    return index < 0 ? 0U : (1U << static_cast<unsigned>(index));
}

// SaltyNX's own default for a display it has no settings for.
inline constexpr RefreshMask default_mask = (1U << 2U) | (1U << 4U);  // 50 and 60

// SaltyNX is there when its injection port is. It takes one connection at a
// time: refused because another is there, it runs too.
[[nodiscard]] inline bool available() noexcept {
    Handle port = INVALID_HANDLE;
    const Result connected = svcConnectToNamedPort(&port, "InjectServ");
    if (R_SUCCEEDED(connected)) {
        svcCloseHandle(port);
    }
    return connected != KERNELRESULT(NotFound);
}

namespace detail {

[[nodiscard]] inline Result connect(Service& service) noexcept {
    Handle session = INVALID_HANDLE;
    Result result = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    for (int attempt = 0; attempt < 200; ++attempt) {
        result = svcConnectToNamedPort(&session, "SaltySD");
        if (R_SUCCEEDED(result)) {
            service = Service{};
            service.session = session;
            service.own_handle = 1;
            return result;
        }
        svcSleepThread(1'000'000);
    }
    return result;
}

inline void end(Service& service) noexcept {
    const std::uint64_t zero = 0;
    SfDispatchParams params{};
    params.in_send_pid = true;
    static_cast<void>(serviceDispatchImpl(&service, 0, &zero, sizeof(zero), nullptr, 0, params));
    svcCloseHandle(service.session);
}

// One command on a fresh session.
template <typename In, typename Out>
[[nodiscard]] inline Result call(const std::uint32_t command, const In& in, Out* const out, Handle* const handle = nullptr) noexcept {
    Service service;
    Result result = connect(service);
    if (R_FAILED(result)) {
        return result;
    }
    SfDispatchParams params{};
    params.in_send_pid = true;
    if (handle != nullptr) {
        params.out_handle_attrs.attr0 = SfOutHandleAttr_HipcCopy;
        params.out_handles = handle;
    }
    result = serviceDispatchImpl(&service, command, &in, sizeof(In), out, out != nullptr ? sizeof(Out) : 0, params);
    end(service);
    return result;
}

struct Empty {
    std::uint64_t zero{};
};

} // namespace detail

// Command 7: SaltyNX's shared memory, 0x1000 bytes.
[[nodiscard]] inline Result shared_memory(Handle& handle) noexcept {
    return detail::call<detail::Empty, detail::Empty>(7, detail::Empty{}, nullptr, &handle);
}

// Command 10: the display's refresh now.
[[nodiscard]] inline Result get_refresh(std::uint32_t& hz) noexcept {
    struct {
        std::uint64_t refresh{};
    } out;
    const Result result = detail::call(10, detail::Empty{}, &out);
    if (R_SUCCEEDED(result)) {
        hz = static_cast<std::uint32_t>(out.refresh & 0xFFU);
    }
    return result;
}

// Command 11: sets the display's refresh; SaltyNX refuses one not allowed.
[[nodiscard]] inline Result set_refresh(const std::uint32_t hz) noexcept {
    const std::uint64_t in = hz;
    return detail::call<std::uint64_t, detail::Empty>(11, in, nullptr);
}

// Command 13: the refreshes allowed in dock, for 1080p or for 720p.
[[nodiscard]] inline Result set_allowed(const RefreshMask mask, const bool is720p) noexcept {
    struct {
        std::uint32_t mask;
        std::uint32_t is720p;
    } in{mask, is720p ? 1U : 0U};
    return detail::call<decltype(in), detail::Empty>(13, in, nullptr);
}

// Command 16: the highest refresh the display reports and the DP link.
[[nodiscard]] inline Result docked_highest(std::uint32_t& hz, std::uint32_t& link_rate, std::uint32_t& lanes) noexcept {
    struct {
        std::uint32_t refresh{};
        std::uint32_t link_rate{};
        std::uint32_t lanes{};
        std::uint32_t reserved{};
    } out;
    const Result result = detail::call(16, detail::Empty{}, &out);
    if (R_SUCCEEDED(result)) {
        hz = out.refresh;
        link_rate = out.link_rate;
        lanes = out.lanes;
    }
    return result;
}

} // namespace leaven_nx::saltynx
