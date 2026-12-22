// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Locks and waits that work on every thread of the game, the SDK's and the
// plugin's alike. libnx's Mutex and CondVar take the thread's handle from its
// libnx thread variables, which the SDK's threads do not have, and the NVN
// driver only works on the SDK's threads: libnx's mutexLock and friends are
// replaced at link time (sync.cpp, --wrap) with address-arbiter versions, and
// the plugin's waits use the ones here. libnx's condvarWake* are inline
// kernel calls and do not pair with these: the plugin does not use them.
//
// The arbiter's calls (svcWaitForAddress, svcSignalToAddress, 4.0.0) are not
// in every game's permissions: Splatoon 2 and Bayonetta ended at the first
// log line ("Undefined System Call", testers' report). Where the game's SDK
// does not call them the plugin's waits sleep and check, in steps of at most
// 100 us for a bounded wait and 1 ms for an unbounded one.

#include <switch.h>

#include <cstdint>

namespace lsfg::plugin::sync {

// Looks once at the game's SDK; true with the arbiter. Before the plugin's
// threads start: the look reads nnSdk's code, some milliseconds.
bool detect() noexcept;

// Waits on c, with m held, until wake() or the timeout; m is held again on
// return. May wake spuriously.
void wait(CondVar* c, Mutex* m, std::uint64_t timeout_ns = UINT64_MAX) noexcept;
void wake_one(CondVar* c) noexcept;
void wake_all(CondVar* c) noexcept;

} // namespace lsfg::plugin::sync
