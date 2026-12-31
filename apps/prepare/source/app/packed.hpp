// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What comes compressed: a release's zip, a game's name and its icon.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace leaven::app {

struct Packed {
    std::string path;
    std::uint32_t method{};
    std::uint32_t crc{};
    std::uint32_t packed{};
    std::uint32_t size{};
    std::uint32_t offset{};
};

// The files of a zip, in its order; empty when it is not a whole one.
[[nodiscard]] std::optional<std::vector<Packed>> read_zip(std::span<const std::uint8_t> zip);
// A file's bytes, checked against its CRC.
[[nodiscard]] bool unpack(std::span<const std::uint8_t> zip, const Packed& file, std::vector<std::uint8_t>& out);

// Deflate with no header, into exactly size bytes or fewer.
[[nodiscard]] bool inflate(std::span<const std::uint8_t> packed, std::size_t size, std::vector<std::uint8_t>& out);

// A JPEG as side x side RGBA8 pixels; empty when it cannot be read.
[[nodiscard]] std::vector<std::uint8_t> read_icon(std::span<const std::uint8_t> jpeg, int side);

} // namespace leaven::app
