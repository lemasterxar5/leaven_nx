// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The shader caches, read into memory in the plugin's main. Once the game
// runs the plugin cannot reach the SD card: a game such as Batman holds
// every session its process may have, so no session to SaltySD can be
// opened (OutOfResource, 0x10801). In main SaltyNX's core still holds its
// own, and reads every cache with it into memory set aside from the heap
// (SaltySDCore_ReserveMemory), from the one file they are all kept in when
// it is good (lsfg/common/cache_pack.hpp). A Scope then serves them as an
// "sdmc:" device, read-only, so the cache store reads them unchanged.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lsfg::plugin::preload {

// What load() sets aside for the caches; least for a game that cannot do
// without its memory while it starts (the profile's reserve_when = running):
// SaltyNX sets aside no less than 2 MiB, and one network's caches at every
// flow take 0.6 of them.
inline constexpr std::size_t usual_room = 4U << 20U;
inline constexpr std::size_t least_room = 2U << 20U;

// From main, before the game: reads the caches. Allocates nothing from the
// plugin's heap (a few KiB in main). Returns the files read.
unsigned load(std::size_t room = usual_room) noexcept;

// Before load(): extra bytes to set aside past the caches' room, for the
// plugin's pool (the profile's reserve_mb). If the whole reservation is
// refused, load() reserves only the caches' part.
void set_extra(std::size_t bytes) noexcept;
// That memory alone, in place of load(): for a game with nothing to generate,
// whose caches nobody reads.
void reserve_extra() noexcept;
// What the reservation has past the caches (their unused part and the
// profile's), taken once whole for the pool; null without it.
[[nodiscard]] void* take_extra(std::size_t& size) noexcept;

[[nodiscard]] bool loaded() noexcept;
[[nodiscard]] std::size_t bytes() noexcept;
// How load() read them, and how long the game waited for it.
[[nodiscard]] bool from_pack() noexcept;
[[nodiscard]] std::uint32_t milliseconds() noexcept;

// The directories read under root ("sdmc:/..."), by name.
[[nodiscard]] std::vector<std::string> directories(const char* root);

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

} // namespace lsfg::plugin::preload
