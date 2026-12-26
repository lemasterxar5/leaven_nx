// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <lsfg/common/error.hpp>
#include <lsfg/common/protocol.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Per-title records
namespace lsfg::profile {

inline constexpr std::size_t max_builds = 8;
inline constexpr std::size_t name_capacity = 64;
inline constexpr std::size_t version_capacity = 16;

inline constexpr std::size_t max_text_size = 8192;

struct BuildEntry {
    std::array<char, version_capacity> version{};
    std::uint8_t version_size{};
    std::uint64_t build_id{};

    [[nodiscard]] std::string_view version_view() const noexcept {
        return {version.data(), version_size};
    }
};

// Every field is optional and zero means unrecorded.
struct Presentation {
    std::uint8_t present_interval{};
    std::uint8_t swapchain_buffers{};
    std::uint32_t texture_format{};
    std::uint32_t handheld_width{};
    std::uint32_t handheld_height{};
    // window_textures: how many textures the window gets when the game gives
    // it fewer than generation needs (each frame presented needs one of its
    // own, plus the one held and the one on screen). auto = two plus the
    // frames the profile's mode generates (x2 and Auto: 3); off = never more
    // than the game's; or 3 to 5; shared = the game draws every frame into
    // one of its own, and the window is made of its others and of one new
    // texture for a game with three (two for one with two). Read at boot: a
    // change needs a restart.
    std::uint8_t window_textures{window_textures_auto};
    static constexpr std::uint8_t window_textures_auto = 0xff;
    static constexpr std::uint8_t window_textures_off = 0;
    static constexpr std::uint8_t window_textures_shared = 0xfe;
    // reserve_mb: memory set aside for the plugin before the game starts
    // (SaltyNX's reserved area): the window's textures, deko3d and the
    // generator's images, for games whose allocator has none to spare
    // (Sparking Zero). 0-128; 0 is none. The game has that much less. Read
    // at boot, and set aside only when the profile enables generation.
    std::uint8_t reserve_mb{};
    static constexpr std::uint32_t max_reserve_mb = 128;
    // reserve_when: start = reserve_mb is set aside before the game starts;
    // running = nothing is, and once the game makes its window the plugin
    // maps what it needs, up to reserve_mb, out of what the game has left to
    // map while it plays. For a game that shares all its memory out as it
    // starts, and ends there with less (Tears of the Kingdom, with 22 MB set
    // aside). Read at boot.
    bool reserve_running{};
    // ask_game: what reserve_mb, set aside before the start, lacks is asked
    // of an allocator of the game's own too, as soon as the game makes its
    // window. Without it such a game is never asked for more than was set
    // aside, as some end when they have nothing to give (Pokemon Sword). For
    // one that does not start with all of it set aside and was seen to give
    // the rest (Super Mario Odyssey: it starts with 12 MB, not with 26, and
    // gave 19 of its own). Read at boot.
    bool ask_game{};
    // nv_memory_mb: memory for the game's nvdrv session, set aside with
    // reserve_mb and given to nv::InitializeGraphics in place of the game's
    // own when larger: the runtime's GPU channel lives in that session. 0-64;
    // 0 leaves the game's. Read at boot.
    std::uint8_t nv_memory_mb{};
    static constexpr std::uint32_t max_nv_memory_mb = 64;
};

struct Profile {
    std::array<char, name_capacity> name{};
    std::uint8_t name_size{};
    std::uint64_t title_id{};
    bool supported{};
    std::array<BuildEntry, max_builds> builds{};
    std::uint8_t build_count{};
    Presentation presentation{};
    // [lsfg] and [upscale]: the title's settings, which seed the control block
    // the overlay then changes. A title without a profile is not enabled.
    protocol::ControlBlock settings{};
    bool has_settings{};

    [[nodiscard]] std::string_view name_view() const noexcept {
        return {name.data(), name_size};
    }

    [[nodiscard]] const BuildEntry* find_build(std::uint64_t build_id) const noexcept;
};

enum class Targeting : std::uint8_t {
    strict = 0,
    permissive = 1,
};

// Writes the [lsfg] and [upscale] sections for settings, as the overlay saves them.
[[nodiscard]] std::size_t write_settings(const protocol::ControlBlock& settings, char* out, std::size_t capacity) noexcept;

// A profile file with its [lsfg] and [upscale] sections replaced by
// settings, the rest ([title], [builds], [presentation], comments) kept as
// they were. existing may be empty: then a [title] for title_id is written.
// Returns the size written, or capacity when it did not fit.
[[nodiscard]] std::size_t merge_settings(std::string_view existing, std::uint64_t title_id,
    const protocol::ControlBlock& settings, char* out, std::size_t capacity) noexcept;

// A profile file with reserve_mb and reserve_when set in [presentation] (the
// section made if there is none), the rest kept as it was: reserve_mb taken
// from the running game, or set aside before it starts (reserve_when's
// default, not written). Both keys go for 0. existing may be empty: then a
// [title] for title_id is written. Returns the size written, or capacity when
// it did not fit.
[[nodiscard]] std::size_t with_reserve(std::string_view existing, std::uint64_t title_id, std::uint32_t reserve_mb,
    bool while_running, char* out, std::size_t capacity) noexcept;

// Ignore unknown values, but fail on a bad known value.
[[nodiscard]] ErrorCode parse(std::string_view text, Profile& out) noexcept;

[[nodiscard]] ErrorCode check(
    const Profile& profile,
    std::uint64_t title_id,
    std::uint64_t build_id,
    Targeting targeting) noexcept;

[[nodiscard]] bool path_for(
    std::string_view root,
    std::uint64_t title_id,
    std::array<char, 128>& out) noexcept;

void format_id(std::uint64_t value, std::array<char, 17>& out) noexcept;

} // namespace lsfg::profile
