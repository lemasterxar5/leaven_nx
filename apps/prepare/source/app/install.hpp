// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Puts a release's package on the card: everything is unpacked and written
// beside its place first, and only then takes it, so that a broken download
// or a full card changes nothing.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace leaven::app {

namespace places {
inline constexpr const char* plugin = "SaltySD/plugins/leaven_nx.elf";
// The same file with the plugin off: SaltyNX loads only what ends in .elf.
inline constexpr const char* plugin_off = "SaltySD/plugins/leaven_nx.off";
inline constexpr const char* overlay = "switch/.overlays/leaven_nx.ovl";
inline constexpr const char* app = "switch/leaven_nx/prepare.nro";
// SaltyNX writes down all it does while this is there, and every game waits
// for it when it starts.
inline constexpr const char* log_flag = "SaltySD/flags/log.flag";
// There to turn off what is on without them.
inline constexpr const char* no_safe_start = "SaltySD/plugins/leaven_nx/no_safe_start.flag";
inline constexpr const char* no_update_check = "switch/leaven_nx/no_update_check.flag";
inline constexpr const char* saltynx = "atmosphere/contents/0000000000534C56/exefs.nsp";
} // namespace places

struct Installed {
    bool done{};
    std::string problem;     // why not, in words for the player
    bool other_saltynx{};    // the package's SaltyNX is another, and was left out
    bool saltynx_changed{};  // the console has to be restarted
    unsigned written{};
};

// root: the card's, with its last slash ("sdmc:/").
[[nodiscard]] Installed install(std::span<const std::uint8_t> zip, const std::string& root, bool saltynx_too);

[[nodiscard]] bool file_exists(const std::string& path);
// Empty when it cannot be read; found says whether it was there.
[[nodiscard]] std::vector<std::uint8_t> read_file(const std::string& path, bool* found = nullptr);
[[nodiscard]] bool write_file(const std::string& path, std::span<const std::uint8_t> bytes);
// The folders a path goes through, made when they are missing.
void make_folders(const std::string& root, const std::string& path);

} // namespace leaven::app
