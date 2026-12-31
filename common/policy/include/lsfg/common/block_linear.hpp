// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

// Where Tegra X1's block-linear images keep a byte: GOBs of 64 bytes by 8
// rows, stacked block_gobs high into blocks, the blocks in row order.
namespace lsfg::block_linear {

inline constexpr std::uint32_t gob_width = 64;
inline constexpr std::uint32_t gob_height = 8;
inline constexpr std::uint32_t gob_bytes = 512;

// The bytes of an image of row_bytes by rows.
[[nodiscard]] constexpr std::size_t size(const std::uint32_t row_bytes, const std::uint32_t rows,
    const std::uint32_t block_gobs) noexcept {
    const std::size_t across = (row_bytes + gob_width - 1U) / gob_width;
    const std::uint32_t block_rows = gob_height * block_gobs;
    return across * ((rows + block_rows - 1U) / block_rows) * block_gobs * gob_bytes;
}

// The height of the blocks deko3d gives an image of rows when none is asked
// for: up to 16 GOBs, by one and a half times its rows, and one GOB for the
// images of 8 rows and less, as the plugin asks.
[[nodiscard]] constexpr std::uint32_t usual_gobs(const std::uint32_t rows) noexcept {
    if (rows <= gob_height) {
        return 1;
    }
    const std::uint32_t gobs = (rows + rows / 2U + gob_height - 1U) / gob_height;
    return gobs >= 16U ? 16U : gobs >= 8U ? 8U : gobs >= 4U ? 4U : gobs >= 2U ? 2U : 1U;
}

// The height of the blocks that wastes the fewest rows under an image, 4 GOBs
// at the least and the tallest of those that waste as few: 540 rows take 544
// in blocks of 4 GOBs and 640 in blocks of 16.
[[nodiscard]] constexpr std::uint32_t tightest_gobs(const std::uint32_t rows) noexcept {
    const auto padded = [rows](const std::uint32_t gobs) noexcept {
        const std::uint32_t block_rows = gob_height * gobs;
        return (rows + block_rows - 1U) / block_rows * block_rows;
    };
    std::uint32_t best = usual_gobs(rows);
    for (std::uint32_t gobs = best / 2U; gobs >= 4U; gobs /= 2U) {
        best = padded(gobs) < padded(best) ? gobs : best;
    }
    return best;
}

// Byte x of row y.
[[nodiscard]] constexpr std::size_t offset(const std::uint32_t x, const std::uint32_t y, const std::uint32_t row_bytes,
    const std::uint32_t block_gobs) noexcept {
    const std::size_t across = (row_bytes + gob_width - 1U) / gob_width;
    const std::uint32_t gob_row = y / gob_height;
    const std::size_t block = (gob_row / block_gobs) * across + x / gob_width;
    const std::size_t gob = block * block_gobs + gob_row % block_gobs;
    return gob * gob_bytes + ((x & 0x20U) << 3U) + ((y & 6U) << 5U) + ((x & 0x10U) << 1U) + ((y & 1U) << 4U) + (x & 0xFU);
}

} // namespace lsfg::block_linear
