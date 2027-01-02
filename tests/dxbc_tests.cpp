// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The converter of a Lossless.dll that holds DXBC alone. Every shader here is
// made up, with the interfaces LSFG's have and nothing of theirs inside.

#include <lsfg/common/dxbc.hpp>
#include <lsfg/common/pe_resources.hpp>
#include <lsfg/common/shader_set.hpp>
#include <lsfg/common/spirv_module.hpp>
#include <lsfg/common/translate.hpp>

#include "pe_fixture.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {

using lsfg::dxbc::Form;
using Words = std::vector<std::uint32_t>;

void require(const bool condition, const char* const message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

// Textures, samplers, images written, and the workgroup's sides.
struct Interface {
    std::uint32_t textures, samplers, images, x, y;
};
constexpr std::array<Interface, 48> interfaces{{
    {1, 1, 7, 32, 32}, {5, 2, 1, 16, 16}, {9, 2, 3, 8, 8}, {10, 2, 2, 8, 8}, {3, 1, 4, 8, 8}, {4, 1, 4, 8, 8},
    {4, 1, 4, 8, 8}, {6, 2, 1, 8, 8}, {3, 1, 4, 8, 8}, {4, 1, 4, 8, 8}, {4, 1, 4, 8, 8}, {6, 2, 1, 8, 8},
    {1, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 4, 8, 8}, {4, 1, 4, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8},
    {2, 1, 2, 8, 8}, {3, 2, 1, 8, 8}, {12, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8},
    {2, 1, 6, 32, 32}, {5, 2, 3, 8, 8}, {6, 2, 1, 8, 8}, {3, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8},
    {4, 2, 1, 8, 8}, {3, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {4, 2, 1, 8, 8}, {1, 1, 1, 8, 8},
    {1, 1, 1, 8, 8}, {1, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {1, 1, 1, 8, 8}, {1, 1, 1, 8, 8}, {1, 1, 1, 8, 8},
    {2, 2, 1, 8, 8}, {6, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 2, 8, 8}, {2, 1, 6, 32, 32},
}};

// A cs_5_0 shader, token by token: every texture sampled at the pixel's
// number and added up, doubled where a constant says so, the sum stored in
// every image.
std::vector<std::uint8_t> shader(const Interface& of) {
    Words code{0x00050050U, 0U};
    const auto add = [&code](const std::initializer_list<std::uint32_t> words) { code.insert(code.end(), words); };
    add({0x0100086AU});                                  // dcl_globalFlags
    add({0x04000059U, 0x00208E46U, 0U, 2U});             // dcl_constantbuffer cb0[2]
    for (std::uint32_t index = 0; index < of.samplers; ++index) {
        add({0x0300005AU, 0x00106000U, index});          // dcl_sampler
    }
    for (std::uint32_t index = 0; index < of.textures; ++index) {
        add({0x04001858U, 0x00107000U, index, 0x5555U}); // dcl_resource_texture2d
    }
    for (std::uint32_t index = 0; index < of.images; ++index) {
        add({0x0400189CU, 0x0011E000U, index, 0x5555U}); // dcl_uav_typed_texture2d
    }
    add({0x0200005FU, 0x00020032U});                     // dcl_input vThreadID.xy
    add({0x02000068U, 3U});                              // dcl_temps
    add({0x0400009BU, of.x, of.y, 1U});                  // dcl_thread_group
    add({0x04000056U, 0x00100032U, 0U, 0x00020046U});    // utof r0.xy, vThreadID.xyxx
    add({0x08000036U, 0x001000F2U, 1U, 0x00004002U, 0U, 0U, 0U, 0U}); // mov r1, 0
    for (std::uint32_t index = 0; index < of.textures; ++index) {
        // sample_l r2, r0.xyxx, t[index], s[...], 0
        add({0x0B000048U, 0x001000F2U, 2U, 0x00100046U, 0U, 0x00107E46U, index, 0x00106000U, index % of.samplers,
            0x00004001U, 0U});
        add({0x07000000U, 0x001000F2U, 1U, 0x00100E46U, 1U, 0x00100E46U, 2U}); // add r1, r1, r2
    }
    add({0x0404001FU, 0x0020800AU, 0U, 0U});             // if_nz cb0[0].x
    add({0x07000000U, 0x001000F2U, 1U, 0x00100E46U, 1U, 0x00100E46U, 1U}); // add r1, r1, r1
    add({0x01000015U});                                  // endif
    for (std::uint32_t index = 0; index < of.images; ++index) {
        // store_uav_typed u[index], vThreadID.xyyy, r1
        add({0x060000A4U, 0x0011E0F2U, index, 0x00020546U, 0x00100E46U, 1U});
    }
    add({0x0100003EU});                                  // ret
    code[1] = static_cast<std::uint32_t>(code.size());

    Words file{0x43425844U, 0U, 0U, 0U, 0U, 1U, 0U, 1U, 36U, 0x58454853U, static_cast<std::uint32_t>(code.size() * 4U)};
    file.insert(file.end(), code.begin(), code.end());
    file[6] = static_cast<std::uint32_t>(file.size() * 4U);
    std::vector<std::uint8_t> bytes(file.size() * 4U);
    std::memcpy(bytes.data(), file.data(), bytes.size());
    return bytes;
}

std::vector<std::uint8_t> dll(const std::uint32_t first) {
    std::vector<lsfg::test::ResourceInput> resources;
    resources.push_back({.id = first - 2U, .data = {1, 2, 3, 4}});
    for (std::uint32_t index = 0; index < interfaces.size(); ++index) {
        resources.push_back({.id = first + index, .data = shader(interfaces[index])});
    }
    return lsfg::test::build_pe(resources);
}

const lsfg::pe::Resource* find(const lsfg::pe::ResourceTable& table, const std::uint32_t id) {
    for (const lsfg::pe::Resource& resource : table.resources) {
        if (resource.id == id) {
            return &resource;
        }
    }
    return nullptr;
}

// Wherever its ids start, each shader keeps its place and its interface on
// its way to the GLSL the console's compiler gets.
void test_converts(const std::uint32_t first) {
    const std::vector<std::uint8_t> image = dll(first);
    std::vector<std::uint8_t> out;
    std::string why;
    require(lsfg::dxbc::with_spirv(image, out, why) == Form::converted, "a DLL with DXBC alone is converted");

    lsfg::pe::ResourceTable table;
    require(lsfg::succeeded(lsfg::pe::enumerate_resources(out, table)), "what comes out is a DLL");
    lsfg::shaders::ShaderSet set;
    require(lsfg::succeeded(lsfg::shaders::identify(out, table.resources, set)), "with the two blocks looked for");
    for (std::uint32_t index = 0; index < interfaces.size(); ++index) {
        const std::uint32_t id = lsfg::shaders::resource_id_for(set, lsfg::shaders::Precision::high, index + 1U);
        const lsfg::pe::Resource* const resource = find(table, id);
        require(resource != nullptr, "every shader is there");
        lsfg::translate::Module module;
        require(lsfg::succeeded(lsfg::translate::to_glsl(lsfg::pe::resource_data(out, *resource), {}, module)),
            "and translates");
        const Interface& of = interfaces[index];
        require(module.local_size_x == of.x && module.local_size_y == of.y && module.local_size_z == 1U,
            "its workgroup is its own");
        require(module.texture_count == of.textures, "so are its textures");
        require(module.storage_image_count == of.images, "its images");
        require(module.uniform_buffer_count == 1U, "and its constants");
    }
    for (const bool performance : {false, true}) {
        std::vector<lsfg::shaders::ModuleRequest> requests;
        require(lsfg::succeeded(
                    lsfg::shaders::required_modules(set, lsfg::shaders::Precision::high, performance, requests)),
            "both networks find their shaders");
        for (const lsfg::shaders::ModuleRequest& request : requests) {
            require(request.block_index != 0 && find(table, request.resource_id) != nullptr, "all of them converted");
        }
    }
}

void test_leaves_spirv_alone() {
    std::vector<lsfg::test::ResourceInput> resources{{.id = 255, .data = shader(interfaces[0])},
        {.id = 303, .data = {0x03, 0x02, 0x23, 0x07, 0, 0, 1, 0}}};
    std::vector<std::uint8_t> out{1};
    std::string why;
    require(lsfg::dxbc::with_spirv(lsfg::test::build_pe(resources), out, why) == Form::has_spirv && out.empty(),
        "a DLL that holds SPIR-V is read as it is");
}

void test_refuses_others() {
    std::vector<std::uint8_t> out;
    std::string why;
    require(lsfg::dxbc::with_spirv({}, out, why) == Form::none, "nothing is no DLL");
    const std::vector<std::uint8_t> text(5000, std::uint8_t{'x'});
    require(lsfg::dxbc::with_spirv(text, out, why) == Form::none && !why.empty(), "nor is a file of another kind");
    std::vector<lsfg::test::ResourceInput> resources;
    for (std::uint32_t index = 0; index + 1U < interfaces.size(); ++index) {
        resources.push_back({.id = 255U + index, .data = shader(interfaces[index])});
    }
    require(lsfg::dxbc::with_spirv(lsfg::test::build_pe(resources), out, why) == Form::none && out.empty(),
        "one shader short is another program's DLL");
}

// Cut short or with a byte of it wrong it is refused, or converts to
// something the next step reads or refuses, and nothing is read out of place.
void test_survives_damage() {
    const std::vector<std::uint8_t> image = dll(255);
    std::vector<std::uint8_t> out;
    std::string why;
    for (std::size_t size = 0; size < image.size(); size += size < 6000U ? 37U : 1009U) {
        // A copy of that size and no more: past its end is not its memory.
        const std::vector<std::uint8_t> cut(image.begin(), image.begin() + static_cast<std::ptrdiff_t>(size));
        require(lsfg::dxbc::with_spirv(cut, out, why) == Form::none, "a DLL cut short is refused");
    }
    std::mt19937 random(20270101U);
    std::uint32_t converted = 0;
    for (std::uint32_t turn = 0; turn < 300U; ++turn) {
        std::vector<std::uint8_t> wrong = image;
        for (std::uint32_t count = 1U + turn % 3U; count > 0; --count) {
            wrong[random() % wrong.size()] = static_cast<std::uint8_t>(random());
        }
        if (lsfg::dxbc::with_spirv(wrong, out, why) != Form::converted) {
            continue;
        }
        ++converted;
        lsfg::pe::ResourceTable table;
        require(lsfg::succeeded(lsfg::pe::enumerate_resources(out, table)), "what comes out is always a DLL");
        for (const lsfg::pe::Resource& resource : table.resources) {
            lsfg::spirv::Inventory inventory;
            static_cast<void>(lsfg::spirv::inspect_bytes(lsfg::pe::resource_data(out, resource), inventory));
        }
    }
    require(converted > 20U, "and some of the damage goes unseen");
}

} // namespace

int main() {
    test_converts(255);
    test_converts(1400);
    test_leaves_spirv_alone();
    test_refuses_others();
    test_survives_damage();
    std::cout << "All DXBC checks passed\n";
    return EXIT_SUCCESS;
}
