// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "windmill.hpp"

#include <numbers>
#include <string_view>

namespace leaven::app::windmill {
namespace {

constexpr float pi = std::numbers::pi_v<float>;

// shaders/scene.frag draws each one's pattern.
enum Material : int { plain, brick, planks, grass, shingles, cloth, glass, wheat, rock, cloud, sky };

struct Colour {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
};

constexpr Colour cream{0xF1, 0xE4, 0xC8};
constexpr Colour brick_red{0xC9, 0x7B, 0x5A};
constexpr Colour wood{0x9A, 0x6B, 0x42};
constexpr Colour dark_wood{0x5E, 0x3F, 0x2A};
constexpr Colour white{0xF7, 0xF3, 0xEA};
constexpr Colour roof{0x6B, 0x3E, 0x3A};
constexpr Colour green{0x7E, 0xA8, 0x4B};
constexpr Colour leaf{0x5C, 0x8F, 0x45};
constexpr Colour stone{0xA7, 0x9E, 0x92};
constexpr Colour gold{0xE8, 0xB9, 0x4A};
constexpr Colour red{0xC4, 0x4B, 0x3A};

// The same numbers every time: the model is always the same one.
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

    void begin(const Part part) {
        mesh_.parts[static_cast<std::size_t>(part)].first = static_cast<std::uint32_t>(mesh_.vertices.size());
    }
    void end(const Part part) {
        Range& range = mesh_.parts[static_cast<std::size_t>(part)];
        range.count = static_cast<std::uint32_t>(mesh_.vertices.size()) - range.first;
    }

    void vertex(const Vec3 p, const Vec3 n, const float u, const float v, const Material material, const Colour c) {
        mesh_.vertices.push_back(
            {{p.x, p.y, p.z}, {n.x, n.y, n.z}, {u, v}, static_cast<float>(material), {c.r, c.g, c.b, 255}});
    }

    void quad(const std::array<Vec3, 4>& p, const Vec3 normal, const float width, const float height,
        const Material material, const Colour colour) {
        constexpr std::array<std::size_t, 6> order{0, 1, 2, 0, 2, 3};
        const std::array<std::array<float, 2>, 4> uv{{{0, 0}, {width, 0}, {width, height}, {0, height}}};
        for (const std::size_t corner : order) {
            vertex(p[corner], normal, uv[corner][0], uv[corner][1], material, colour);
        }
    }

    // A box by its middle, its half sides and the directions they go in.
    void box(const Vec3 middle, const Vec3 half, const Material material, const Colour colour,
        const Vec3 right = {1, 0, 0}, const Vec3 up = {0, 1, 0}) {
        const Vec3 front = cross(right, up);
        const Vec3 x = right * half.x;
        const Vec3 y = up * half.y;
        const Vec3 z = front * half.z;
        const auto side = [&](const Vec3 out, const Vec3 a, const Vec3 b, const float w, const float h) {
            const Vec3 c = middle + out;
            quad({c - a - b, c + a - b, c + a + b, c - a + b}, normalize(out), w * 2.0F, h * 2.0F, material, colour);
        };
        side(z, x, y, half.x, half.y);
        side(z * -1.0F, x * -1.0F, y, half.x, half.y);
        side(x, z * -1.0F, y, half.z, half.y);
        side(x * -1.0F, z, y, half.z, half.y);
        side(y, x, z * -1.0F, half.x, half.z);
        side(y * -1.0F, x, z, half.x, half.z);
    }

    // A thin bar from one point to another.
    void bar(const Vec3 from, const Vec3 to, const float half, const Material material, const Colour colour) {
        const Vec3 along = to - from;
        const Vec3 up = normalize(along);
        const Vec3 right = normalize(cross(std::abs(up.y) > 0.9F ? Vec3{0, 0, 1} : Vec3{0, 1, 0}, up));
        box((from + to) * 0.5F, {half, std::sqrt(dot(along, along)) * 0.5F, half}, material, colour, right, up);
    }

    struct Ring {
        float radius;
        float y;
    };
    // A profile turned around the y axis at centre. wobble makes it uneven.
    template <std::size_t N>
    void lathe(const Vec3 centre, const std::array<Ring, N>& rings, const int segments, const Material material,
        const Colour colour, const float wobble = 0.0F, const float squash = 1.0F) {
        const auto point = [&](const std::size_t ring, const int segment) {
            const float angle = 2.0F * pi * static_cast<float>(segment % segments) / static_cast<float>(segments);
            const float uneven = 1.0F
                + wobble * std::sin(static_cast<float>(segment % segments) * 2.4F + static_cast<float>(ring) * 1.7F);
            const float r = rings[ring].radius * uneven;
            return centre + Vec3{std::sin(angle) * r, rings[ring].y, std::cos(angle) * r * squash};
        };
        for (std::size_t ring = 0; ring + 1 < N; ++ring) {
            const float slope = std::atan2(rings[ring].radius - rings[ring + 1].radius, rings[ring + 1].y - rings[ring].y);
            for (int segment = 0; segment < segments; ++segment) {
                const std::array<Vec3, 4> p{point(ring, segment), point(ring, segment + 1), point(ring + 1, segment + 1),
                    point(ring + 1, segment)};
                const auto normal = [&](const int at) {
                    const float angle = 2.0F * pi * static_cast<float>(at) / static_cast<float>(segments);
                    return Vec3{std::sin(angle) * std::cos(slope), std::sin(slope), std::cos(angle) * std::cos(slope)};
                };
                const Vec3 left = normal(segment);
                const Vec3 right = normal(segment + 1);
                const float around = 2.0F * pi * rings[0].radius / static_cast<float>(segments);
                const float u0 = around * static_cast<float>(segment);
                const float u1 = u0 + around;
                vertex(p[0], left, u0, rings[ring].y, material, colour);
                vertex(p[1], right, u1, rings[ring].y, material, colour);
                vertex(p[2], right, u1, rings[ring + 1].y, material, colour);
                vertex(p[0], left, u0, rings[ring].y, material, colour);
                vertex(p[2], right, u1, rings[ring + 1].y, material, colour);
                vertex(p[3], left, u0, rings[ring + 1].y, material, colour);
            }
        }
    }

    void blob(const Vec3 centre, const float radius, const float height, const int segments, const Material material,
        const Colour colour, const float wobble) {
        std::array<Ring, 8> rings{};
        for (std::size_t ring = 0; ring < rings.size(); ++ring) {
            const float angle = pi * (static_cast<float>(ring) / static_cast<float>(rings.size() - 1U) - 0.5F);
            rings[ring] = {std::cos(angle) * radius + 0.001F, std::sin(angle) * height};
        }
        lathe(centre, rings, segments, material, colour, wobble);
    }

private:
    Mesh& mesh_;
};

// Five by seven, a bit a square, the top row first.
[[nodiscard]] constexpr std::array<std::uint8_t, 7> letter(const char which) noexcept {
    switch (which) {
    case 'L':
        return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
    case 'E':
        return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
    case 'A':
        return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
    case 'V':
        return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
    case 'N':
        return {0x11, 0x19, 0x15, 0x15, 0x13, 0x11, 0x11};
    default:
        return {};
    }
}

[[nodiscard]] Vec3 around(const float angle, const float radius, const float y) noexcept {
    return {std::sin(angle) * radius, y, std::cos(angle) * radius};
}

[[nodiscard]] constexpr float radians(const float degrees) noexcept {
    return degrees * pi / 180.0F;
}

void island(Builder& b, Dice& dice) {
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 3>{{{6.9F, -0.28F}, {6.75F, -0.02F}, {0.001F, 0.03F}}}, 48, grass, green, 0.012F);
    b.lathe({0, 0, 0},
        std::array<Builder::Ring, 6>{
            {{0.001F, -4.9F}, {1.5F, -4.0F}, {3.3F, -2.7F}, {4.9F, -1.5F}, {6.2F, -0.7F}, {6.7F, -0.28F}}},
        24, rock, stone, 0.045F);
    // A path from the door, and stones here and there.
    for (int step = 0; step < 7; ++step) {
        const float z = 2.05F + static_cast<float>(step) * 0.62F;
        b.lathe({0.16F * std::sin(static_cast<float>(step) * 1.9F), 0.0F, z},
            std::array<Builder::Ring, 3>{{{0.33F, 0.0F}, {0.31F, 0.07F}, {0.001F, 0.08F}}}, 9, rock, stone, 0.08F);
    }
    for (int index = 0; index < 9; ++index) {
        const float size = dice.next(0.08F, 0.22F);
        b.blob(around(dice.next(0.0F, 2.0F * pi), dice.next(3.3F, 6.1F), size * 0.4F), size, size * 0.7F, 7, rock, stone, 0.15F);
    }
    // The fence, open at the front.
    constexpr float radius = 6.35F;
    for (float degrees = 28.0F; degrees < 332.0F; degrees += 8.0F) {
        const Vec3 post = around(radians(degrees), radius, 0.0F);
        b.box(post + Vec3{0, 0.42F, 0}, {0.045F, 0.44F, 0.045F}, planks, wood);
        if (degrees + 8.0F < 332.0F) {
            for (const float y : {0.38F, 0.70F}) {
                b.bar(around(radians(degrees), radius, y), around(radians(degrees + 8.0F), radius, y), 0.026F, planks, wood);
            }
        }
    }
}

void tower(Builder& b) {
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 3>{{{1.86F, 0.0F}, {1.84F, 0.34F}, {1.74F, 0.38F}}}, 32, rock, stone);
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 6>{{{1.70F, 0.36F}, {1.54F, 1.4F}, {1.40F, 2.4F}, {1.28F, 3.3F}, {1.18F, 4.2F}, {1.10F, 4.95F}}},
        32, brick, brick_red);
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 4>{{{1.12F, 4.90F}, {1.30F, 4.95F}, {1.30F, 5.08F}, {1.18F, 5.10F}}}, 32, plain, cream);
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 6>{{{1.24F, 5.08F}, {1.20F, 5.45F}, {1.02F, 5.85F}, {0.70F, 6.18F}, {0.32F, 6.38F}, {0.001F, 6.44F}}},
        32, shingles, roof);
    b.box({0, 6.62F, 0}, {0.03F, 0.22F, 0.03F}, plain, gold);
    b.blob({0, 6.88F, 0}, 0.09F, 0.09F, 10, plain, gold, 0.0F);

    // The gallery and its railing.
    b.lathe({0, 0, 0}, std::array<Builder::Ring, 4>{{{1.36F, 2.36F}, {1.76F, 2.44F}, {1.76F, 2.52F}, {1.34F, 2.52F}}}, 32, planks, wood);
    constexpr int posts = 28;
    for (int post = 0; post < posts; ++post) {
        const float angle = 2.0F * pi * static_cast<float>(post) / posts;
        const float next = 2.0F * pi * static_cast<float>(post + 1) / posts;
        b.bar(around(angle, 1.70F, 2.52F), around(angle, 1.70F, 2.98F), 0.016F, plain, cream);
        b.bar(around(angle, 1.70F, 2.98F), around(next, 1.70F, 2.98F), 0.024F, plain, cream);
        b.bar(around(angle, 1.70F, 2.75F), around(next, 1.70F, 2.75F), 0.012F, plain, cream);
    }

    // The door and the windows.
    b.box({0, 1.02F, 1.60F}, {0.46F, 0.70F, 0.12F}, plain, cream);
    b.box({0, 0.98F, 1.66F}, {0.36F, 0.62F, 0.12F}, planks, dark_wood);
    b.box({0.24F, 0.98F, 1.80F}, {0.025F, 0.05F, 0.03F}, plain, gold);
    b.box({0, 0.27F, 1.95F}, {0.62F, 0.09F, 0.26F}, rock, stone);
    const auto window = [&b](const float degrees, const float y, const float radius) {
        const float angle = radians(degrees);
        const Vec3 right{std::cos(angle), 0, -std::sin(angle)};
        const Vec3 out{std::sin(angle), 0, std::cos(angle)};
        const Vec3 at = around(angle, radius, y);
        b.box(at, {0.25F, 0.33F, 0.06F}, plain, cream, right);
        b.box(at + out * 0.035F, {0.19F, 0.27F, 0.05F}, glass, {0x3B, 0x4A, 0x5C}, right);
        b.box(at + out * 0.095F, {0.016F, 0.27F, 0.012F}, plain, cream, right);
        b.box(at + out * 0.095F, {0.19F, 0.016F, 0.012F}, plain, cream, right);
        b.box(at + out * 0.05F + Vec3{0, -0.36F, 0}, {0.29F, 0.03F, 0.09F}, plain, cream, right);
    };
    window(0.0F, 3.75F, 1.23F);
    window(48.0F, 1.55F, 1.53F);
    window(-52.0F, 1.55F, 1.53F);
    window(68.0F, 3.75F, 1.23F);
    window(-68.0F, 3.75F, 1.23F);
    window(150.0F, 1.55F, 1.53F);
    // The shaft the sails turn on.
    b.bar({0, 5.35F, 0.9F}, {0, 5.35F, 2.0F}, 0.10F, planks, dark_wood);
}

void around_it(Builder& b, Dice& dice) {
    // The wheat.
    for (int row = 0; row < 15; ++row) {
        for (int column = 0; column < 22; ++column) {
            const float x = 2.55F + static_cast<float>(column) * 0.145F + dice.next(-0.04F, 0.04F);
            const float z = -2.2F + static_cast<float>(row) * 0.29F + dice.next(-0.05F, 0.05F);
            if (x * x + z * z > 34.0F) {
                continue;
            }
            const float height = dice.next(0.55F, 0.78F);
            const float lean = dice.next(-0.07F, 0.07F);
            const float turn = dice.next(0.0F, pi);
            for (const float angle : {turn, turn + pi * 0.5F}) {
                const Vec3 side{std::cos(angle), 0, std::sin(angle)};
                const Vec3 foot{x, 0, z};
                const Vec3 top{x + lean, height, z};
                const Vec3 stem = side * 0.011F;
                b.quad({foot - stem, foot + stem, top + stem, top - stem}, {0, 1, 0}, 0, 1, wheat, {0xC9, 0xA2, 0x4C});
                const Vec3 ear = side * 0.034F;
                const Vec3 tip = top + Vec3{lean * 0.4F, 0.17F, 0};
                b.quad({top - ear, top + ear, tip + stem, tip - stem}, {0, 1, 0}, 0, 1, wheat, gold);
            }
        }
    }
    // Two trees.
    const auto tree = [&b](const Vec3 at, const float size) {
        b.lathe(at, std::array<Builder::Ring, 3>{{{0.13F * size, 0.0F}, {0.09F * size, 0.7F * size}, {0.07F * size, 1.3F * size}}}, 8, planks, dark_wood);
        b.blob(at + Vec3{0, 1.75F * size, 0}, 0.78F * size, 0.72F * size, 12, grass, leaf, 0.10F);
        b.blob(at + Vec3{0.42F * size, 1.45F * size, 0.20F * size}, 0.50F * size, 0.45F * size, 11, grass, leaf, 0.12F);
        b.blob(at + Vec3{-0.40F * size, 1.38F * size, -0.12F * size}, 0.54F * size, 0.46F * size, 11, grass, leaf, 0.12F);
    };
    tree({-4.1F, 0, -1.4F}, 1.25F);
    tree({-3.1F, 0, -3.9F}, 1.0F);
    // Sacks of flour by the door.
    b.blob({0.98F, 0.33F, 2.05F}, 0.29F, 0.36F, 12, cloth, cream, 0.04F);
    b.blob({1.42F, 0.28F, 1.78F}, 0.27F, 0.31F, 12, cloth, cream, 0.04F);
    b.blob({1.26F, 0.24F, 2.36F}, 0.25F, 0.26F, 12, cloth, cream, 0.05F);

    // The sign, turned a little towards the path.
    const float angle = radians(-16.0F);
    const Vec3 right{std::cos(angle), 0, -std::sin(angle)};
    const Vec3 out{std::sin(angle), 0, std::cos(angle)};
    b.box(sign, {0.92F, 0.31F, 0.05F}, planks, wood, right);
    for (const float side : {-0.72F, 0.72F}) {
        const Vec3 post = sign + right * side - out * 0.05F;
        b.box({post.x, 0.62F, post.z}, {0.05F, 0.74F, 0.05F}, planks, dark_wood, right);
    }
    constexpr std::string_view name = "LEAVEN";
    constexpr float square = 0.0475F;
    for (std::size_t index = 0; index < name.size(); ++index) {
        const std::array<std::uint8_t, 7> rows = letter(name[index]);
        for (std::size_t row = 0; row < rows.size(); ++row) {
            for (std::size_t column = 0; column < 5; ++column) {
                if ((rows[row] >> (4U - column) & 1U) == 0) {
                    continue;
                }
                const float x = (static_cast<float>(index * 6U + column) - 17.0F) * square;
                const float y = (3.0F - static_cast<float>(row)) * square;
                b.box(sign + right * x + Vec3{0, y, 0} + out * 0.055F, {square * 0.5F, square * 0.5F, 0.014F}, plain, white, right);
            }
        }
    }
}

void sails(Builder& b) {
    b.box({0, 0, 0.02F}, {0.20F, 0.20F, 0.13F}, planks, dark_wood);
    b.blob({0, 0, 0.16F}, 0.13F, 0.13F, 12, plain, gold, 0.0F);
    for (int sail = 0; sail < 4; ++sail) {
        const float angle = pi * 0.5F * static_cast<float>(sail);
        const Vec3 along{std::sin(angle), std::cos(angle), 0};
        const Vec3 side{std::cos(angle), -std::sin(angle), 0};
        const auto at = [&](const float s, const float a, const float z) { return side * s + along * a + Vec3{0, 0, z}; };
        b.bar(at(0, 0.1F, 0), at(0, 4.15F, 0), 0.048F, planks, dark_wood);
        for (const float s : {0.44F, 0.86F}) {
            b.bar(at(s, 0.85F, 0.02F), at(s, 4.10F, 0.02F), 0.020F, planks, wood);
        }
        for (int bar = 0; bar <= 13; ++bar) {
            const float a = 0.85F + static_cast<float>(bar) * 0.25F;
            b.bar(at(-0.10F, a, 0.02F), at(0.88F, a, 0.02F), 0.017F, planks, wood);
        }
        // The canvas over a part of the lattice, a red band at its end.
        const auto canvas = [&](const float from, const float to, const Colour colour) {
            b.quad({at(0.05F, from, 0.05F), at(0.84F, from, 0.05F), at(0.84F, to, 0.05F), at(0.05F, to, 0.05F)},
                {0, 0, 1}, 0.79F, to - from, cloth, colour);
        };
        canvas(1.62F, 3.36F, white);
        canvas(3.36F, 3.84F, red);
    }
}

} // namespace

Mesh build() {
    Mesh mesh;
    mesh.vertices.reserve(60'000);
    Builder b(mesh);
    Dice dice;

    b.begin(Part::ground);
    island(b, dice);
    tower(b);
    around_it(b, dice);
    b.end(Part::ground);

    b.begin(Part::sails);
    sails(b);
    b.end(Part::sails);

    b.begin(Part::clouds);
    constexpr std::array<Vec3, 7> at{{{-13.0F, 6.5F, -15.0F}, {-4.0F, 9.6F, -19.0F}, {7.5F, 7.4F, -16.0F}, {16.0F, 4.0F, -14.0F},
        {-17.0F, 0.5F, -13.0F}, {12.0F, -2.6F, -12.0F}, {-9.0F, -3.4F, -11.0F}}};
    for (const Vec3 where : at) {
        const float size = dice.next(0.8F, 1.3F);
        b.blob(where, 1.5F * size, 0.62F * size, 12, cloud, white, 0.05F);
        b.blob(where + Vec3{1.35F * size, -0.12F * size, 0.2F}, 1.05F * size, 0.45F * size, 11, cloud, white, 0.06F);
        b.blob(where + Vec3{-1.30F * size, -0.16F * size, 0.1F}, 1.0F * size, 0.40F * size, 11, cloud, white, 0.06F);
        b.blob(where + Vec3{0.35F * size, 0.38F * size, 0}, 0.85F * size, 0.50F * size, 11, cloud, white, 0.05F);
    }
    b.end(Part::clouds);

    // The sky, a square over the whole picture behind everything.
    b.begin(Part::sky);
    b.quad({{{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}}, {0, 0, 1}, 1, 1, sky, white);
    b.end(Part::sky);
    return mesh;
}

Frame at(const double seconds, const float aspect, const View& view) noexcept {
    // The swing and the turn come back to where they were: a long session
    // loses no precision.
    const float swing = static_cast<float>(std::sin(std::fmod(seconds * 0.42, 2.0 * std::numbers::pi)));
    const float turn = static_cast<float>(std::fmod(seconds * 1.35, 2.0 * std::numbers::pi));
    const float drift = static_cast<float>(std::sin(std::fmod(seconds * 0.05, 2.0 * std::numbers::pi))) * 3.0F;

    const float yaw = 0.42F + swing * 0.38F + view.yaw;
    const float pitch = 0.16F + view.pitch;
    constexpr float distance = 17.6F;
    const Vec3 target{0.0F, 3.75F, 0.0F};
    const Vec3 eye = target
        + Vec3{std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)} * distance;

    Frame frame;
    frame.to_clip = Mat4::perspective(radians(38.0F), aspect, 1.0F, 80.0F, view.shift) * Mat4::look_at(eye, target);
    const Vec3 sun = normalize({0.55F, 0.72F, 0.62F});
    for (std::size_t part = 0; part < part_count; ++part) {
        Uniforms& uniforms = frame.parts[part];
        uniforms.to_clip = frame.to_clip;
        uniforms.sun[0] = sun.x;
        uniforms.sun[1] = sun.y;
        uniforms.sun[2] = sun.z;
        uniforms.sun[3] = 0.0F;
        uniforms.eye[0] = eye.x;
        uniforms.eye[1] = eye.y;
        uniforms.eye[2] = eye.z;
        uniforms.eye[3] = 0.0F;
    }
    frame.parts[static_cast<std::size_t>(Part::sails)].model = Mat4::translate(hub) * Mat4::rotate_z(-turn);
    frame.parts[static_cast<std::size_t>(Part::clouds)].model = Mat4::translate({drift, 0, 0});
    frame.parts[static_cast<std::size_t>(Part::sky)].to_clip = Mat4{};
    return frame;
}

} // namespace leaven::app::windmill
