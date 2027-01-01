// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The antialiasing's memory and groups (antialias_plan.hpp): what one pass
// writes down for the next stays inside the memory it was given, apart from
// each other, and every pixel is in some group.

#include "framegen/antialias_plan.hpp"
#include "framegen/smaa_area.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace {

namespace aa = lsfg::plugin::framegen::aa;

int g_failures = 0;

void require(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

struct Range {
    std::uint64_t from{};
    std::uint64_t to{};
};
[[nodiscard]] bool inside(const Range& what, const aa::Scratch& in) {
    return what.from >= in.address && what.to <= in.address + in.bytes;
}
[[nodiscard]] bool apart(const Range& a, const Range& b) {
    return a.from == a.to || b.from == b.to || a.to <= b.from || b.to <= a.from;
}

constexpr std::array<std::pair<std::uint32_t, std::uint32_t>, 9> sizes{{{1920, 1080}, {1600, 900}, {1280, 720},
    {960, 540}, {640, 360}, {1, 1}, {33, 31}, {1919, 1079}, {1121, 640}}};

void test_places() {
    constexpr std::uint64_t here = 0x5'0000'0000ULL;
    constexpr std::uint64_t there = 0x6'0000'0000ULL;
    for (const aa::Kind kind : {aa::Kind::fxaa, aa::Kind::smaa}) {
        for (const auto& [width, height] : sizes) {
            const std::string name = (kind == aa::Kind::smaa ? "SMAA " : "FXAA ") + std::to_string(width) + "x" + std::to_string(height);
            const std::size_t own = aa::own_bytes(kind, width, height);
            require(aa::place(kind, width, height, {here, own}, {}).fits, name + ": a block of its own is enough");
            require(aa::place(kind, width, height, {}, {here, own}).fits, name + ": as the second one too");
            require(!aa::place(kind, width, height, {}, {}).fits, name + ": no memory, no place");
            require(!aa::place(kind, width, height, {here, aa::marks_bytes(kind, width, height)}, {}).fits,
                name + ": the marks alone are not enough");
            bool good = true;
            bool any = false;
            for (std::size_t first = 0; first <= 12; ++first) {
                for (std::size_t second = 0; second <= 12; ++second) {
                    const aa::Scratch a{here, own * first / 8U / aa::alignment * aa::alignment};
                    const aa::Scratch b{there, own * second / 8U / aa::alignment * aa::alignment};
                    const aa::Places at = aa::place(kind, width, height, a, b);
                    if (!at.fits) {
                        // One piece that takes both is always taken.
                        good = good && a.bytes < own && b.bytes < own;
                        continue;
                    }
                    any = true;
                    const std::uint64_t entry = aa::entry_bytes(kind);
                    const Range marks{at.marks, at.marks + aa::marks_bytes(kind, width, height)};
                    const Range list{at.list, at.list + at.room * entry};
                    const Range more{at.more, at.more + at.more_room * entry};
                    for (const Range& each : {marks, list, more}) {
                        good = good && (each.from == each.to || inside(each, a) || inside(each, b));
                        good = good && each.from % aa::alignment == 0;
                    }
                    good = good && apart(marks, list) && apart(marks, more) && apart(list, more);
                    good = good && std::size_t{at.room} + at.more_room >= aa::list_pixels(kind, width, height);
                    good = good && at.room != 0;
                }
            }
            require(good, name + ": its marks and list inside the memory given, apart");
            require(any, name + ": some of them fit");
        }
    }
    // The window-sized image a slot has while nothing is in it does for both.
    for (const aa::Kind kind : {aa::Kind::fxaa, aa::Kind::smaa}) {
        for (const auto& [width, height] : sizes) {
            if (width >= 640) {
                require(aa::own_bytes(kind, width, height) <= std::size_t{width} * height * 4U, "less than the picture itself");
            }
        }
    }
}

void test_groups() {
    for (const auto& [width, height] : sizes) {
        for (const aa::Kind kind : {aa::Kind::fxaa, aa::Kind::smaa}) {
            for (std::uint32_t pass = 0; pass < aa::passes(kind); ++pass) {
                const aa::Groups groups = aa::groups(kind, pass, width, height);
                if (kind == aa::Kind::smaa && pass == 2) {
                    require(groups.x * 32U >= aa::late_pixels && groups.y == 1, "the whole list");
                    continue;
                }
                require(groups.x * aa::tile >= width && groups.y * aa::tile >= height, "every pixel in a group");
                // SMAA's edges go on into the tiles around the picture, which the next pass reads.
                const bool edges = kind == aa::Kind::smaa && pass == 0;
                require(groups.x == aa::tiles(width) + (edges ? 1U : 0U) && groups.y == aa::tiles(height) + (edges ? 2U : 0U),
                    "and no group more than needed");
            }
        }
    }
    require(aa::passes(aa::Kind::off) == 0 && aa::passes(aa::Kind::fxaa) == 2 && aa::passes(aa::Kind::smaa) == 3, "passes");
}

void test_params() {
    const aa::Places at{0, 0, 0, 16384, 77, true};
    const aa::Params rgb = aa::params(1920, 1080, at, false, 1920, 1080);
    const aa::Params bgr = aa::params(1920, 1080, at, true, 1920, 1080);
    require(rgb.size[0] == 1920 && rgb.size[1] == 1080 && rgb.across == 61 && rgb.room == 16384 && rgb.more == 77, "sizes");
    require(rgb.luma[0] == bgr.luma[2] && rgb.luma[2] == bgr.luma[0] && rgb.luma[1] == bgr.luma[1], "red and blue change places");
    require(rgb.luma[1] > rgb.luma[0] && rgb.luma[0] > rgb.luma[2], "green weighs the most, blue the least");
    const float all = rgb.luma[0] + rgb.luma[1] + rgb.luma[2];
    require(all > 65534.0F && all < 65536.0F, "white is 65535");
}

} // namespace

int main() {
    test_places();
    test_groups();
    test_params();
    static_assert(aa::area_table.size() == 160U * 80U * 2U);
    if (g_failures == 0) {
        std::printf("antialias tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
