// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What is kept of each game next to its profile: how its last start went
// (start.txt, lsfg/common/start_guard.hpp) and the frames generated in it
// (grown.txt, one "+N" a line, which the app adds up).

#include <cstdint>
#include <string_view>

namespace lsfg::plugin::keeper {

// From the plugin's main, which can read the card, and before anything of the
// game's is touched: writes down that it starts. True when the game has to
// start without the plugin, because its last start went wrong with it.
[[nodiscard]] bool keep_out(std::uint64_t title_id, std::string_view profile) noexcept;

// Once the game runs: a thread of the lowest priority that writes the rest.
void start() noexcept;

} // namespace lsfg::plugin::keeper
