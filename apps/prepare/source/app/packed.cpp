// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "packed.hpp"

#include <lsfg/common/cache_format.hpp>

#include <algorithm>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_SUPPORT_ZLIB
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 4096
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace leaven::app {
namespace {

using Bytes = std::span<const std::uint8_t>;

[[nodiscard]] std::uint32_t two(const Bytes data, const std::size_t at) noexcept {
    return std::uint32_t{data[at]} | std::uint32_t{data[at + 1U]} << 8U;
}
[[nodiscard]] std::uint32_t four(const Bytes data, const std::size_t at) noexcept {
    return two(data, at) | two(data, at + 2U) << 16U;
}

constexpr std::uint32_t end_mark = 0x0605'4B50U;
constexpr std::uint32_t entry_mark = 0x0201'4B50U;
constexpr std::uint32_t file_mark = 0x0403'4B50U;
constexpr std::size_t end_size = 22;
constexpr std::size_t entry_size = 46;
constexpr std::size_t file_size = 30;
// Far more than a package has: a broken one asks for no more memory than this.
constexpr std::uint32_t largest = 64U << 20U;

} // namespace

std::optional<std::vector<Packed>> read_zip(const Bytes zip) {
    if (zip.size() < end_size) {
        return std::nullopt;
    }
    // The list's place is at the end, before a comment of up to 64 KiB.
    std::size_t end = zip.size() - end_size;
    const std::size_t last = end > 0xFFFFU ? end - 0xFFFFU : 0U;
    while (four(zip, end) != end_mark) {
        if (end == last) {
            return std::nullopt;
        }
        --end;
    }
    const std::uint32_t count = two(zip, end + 10U);
    std::size_t at = four(zip, end + 16U);
    std::vector<Packed> files;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (at > end || end - at < entry_size || four(zip, at) != entry_mark) {
            return std::nullopt;
        }
        Packed file;
        file.method = two(zip, at + 10U);
        file.crc = four(zip, at + 16U);
        file.packed = four(zip, at + 20U);
        file.size = four(zip, at + 24U);
        file.offset = four(zip, at + 42U);
        const std::size_t name = two(zip, at + 28U);
        const std::size_t whole = entry_size + name + two(zip, at + 30U) + two(zip, at + 32U);
        const bool locked = (two(zip, at + 8U) & 1U) != 0;
        if (end - at < whole || locked || file.size > largest) {
            return std::nullopt;
        }
        file.path.assign(reinterpret_cast<const char*>(zip.data()) + at + entry_size, name);
        files.push_back(std::move(file));
        at += whole;
    }
    return files;
}

bool unpack(const Bytes zip, const Packed& file, std::vector<std::uint8_t>& out) {
    if (file.offset > zip.size() || zip.size() - file.offset < file_size || four(zip, file.offset) != file_mark) {
        return false;
    }
    const std::size_t start = std::size_t{file.offset} + file_size + two(zip, file.offset + 26U) + two(zip, file.offset + 28U);
    if (start > zip.size() || zip.size() - start < file.packed) {
        return false;
    }
    const Bytes data = zip.subspan(start, file.packed);
    if (file.method == 0) {
        out.assign(data.begin(), data.end());
    } else if (file.method != 8 || !inflate(data, file.size, out)) {
        return false;
    }
    return out.size() == file.size && lsfg::cache::crc32(out) == file.crc;
}

bool inflate(const Bytes packed, const std::size_t size, std::vector<std::uint8_t>& out) {
    // One byte at least: an empty file has a stream of its own too.
    out.resize(std::max<std::size_t>(size, 1U));
    const int made = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(out.data()), static_cast<int>(out.size()),
        reinterpret_cast<const char*>(packed.data()), static_cast<int>(packed.size()));
    if (made < 0) {
        out.clear();
        return false;
    }
    out.resize(std::min<std::size_t>(static_cast<std::size_t>(made), size));
    return true;
}

std::vector<std::uint8_t> read_icon(const Bytes jpeg, const int side) {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* const pixels
        = stbi_load_from_memory(jpeg.data(), static_cast<int>(jpeg.size()), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        return {};
    }
    const auto edge = static_cast<std::size_t>(side);
    std::vector<std::uint8_t> out(edge * edge * 4U);
    // The mean of what each pixel covers.
    for (std::size_t y = 0; y < edge; ++y) {
        const std::size_t top = y * static_cast<std::size_t>(height) / edge;
        const std::size_t bottom = std::max(top + 1U, (y + 1U) * static_cast<std::size_t>(height) / edge);
        for (std::size_t x = 0; x < edge; ++x) {
            const std::size_t left = x * static_cast<std::size_t>(width) / edge;
            const std::size_t right = std::max(left + 1U, (x + 1U) * static_cast<std::size_t>(width) / edge);
            for (std::size_t channel = 0; channel < 4U; ++channel) {
                std::uint32_t sum = 0;
                for (std::size_t row = top; row < bottom; ++row) {
                    for (std::size_t column = left; column < right; ++column) {
                        sum += pixels[(row * static_cast<std::size_t>(width) + column) * 4U + channel];
                    }
                }
                const auto covered = static_cast<std::uint32_t>((bottom - top) * (right - left));
                out[(y * edge + x) * 4U + channel] = static_cast<std::uint8_t>((sum + covered / 2U) / covered);
            }
        }
    }
    stbi_image_free(pixels);
    return out;
}

} // namespace leaven::app
