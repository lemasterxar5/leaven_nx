// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the help page says, in English: tr() when it is shown.

#include <span>

namespace leaven::app {

struct Topic {
    const char* title;
    const char* text;
    bool log{};  // SaltyNX's log is turned on and off here
};

[[nodiscard]] std::span<const Topic> topics() noexcept;

} // namespace leaven::app
