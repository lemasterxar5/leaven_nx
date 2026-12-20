// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The SD card inside the game's process. The game mounts nothing the plugin
// can use, and SaltyNX's core gives back its session to the SaltySD service
// once the plugins are loaded; but that service keeps a file API for the
// running title (SaltySDCore_fopen and the rest). A Scope opens a session of
// its own to it and registers an "sdmc:" device with newlib over it, so code
// written for std::fopen (the shader cache) works unchanged while the scope
// lives. SaltySD takes one session at a time: keep scopes short.

#include <cstddef>
#include <string>
#include <vector>

namespace lsfg::plugin::sd_card {

class Scope {
public:
    Scope() noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    [[nodiscard]] bool ready() const noexcept {
        return ready_;
    }

private:
    bool ready_{};
};

// The names of the directories in path (no "." or ".."). Needs a Scope.
[[nodiscard]] std::vector<std::string> directories(const char* path);

// Appends size bytes to the file at path (created if missing) in a session of
// its own; waits for a Scope in use. False if SaltySD is busy or refuses.
[[nodiscard]] bool append(const char* path, const char* data, std::size_t size) noexcept;

} // namespace lsfg::plugin::sd_card
