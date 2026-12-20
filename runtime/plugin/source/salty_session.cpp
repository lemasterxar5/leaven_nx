// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "salty_session.hpp"

#include <atomic>

namespace lsfg::plugin::salty_session {
namespace {

Handle g_spare_server = INVALID_HANDLE;
Handle g_spare_client = INVALID_HANDLE;
// One connection at a time holds the spare's place.
std::atomic_flag g_busy = ATOMIC_FLAG_INIT;

bool take_spare() noexcept {
    if (g_spare_server != INVALID_HANDLE) {
        return true;
    }
    if (R_FAILED(svcCreateSession(&g_spare_server, &g_spare_client, 0, 0))) {
        g_spare_server = INVALID_HANDLE;
        g_spare_client = INVALID_HANDLE;
        return false;
    }
    return true;
}

void give_spare() noexcept {
    if (g_spare_server != INVALID_HANDLE) {
        svcCloseHandle(g_spare_client);
        svcCloseHandle(g_spare_server);
        g_spare_server = INVALID_HANDLE;
        g_spare_client = INVALID_HANDLE;
    }
}

} // namespace

void reserve() noexcept {
    static_cast<void>(take_spare());
}

::Result connect(Handle& session, const bool patient) noexcept {
    while (g_busy.test_and_set(std::memory_order_acquire)) {
        if (!patient) {
            return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        }
        svcSleepThread(1'000'000);
    }
    ::Result last = 0;
    // SaltyNX serves one session at a time: a few tries, a second at most.
    const int attempts = patient ? 20 : 1;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        give_spare();
        last = svcConnectToNamedPort(&session, "SaltySD");
        if (R_SUCCEEDED(last)) {
            return 0;
        }
        session = INVALID_HANDLE;
        static_cast<void>(take_spare());
        if (attempt + 1 < attempts) {
            svcSleepThread(50'000'000);
        }
    }
    g_busy.clear(std::memory_order_release);
    return last;
}

void release(Handle& session) noexcept {
    if (session != INVALID_HANDLE) {
        svcCloseHandle(session);
        session = INVALID_HANDLE;
    }
    static_cast<void>(take_spare());
    g_busy.clear(std::memory_order_release);
}

} // namespace lsfg::plugin::salty_session
