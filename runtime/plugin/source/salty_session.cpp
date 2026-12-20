// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "salty_session.hpp"

#include <atomic>

#include "link.hpp"

namespace lsfg::plugin::salty_session {
namespace {

// An idle session to the service manager's port: applications may not
// create sessions of their own (svcCreateSession), but may connect to "sm:".
Handle g_spare = INVALID_HANDLE;
// One connection at a time holds the spare's place.
std::atomic_flag g_busy = ATOMIC_FLAG_INIT;

bool take_spare() noexcept {
    if (g_spare != INVALID_HANDLE) {
        return true;
    }
    const ::Result result = svcConnectToNamedPort(&g_spare, "sm:");
    link::set(lsfg::protocol::diag_spare_result, result);
    if (R_FAILED(result)) {
        g_spare = INVALID_HANDLE;
        link::set(lsfg::protocol::diag_spare_state, 2);
        return false;
    }
    link::set(lsfg::protocol::diag_spare_state, 1);
    return true;
}

void give_spare() noexcept {
    if (g_spare != INVALID_HANDLE) {
        svcCloseHandle(g_spare);
        g_spare = INVALID_HANDLE;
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
    // The spare's place comes back to the process only once sm: has closed
    // its end too, a moment later: the spare is given up once, and the
    // connection tried again while it frees, not retaken between tries.
    give_spare();
    const int attempts = patient ? 40 : 1;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        last = svcConnectToNamedPort(&session, "SaltySD");
        if (R_SUCCEEDED(last)) {
            return 0;
        }
        session = INVALID_HANDLE;
        if (attempt + 1 < attempts) {
            svcSleepThread(attempt < 10 ? 5'000'000 : 50'000'000);
        }
    }
    static_cast<void>(take_spare());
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
