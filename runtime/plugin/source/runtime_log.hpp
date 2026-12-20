// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The runtime's own log, sdmc:/SaltySD/lsfg-switch.log, while the game runs.
// SaltySDCore_printf stops working once the plugin's main returns (the core
// gives back its session), so lines go to a small ring that a thread of the
// lowest priority writes out through a SaltySD session of its own: neither
// the game nor the present thread waits on the SD card. Only with SaltyNX's
// log.flag; lines that do not fit while the card is busy are counted and
// dropped.

namespace lsfg::plugin::runtime_log {

// From the plugin's main: whether SaltyNX's log.flag is there.
void enable(bool on) noexcept;
[[nodiscard]] bool enabled() noexcept;

// One line, printf-style, without the trailing newline.
void line(const char* format, ...) noexcept __attribute__((format(printf, 1, 2)));

} // namespace lsfg::plugin::runtime_log
