// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Sessions to SaltyNX's port once the game runs. A game may take every
// session its process is allowed: Batman did, and every connect from the
// plugin then failed with OutOfResource (0x10801). The plugin's main, which
// runs before the game, keeps one session's worth of that limit by holding
// an idle session of its own; connect() gives it up for the moment of the
// connection and takes it back once the connection is closed.

#include <switch.h>

namespace lsfg::plugin::salty_session {

// From the plugin's main: takes the spare session.
void reserve() noexcept;

// Connects to SaltySD; release() closes it. patient: waits for another
// connection of the plugin's and tries for up to a second (the worker);
// otherwise one try, no waiting, for the game's own threads.
[[nodiscard]] ::Result connect(Handle& session, bool patient) noexcept;
void release(Handle& session) noexcept;

} // namespace lsfg::plugin::salty_session
