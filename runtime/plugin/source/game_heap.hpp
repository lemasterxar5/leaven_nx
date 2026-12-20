// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace lsfg::plugin::game_heap {

// Resolves the game's malloc family. False leaves the plugin on its 4 KiB
// arena, which is enough to stay out of the way and too little to generate.
[[nodiscard]] bool resolve() noexcept;

// Forwards from now on: only once the game's own heap is up.
void enable() noexcept;

[[nodiscard]] bool ready() noexcept;

} // namespace lsfg::plugin::game_heap
