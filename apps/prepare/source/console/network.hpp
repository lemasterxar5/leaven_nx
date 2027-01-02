// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Downloads from GitHub, always encrypted and with the other end checked.

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>

namespace leaven::console::network {

struct Answer {
    std::string problem;  // what to tell the player, empty when it went well
    long status{};        // what the other end said, 0 when it said nothing
};

// The whole of url into out, up to most bytes. stop ends it halfway.
[[nodiscard]] Answer fetch(const std::string& url, std::string& out, std::size_t most, const std::atomic<bool>& stop,
    const std::function<void(std::size_t)>& received = {});

// Whether the console says it has internet: asked before looking at anything
// the player did not ask for.
[[nodiscard]] bool connected();

} // namespace leaven::console::network
