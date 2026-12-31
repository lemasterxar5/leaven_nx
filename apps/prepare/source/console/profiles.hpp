// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// A game's profile on the card, read and written as the overlay does: what
// is not a setting ([title], [builds], comments) stays as it was.

#include "../app/options.hpp"

#include <cstdint>
#include <string>

namespace leaven::console::profiles {

struct Loaded {
    app::Values values;
    std::string name;  // the one its [title] has
    bool there{};
    bool readable{true};
};

[[nodiscard]] Loaded load(const std::string& root, std::uint64_t id);
[[nodiscard]] bool save(const std::string& root, std::uint64_t id, const app::Values& values);
[[nodiscard]] bool forget(const std::string& root, std::uint64_t id);

} // namespace leaven::console::profiles
