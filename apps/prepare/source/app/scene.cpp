// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene.hpp"

#include <algorithm>
#include <numbers>
#include <string_view>

namespace leaven::app::scene {
namespace {

constexpr float pi = std::numbers::pi_v<float>;

// The stretch of street that repeats, and the lamps in it (shaders/
// scene.frag lights the road with the same numbers).
constexpr float stretch = 160.0F;
constexpr float lamp_every = 20.0F;
constexpr float lamp_x = 5.3F;
constexpr float lamp_y = 6.0F;
// Metres a second. A sign crosses the picture in two: easy to follow with the
// eyes, and far enough from one 30 fps frame to the next to see it jump.
constexpr double speed = 11.0;

// shaders/scene.frag draws each one's pattern.
enum Material : int { plain, paint, glass, light, road, building, sky };

struct Colour {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
};

constexpr Colour black{0x0C, 0x0D, 0x10};
constexpr Colour metal{0x3A, 0x3E, 0x46};
constexpr Colour chrome{0x9A, 0xA2, 0xAE};
constexpr Colour body{0x4C, 0x55, 0x63};
constexpr Colour white{0xF2, 0xF5, 0xFA};
constexpr Colour lamp_light{0xFF, 0xE2, 0xBC};
constexpr Colour tail_red{0xFF, 0x2A, 0x2A};
constexpr Colour ice{0x7C, 0xC4, 0xFF};
constexpr Colour rose{0xFF, 0x5C, 0x8A};
constexpr Colour mint{0x6C, 0xF0, 0xC8};

// The same numbers every time: the street is always the same one.
class Dice {
public:
    [[nodiscard]] float next(const float low, const float high) noexcept {
        state_ = state_ * 1664525U + 1013904223U;
        return low + (high - low) * static_cast<float>(state_ >> 8U) / 16777216.0F;
    }

private:
    std::uint32_t state_{20261230U};
};

class Builder {
public:
    explicit Builder(Mesh& mesh) noexcept : mesh_(mesh) {}

    [[nodiscard]] std::uint32_t here() const noexcept {
        return static_cast<std::uint32_t>(mesh_.vertices.size());
    }

    void vertex(const Vec3 p, const Vec3 n, const float u, const float v, const Material material, const Colour c) {
        mesh_.vertices.push_back(
            {{p.x, p.y, p.z}, {n.x, n.y, n.z}, {u, v}, static_cast<float>(material), {c.r, c.g, c.b, 255}});
    }

    void quad(const std::array<Vec3, 4>& p, const std::array<Vec3, 4>& normals, const float width, const float height,
        const Material material, const Colour colour) {
        constexpr std::array<std::size_t, 6> order{0, 1, 2, 0, 2, 3};
        const std::array<std::array<float, 2>, 4> uv{{{0, 0}, {width, 0}, {width, height}, {0, height}}};
        for (const std::size_t corner : order) {
            vertex(p[corner], normals[corner], uv[corner][0], uv[corner][1], material, colour);
        }
    }

    // A box by its middle and its half sides.
    void box(const Vec3 centre, const Vec3 half, const Material material, const Colour colour) {
        const auto side = [&](const Vec3 out, const Vec3 a, const Vec3 b, const float w, const float h) {
            const Vec3 c = centre + out;
            const Vec3 n = normalize(out);
            quad({c - a - b, c + a - b, c + a + b, c - a + b}, {n, n, n, n}, w * 2.0F, h * 2.0F, material, colour);
        };
        const Vec3 x{half.x, 0, 0};
        const Vec3 y{0, half.y, 0};
        const Vec3 z{0, 0, half.z};
        side(z, x, y, half.x, half.y);
        side(z * -1.0F, x * -1.0F, y, half.x, half.y);
        side(x, z * -1.0F, y, half.z, half.y);
        side(x * -1.0F, z, y, half.z, half.y);
        side(y, x, z * -1.0F, half.x, half.z);
        side(y * -1.0F, x, z, half.x, half.z);
    }

    // A disc with its rim, seen from the side the car is looked at from and
    // from the other one: what turns fast looks the same at any angle.
    void wheel(const Vec3 centre, const float radius, const float half, const Colour colour, const Material material) {
        constexpr int segments = 28;
        for (int segment = 0; segment < segments; ++segment) {
            const auto point = [&](const int at, const float x) {
                const float angle = 2.0F * pi * static_cast<float>(at) / segments;
                return centre + Vec3{x, std::sin(angle) * radius, std::cos(angle) * radius};
            };
            for (const float x : {-half, half}) {
                const Vec3 n{x < 0 ? -1.0F : 1.0F, 0, 0};
                vertex(centre + Vec3{x, 0, 0}, n, 0, 0, material, colour);
                vertex(point(segment, x), n, 0, 0, material, colour);
                vertex(point(segment + 1, x), n, 0, 0, material, colour);
            }
            const auto out = [&](const int at) { return normalize(point(at, 0) - centre); };
            quad({point(segment, -half), point(segment + 1, -half), point(segment + 1, half), point(segment, half)},
                {out(segment), out(segment + 1), out(segment + 1), out(segment)}, 0, 0, material, colour);
        }
    }

private:
    Mesh& mesh_;
};

// A letter in strokes: from and to, across and up, in parts of its height.
using Stroke = std::array<float, 4>;
struct Letter {
    std::array<Stroke, 4> strokes{};
    std::size_t count{};
    float wide{};
};
[[nodiscard]] constexpr Letter letter(const char which) noexcept {
    switch (which) {
    case 'L':
        return {{{{0, 0, 0, 1}, {0, 0, 0.52F, 0}}}, 2, 0.52F};
    case 'E':
        return {{{{0, 0, 0, 1}, {0, 0, 0.54F, 0}, {0, 0.5F, 0.46F, 0.5F}, {0, 1, 0.54F, 1}}}, 4, 0.54F};
    case 'A':
        return {{{{0, 0, 0.36F, 1}, {0.36F, 1, 0.72F, 0}, {0.13F, 0.34F, 0.59F, 0.34F}}}, 3, 0.72F};
    case 'V':
        return {{{{0, 1, 0.36F, 0}, {0.36F, 0, 0.72F, 1}}}, 2, 0.72F};
    case 'N':
        return {{{{0, 0, 0, 1}, {0, 1, 0.64F, 0}, {0.64F, 0, 0.64F, 1}}}, 3, 0.64F};
    case 'X':
        return {{{{0, 0, 0.64F, 1}, {0, 1, 0.64F, 0}}}, 2, 0.64F};
    default:
        return {};
    }
}
constexpr float between_letters = 0.36F;

[[nodiscard]] constexpr float width_of(const std::string_view text) noexcept {
    float wide = -between_letters;
    for (const char each : text) {
        wide += letter(each).wide + between_letters;
    }
    return wide;
}

// Letters on a wall that faces the camera's side of the street (-x). They
// are read along +z.
void write(Builder& b, const std::string_view text, const Vec3 centre, const float height, const float thick,
    const Material material, const Colour colour) {
    float at = width_of(text) * -0.5F;
    constexpr Vec3 n{-1, 0, 0};
    for (const char each : text) {
        const Letter shape = letter(each);
        for (std::size_t index = 0; index < shape.count; ++index) {
            const Stroke& stroke = shape.strokes[index];
            const Vec3 from = centre + Vec3{0, (stroke[1] - 0.5F) * height, (at + stroke[0]) * height};
            const Vec3 to = centre + Vec3{0, (stroke[3] - 0.5F) * height, (at + stroke[2]) * height};
            const Vec3 along = normalize(to - from);
            const Vec3 side = Vec3{0, along.z, -along.y} * (thick * 0.5F);
            const Vec3 more = along * (thick * 0.5F);
            b.quad({from - more - side, to + more - side, to + more + side, from - more + side}, {n, n, n, n}, 1, 1, material, colour);
        }
        at += shape.wide + between_letters;
    }
}

void street(Builder& b, Dice& dice) {
    // Both pavements, and a low rail on the far one.
    for (const float side : {-1.0F, 1.0F}) {
        b.box({side * 7.6F, 0.07F, stretch * 0.5F}, {1.9F, 0.07F, stretch * 0.5F}, plain, {0x40, 0x44, 0x4C});
    }
    b.box({6.05F, 0.72F, stretch * 0.5F}, {0.05F, 0.10F, stretch * 0.5F}, plain, metal);
    for (float z = 2.0F; z < stretch; z += 4.0F) {
        b.box({6.05F, 0.36F, z}, {0.05F, 0.30F, 0.06F}, plain, metal);
        b.box({5.985F, 0.72F, z}, {0.012F, 0.035F, 0.09F}, light, {0xB0, 0x4A, 0x2A});
    }
    for (float z = lamp_every * 0.5F; z < stretch; z += lamp_every) {
        b.box({6.9F, lamp_y * 0.5F, z}, {0.075F, lamp_y * 0.5F, 0.075F}, plain, metal);
        b.box({6.9F, 0.35F, z}, {0.16F, 0.35F, 0.16F}, plain, metal);
        b.box({6.1F, lamp_y + 0.04F, z}, {0.86F, 0.045F, 0.06F}, plain, metal);
        b.box({lamp_x + 0.1F, lamp_y - 0.03F, z}, {0.42F, 0.035F, 0.13F}, light, lamp_light);
    }

    // Three rows of buildings: the further away, the slower they go by.
    struct Row {
        float x, depth, low, high, narrow, wide, gap;
    };
    constexpr std::array<Row, 5> rows{{
        {11.5F, 8.0F, 7.0F, 15.0F, 9.0F, 17.0F, 3.0F},
        {27.0F, 9.0F, 16.0F, 30.0F, 10.0F, 18.0F, 5.0F},
        {58.0F, 12.0F, 30.0F, 62.0F, 12.0F, 20.0F, 12.0F},
        {-14.0F, 8.0F, 7.0F, 16.0F, 9.0F, 17.0F, 3.0F},
        {-34.0F, 10.0F, 18.0F, 40.0F, 10.0F, 18.0F, 8.0F},
    }};
    for (const Row& row : rows) {
        const float side = row.x < 0 ? -1.0F : 1.0F;
        for (float z = dice.next(0.0F, 2.0F);;) {
            const float width = dice.next(row.narrow, row.wide);
            if (z + width > stretch) {
                break;
            }
            const float height = dice.next(row.low, row.high);
            const auto tone = static_cast<std::uint8_t>(dice.next(1.0F, 254.0F));
            const auto shade = static_cast<std::uint8_t>(dice.next(0.0F, 255.0F));
            // Shops at the foot of some, warm or cold.
            const float kind = dice.next(0.0F, 1.0F);
            const std::uint8_t shop = kind < 0.45F ? 0 : kind < 0.72F ? 128 : 255;
            const Vec3 centre{row.x + side * row.depth * 0.5F, height * 0.5F, z + width * 0.5F};
            // Its colour is what tells its windows from the next one's.
            b.box(centre, {row.depth * 0.5F, height * 0.5F, width * 0.5F}, building, {tone, shade, shop});
            const float pick = dice.next(0.0F, 1.0F);
            if (pick < 0.42F) {
                const Colour neon = pick < 0.16F ? ice : pick < 0.30F ? rose : mint;
                const float front = row.x - side * 0.06F;
                if (pick < 0.22F) {
                    b.box({front, height - 0.35F, z + width * 0.5F}, {0.05F, 0.07F, width * 0.5F}, light, neon);
                } else {
                    b.box({front, height * 0.5F + 1.2F, z + 0.35F}, {0.05F, height * 0.5F - 1.4F, 0.07F}, light, neon);
                }
            }
            z += width + dice.next(0.4F, row.gap);
        }
    }

    // The signs: letters to follow with the eyes.
    const auto sign = [&b](const std::string_view text, const float z, const float y, const float height, const Colour colour) {
        const float wide = width_of(text) * height * 0.5F + height * 0.55F;
        const float high = height * 0.95F;
        b.box({9.9F, y, z}, {0.10F, high, wide}, plain, black);
        for (const float up : {-high, high}) {
            b.box({9.78F, y + up, z}, {0.04F, 0.03F, wide}, light, colour);
        }
        for (const float along : {-wide, wide}) {
            b.box({9.78F, y, z + along}, {0.04F, high, 0.03F}, light, colour);
            b.box({9.95F, (y - high) * 0.5F, z + along * 0.7F}, {0.07F, (y - high) * 0.5F, 0.07F}, plain, metal);
        }
        write(b, text, {9.77F, y, z}, height, height * 0.135F, light, white);
    };
    sign("LEAVEN", 34.0F, 3.6F, 1.25F, ice);
    sign("NX", 74.0F, 3.5F, 1.55F, rose);
    sign("LEAVEN", 116.0F, 3.6F, 1.25F, mint);
}

// The body: rings of points from the sill, over the top, to the middle; the
// other half is its mirror.
struct Section {
    float z;
    float sill_y;
    float half;      // at the doors
    float shoulder;  // where the side ends
    float deck;      // the height in the middle
};

template <std::size_t Rows, std::size_t Points, typename Paint>
void shell(Builder& b, const std::array<std::array<Vec3, Points>, Rows>& at, const Paint& paint_of) {
    const auto normal = [&at](const std::size_t row, const std::size_t point) {
        const Vec3 along = at[std::min(row + 1U, Rows - 1U)][point] - at[row == 0 ? 0 : row - 1U][point];
        const Vec3 over = at[row][std::min(point + 1U, Points - 1U)] - at[row][point == 0 ? 0 : point - 1U];
        return normalize(cross(along, over));
    };
    for (std::size_t row = 0; row + 1U < Rows; ++row) {
        for (std::size_t point = 0; point + 1U < Points; ++point) {
            const auto [material, colour] = paint_of(row, point);
            for (const float side : {1.0F, -1.0F}) {
                const auto turned = [side](const Vec3 v) { return Vec3{v.x * side, v.y, v.z}; };
                // Outwards, whichever way the points go round.
                const auto out = [&](const std::size_t r, const std::size_t p) {
                    const Vec3 n = normal(r, p);
                    const Vec3 from_inside = at[r][p] - Vec3{0, 0.45F, at[r][p].z};
                    return turned(dot(n, from_inside) < 0 ? n * -1.0F : n);
                };
                b.quad({turned(at[row][point]), turned(at[row + 1U][point]), turned(at[row + 1U][point + 1U]), turned(at[row][point + 1U])},
                    {out(row, point), out(row + 1U, point), out(row + 1U, point + 1U), out(row, point + 1U)}, 1, 1, material, colour);
            }
        }
    }
}

void car(Builder& b) {
    constexpr std::array<Section, 13> sections{{
        {-2.24F, 0.46F, 0.70F, 0.74F, 0.80F},
        {-2.18F, 0.34F, 0.84F, 0.82F, 0.89F},
        {-1.95F, 0.27F, 0.92F, 0.86F, 0.94F},
        {-1.35F, 0.23F, 0.955F, 0.87F, 0.95F},
        {-0.80F, 0.20F, 0.955F, 0.84F, 0.93F},
        {-0.20F, 0.19F, 0.955F, 0.79F, 0.90F},
        {0.40F, 0.19F, 0.955F, 0.75F, 0.86F},
        {0.95F, 0.20F, 0.955F, 0.74F, 0.82F},
        {1.35F, 0.22F, 0.955F, 0.73F, 0.78F},
        {1.75F, 0.23F, 0.93F, 0.67F, 0.71F},
        {2.05F, 0.24F, 0.86F, 0.59F, 0.62F},
        {2.22F, 0.27F, 0.74F, 0.50F, 0.53F},
        {2.28F, 0.33F, 0.60F, 0.44F, 0.46F},
    }};
    std::array<std::array<Vec3, 8>, sections.size()> body_points{};
    for (std::size_t row = 0; row < sections.size(); ++row) {
        const Section& s = sections[row];
        body_points[row] = {{
            {0.0F, s.sill_y, s.z},
            {s.half - 0.07F, s.sill_y, s.z},
            {s.half, s.sill_y + 0.09F, s.z},
            {s.half, s.shoulder - 0.13F, s.z},
            {s.half - 0.035F, s.shoulder - 0.03F, s.z},
            {s.half - 0.13F, s.shoulder + 0.02F, s.z},
            {s.half * 0.45F, s.deck - 0.012F, s.z},
            {0.0F, s.deck, s.z},
        }};
    }
    shell(b, body_points, [](std::size_t, const std::size_t point) {
        return point < 2 ? std::pair{plain, black} : std::pair{paint, body};
    });
    // Its two ends.
    for (const std::size_t row : {std::size_t{0}, sections.size() - 1U}) {
        const Section& s = sections[row];
        const Vec3 n{0, 0, row == 0 ? -1.0F : 1.0F};
        b.quad({Vec3{-s.half, s.sill_y, s.z}, {s.half, s.sill_y, s.z}, {s.half, s.shoulder, s.z}, {-s.half, s.shoulder, s.z}},
            {n, n, n, n}, 1, 1, plain, black);
    }

    // The cabin: glass, with a painted roof.
    struct Rib {
        float z, foot, foot_y, top, top_y;
    };
    constexpr std::array<Rib, 9> ribs{{
        {-1.75F, 0.60F, 0.92F, 0.50F, 0.935F},
        {-1.35F, 0.70F, 0.90F, 0.53F, 1.035F},
        {-0.90F, 0.76F, 0.87F, 0.55F, 1.16F},
        {-0.45F, 0.79F, 0.84F, 0.565F, 1.225F},
        {-0.05F, 0.80F, 0.80F, 0.57F, 1.235F},
        {0.25F, 0.80F, 0.78F, 0.57F, 1.20F},
        {0.60F, 0.78F, 0.76F, 0.575F, 1.07F},
        {0.95F, 0.74F, 0.76F, 0.58F, 0.91F},
        {1.18F, 0.66F, 0.77F, 0.56F, 0.80F},
    }};
    std::array<std::array<Vec3, 5>, ribs.size()> cabin{};
    for (std::size_t row = 0; row < ribs.size(); ++row) {
        const Rib& r = ribs[row];
        cabin[row] = {{
            {r.foot, r.foot_y, r.z},
            {r.foot * 0.35F + r.top * 0.65F, r.foot_y * 0.35F + r.top_y * 0.65F, r.z},
            {r.top, r.top_y - 0.012F, r.z},
            {r.top * 0.5F, r.top_y + 0.015F, r.z},
            {0.0F, r.top_y + 0.022F, r.z},
        }};
    }
    shell(b, cabin, [](const std::size_t row, const std::size_t point) {
        const bool roof = (row >= 2 && row <= 4 && point >= 2) || row == 0;
        return roof ? std::pair{paint, body} : std::pair{glass, black};
    });

    // The wheels, in their arches.
    for (const float z : {-1.36F, 1.38F}) {
        for (const float side : {-1.0F, 1.0F}) {
            b.wheel({side * 0.90F, 0.37F, z}, 0.415F, 0.062F, {0x05, 0x05, 0x06}, plain);
            b.wheel({side * 0.90F, 0.335F, z}, 0.335F, 0.085F, black, plain);
            b.wheel({side * 0.90F, 0.335F, z}, 0.235F, 0.092F, chrome, paint);
            b.wheel({side * 0.90F, 0.335F, z}, 0.205F, 0.096F, metal, plain);
            b.wheel({side * 0.90F, 0.335F, z}, 0.060F, 0.102F, chrome, paint);
        }
    }

    // The lights: a line across the tail, two at the front, one under it all.
    b.box({0, 0.725F, -2.245F}, {0.68F, 0.022F, 0.02F}, light, tail_red);
    for (const float side : {-1.0F, 1.0F}) {
        b.box({side * 0.755F, 0.735F, -2.16F}, {0.075F, 0.022F, 0.09F}, light, tail_red);
        b.box({side * 0.60F, 0.545F, 2.19F}, {0.15F, 0.018F, 0.05F}, light, white);
        b.box({side * 0.90F, 0.215F, 0.0F}, {0.012F, 0.012F, 0.86F}, light, ice);
        // Mirrors.
        b.box({side * 0.93F, 0.90F, 0.55F}, {0.11F, 0.055F, 0.045F}, paint, body);
    }
    // The wing.
    b.box({0, 1.08F, -2.02F}, {0.80F, 0.018F, 0.13F}, paint, black);
    for (const float side : {-1.0F, 1.0F}) {
        b.box({side * 0.55F, 1.00F, -1.99F}, {0.018F, 0.08F, 0.06F}, plain, black);
    }
    // The name on the door.
    write(b, "LEAVEN", letters, 0.20F, 0.028F, light, {0xC4, 0xCC, 0xDA});
}

} // namespace

Mesh build() {
    Mesh mesh;
    mesh.vertices.reserve(60'000);
    Builder b(mesh);
    Dice dice;

    std::uint32_t from = b.here();
    street(b, dice);
    for (std::size_t index = 0; index < streets; ++index) {
        mesh.parts[index] = {from, b.here() - from};
    }
    const auto part = [&](const std::size_t index, const auto& make) {
        from = b.here();
        make();
        mesh.parts[index] = {from, b.here() - from};
    };
    part(streets, [&] { car(b); });
    part(streets + 1U, [&] {
        const Vec3 up{0, 1, 0};
        b.quad({Vec3{-6.0F, 0, -stretch}, {6.0F, 0, -stretch}, {6.0F, 0, stretch}, {-6.0F, 0, stretch}}, {up, up, up, up}, 1, 1,
            road, black);
        // The ground beyond the pavements.
        for (const float side : {-1.0F, 1.0F}) {
            b.box({side * 60.0F, -0.05F, 0}, {54.0F, 0.05F, stretch}, plain, black);
        }
    });
    // The sky, a square over the whole picture behind everything.
    part(streets + 2U, [&] {
        const Vec3 n{0, 0, 1};
        b.quad({Vec3{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}, {n, n, n, n}, 1, 1, sky, white);
    });
    return mesh;
}

Frame at(const double seconds, const float width, const float height, const View& view) noexcept {
    // Everything comes back to where it was: a long session loses no
    // precision, and the street repeats where nobody can tell.
    const auto wave = [seconds](const double every) {
        return static_cast<float>(std::sin(std::fmod(seconds, every) / every * 2.0 * std::numbers::pi));
    };
    const auto gone = static_cast<float>(std::fmod(seconds * speed, static_cast<double>(stretch)));

    // From beside the car and a little behind, never from ahead: the street
    // goes by from one side of the picture to the other.
    const float yaw = -(pi * 0.5F + 0.42F) + wave(23.0) * 0.26F + view.yaw;
    const float pitch = 0.105F + wave(17.0) * 0.03F + view.pitch;
    const float distance = 8.7F;
    const Vec3 target{0.0F, 1.30F, 0.25F};
    Vec3 eye = target
        + Vec3{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)} * distance;
    eye.y = std::max(eye.y, 0.35F);

    constexpr float high = 36.0F * pi / 180.0F;
    Frame frame;
    frame.to_clip = Mat4::perspective(high, width / height, 0.8F, 320.0F, view.shift) * Mat4::look_at(eye, target);
    for (std::size_t part = 0; part < draws; ++part) {
        Uniforms& uniforms = frame.parts[part];
        uniforms.to_clip = frame.to_clip;
        uniforms.model = Mat4{};
        uniforms.road[0] = gone;
        uniforms.road[1] = lamp_every;
        uniforms.road[2] = lamp_x;
        uniforms.road[3] = lamp_y;
        uniforms.eye[0] = eye.x;
        uniforms.eye[1] = eye.y;
        uniforms.eye[2] = eye.z;
        uniforms.eye[3] = 2.0F * std::tan(high * 0.5F) / height;
    }
    for (std::size_t index = 0; index < streets; ++index) {
        frame.parts[index].model = Mat4::translate({0, 0, (static_cast<float>(index) - 1.0F) * stretch - gone});
    }
    // The car rides on its springs.
    frame.parts[streets].model = Mat4::translate({0, wave(1.9) * 0.006F, 0});
    frame.parts[streets + 2U].to_clip = Mat4{};
    return frame;
}

} // namespace leaven::app::scene
