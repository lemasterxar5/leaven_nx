// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "observations.hpp"

#include <switch.h>

namespace lsfg::plugin {
namespace {

Observations g_observations{};
// Not a spinning flag: the game's threads take this at different
// priorities, and the console never runs a lower one while a higher one
// spins on the same core (tester's report). libnx's Mutex is the plugin's
// address-arbiter lock (sync.cpp), good on every thread.
Mutex g_lock{};

} // namespace

Observe::Observe() noexcept {
    mutexLock(&g_lock);
}

Observe::~Observe() {
    mutexUnlock(&g_lock);
}

Observations* Observe::operator->() const noexcept {
    return &g_observations;
}

Observations& Observe::operator*() const noexcept {
    return g_observations;
}

std::uint64_t now() noexcept {
    return armGetSystemTick();
}

const Observations& peek() noexcept {
    return g_observations;
}

} // namespace lsfg::plugin
