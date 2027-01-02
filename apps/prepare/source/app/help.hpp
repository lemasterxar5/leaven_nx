// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the help page says, in English: tr() when it is shown.

#include <cstdint>
#include <span>

namespace leaven::app {

struct Topic {
    const char* title;
    const char* text;
    // What is turned on and off in it.
    enum class Turns : std::uint8_t { nothing, log, safe_start };
    Turns turns{};
};

[[nodiscard]] std::span<const Topic> topics() noexcept;

} // namespace leaven::app
