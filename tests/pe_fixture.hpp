// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com), leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <lsfg/common/pe_resources.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lsfg::test {

// A minimal PE32+ image with one section holding a resource tree of RCDATA
// entries, each in its own language directory.
struct ResourceInput {
    std::uint32_t id{};
    std::vector<std::uint8_t> data;
};

inline void put_u16(std::vector<std::uint8_t>& bytes, const std::size_t offset, const std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xffU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xffU);
}

inline void put_u32(std::vector<std::uint8_t>& bytes, const std::size_t offset, const std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xffU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xffU);
    bytes[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xffU);
    bytes[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xffU);
}

inline constexpr std::size_t pe_offset = 0x80;
inline constexpr std::size_t optional_offset = pe_offset + 24U;
inline constexpr std::uint16_t optional_size = 240;
inline constexpr std::size_t sections_offset = optional_offset + optional_size;
inline constexpr std::size_t section_data_offset = 0x400;
inline constexpr std::uint32_t section_rva = 0x1000;

inline std::vector<std::uint8_t> build_pe(const std::vector<ResourceInput>& resources) {
    const std::size_t count = resources.size();

    const std::size_t root_dir = 0;
    const std::size_t type_dir = root_dir + 16U + 8U;
    const std::size_t lang_dirs = type_dir + 16U + (8U * count);
    const std::size_t data_entries = lang_dirs + (count * 24U);
    std::size_t payloads = data_entries + (count * 16U);
    payloads = (payloads + 3U) & ~std::size_t{3U};

    std::size_t section_size = payloads;
    for (const ResourceInput& resource : resources) {
        section_size += (resource.data.size() + 3U) & ~std::size_t{3U};
    }

    std::vector<std::uint8_t> image(section_data_offset + section_size, 0);

    put_u16(image, 0, 0x5a4d);
    put_u32(image, 0x3c, pe_offset);
    put_u32(image, pe_offset, 0x0000'4550);
    put_u16(image, pe_offset + 6U, 1);              // section count
    put_u16(image, pe_offset + 20U, optional_size); // optional header size
    put_u16(image, optional_offset, 0x020b);        // PE32+
    put_u32(image, optional_offset + 108U, 16);     // data directory count
    put_u32(image, optional_offset + 112U + 16U, section_rva);
    put_u32(image, optional_offset + 112U + 20U, static_cast<std::uint32_t>(section_size));

    put_u32(image, sections_offset + 8U, static_cast<std::uint32_t>(section_size)); // virtual size
    put_u32(image, sections_offset + 12U, section_rva);
    put_u32(image, sections_offset + 16U, static_cast<std::uint32_t>(section_size)); // raw size
    put_u32(image, sections_offset + 20U, section_data_offset);

    const auto at = [](const std::size_t relative) { return section_data_offset + relative; };

    put_u16(image, at(root_dir) + 14U, 1); // one id entry
    put_u32(image, at(root_dir) + 16U, lsfg::pe::resource_type_rcdata);
    put_u32(image, at(root_dir) + 20U, static_cast<std::uint32_t>(type_dir) | 0x8000'0000U);

    put_u16(image, at(type_dir) + 14U, static_cast<std::uint16_t>(count));

    std::size_t payload = payloads;
    for (std::size_t index = 0; index < count; ++index) {
        const std::size_t lang_dir = lang_dirs + (index * 24U);
        const std::size_t data_entry = data_entries + (index * 16U);

        put_u32(image, at(type_dir) + 16U + (index * 8U), resources[index].id);
        put_u32(
            image,
            at(type_dir) + 20U + (index * 8U),
            static_cast<std::uint32_t>(lang_dir) | 0x8000'0000U);

        put_u16(image, at(lang_dir) + 14U, 1);
        put_u32(image, at(lang_dir) + 16U, 1033);
        put_u32(image, at(lang_dir) + 20U, static_cast<std::uint32_t>(data_entry));

        put_u32(image, at(data_entry), section_rva + static_cast<std::uint32_t>(payload));
        put_u32(image, at(data_entry) + 4U, static_cast<std::uint32_t>(resources[index].data.size()));

        for (std::size_t byte = 0; byte < resources[index].data.size(); ++byte) {
            image[at(payload) + byte] = resources[index].data[byte];
        }
        payload += (resources[index].data.size() + 3U) & ~std::size_t{3U};
    }

    return image;
}

} // namespace lsfg::test
