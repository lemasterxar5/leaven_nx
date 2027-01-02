// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The lines of the plugin's start, in SaltyNX's own log. Each one through
// SaltySDCore_printf is five calls to the card while the game waits, and one
// with the log off: here they are gathered and go out together, and with the
// log off nothing is asked after the first time.

namespace lsfg::plugin::start_log {

// In the plugin's main, while SaltyNX's core can write: from here to its end.
class Scope {
public:
    Scope() noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

// SaltyNX's log.flag is there.
[[nodiscard]] bool on() noexcept;

// printf-style, with its newline.
void line(const char* format, ...) noexcept __attribute__((format(printf, 1, 2)));

// What is gathered, now: before what could end the game.
void write() noexcept;

} // namespace lsfg::plugin::start_log
