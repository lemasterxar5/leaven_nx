// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the app draws, as a list of triangles (shaders/ui.vert and ui.frag):
// the pages know nothing of deko3d, and a PC draws the same list. Sizes are
// those of a 1280x720 screen whatever the real one is.

#include <lsfg/common/language.hpp>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace leaven::app {

inline constexpr float screen_width = 1280.0F;
inline constexpr float screen_height = 720.0F;

struct Colour {
    std::uint8_t r{255};
    std::uint8_t g{255};
    std::uint8_t b{255};
    std::uint8_t a{255};

    [[nodiscard]] constexpr Colour alpha(const float part) const noexcept {
        return {r, g, b, static_cast<std::uint8_t>(static_cast<float>(a) * (part < 0.0F ? 0.0F : part > 1.0F ? 1.0F : part))};
    }
};

struct Rect {
    float x{};
    float y{};
    float w{};
    float h{};

    [[nodiscard]] constexpr bool has(const float px, const float py) const noexcept {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
    [[nodiscard]] constexpr Rect inset(const float by) const noexcept {
        return {x + by, y + by, w - 2.0F * by, h - 2.0F * by};
    }
};

using Texture = int;
namespace textures {
inline constexpr Texture none = 0;
inline constexpr Texture glyphs = 1;
inline constexpr Texture without = 2;  // the preview's two pictures
inline constexpr Texture with = 3;
inline constexpr Texture first_icon = 16;
} // namespace textures

struct UiVertex {
    float x, y;            // on the screen
    float u, v;            // in the texture
    float across, down;    // from the middle of its box
    float half_w, half_h;
    float radius, border, soft, kind;
    float more[4];         // a cell's third neighbour, and how tightly they melt
    Colour colour;
};
static_assert(sizeof(UiVertex) == 68);

// A round cell, as yeast looks under a microscope. Those of the game are
// blue, and what leaven_nx adds grows from them in coral: one meaning for
// each colour in all the app. One that is off is asleep.
struct Cell {
    enum class Tone : std::uint8_t { real, made, asleep };
    float x{};
    float y{};
    float r{};
    Tone tone{Tone::real};
};

struct Draw {
    Texture texture{};
    Rect clip{};
    std::uint32_t first{};
    std::uint32_t count{};
};

enum class Align : std::uint8_t { left, centre, right };

// The console's typefaces, or any other: a glyph is looked for in each one in
// turn, drawn once at the size the screen needs and kept in one texture.
class Font {
public:
    static constexpr int atlas_side = 2048;

    struct Glyph {
        float u0, v0, u1, v1;
        float left, top, width, height;  // in pixels of the real screen
        float advance;
        bool visible;
    };
    struct Upload {
        int x, y, width, height;
        std::size_t offset;  // in pixels()
    };

    Font();
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    // The bytes must outlive the font.
    bool add(const unsigned char* bytes);
    // Pixels of the real screen for each of the 720 lines.
    void scale(float pixels_per_line);
    [[nodiscard]] float scale() const noexcept {
        return scale_;
    }

    // The typeface looked in first for the letters of Chinese, Japanese and
    // Korean, by its place: many characters are drawn in another way in each.
    void eastern(std::size_t face);

    [[nodiscard]] float width(float size, std::string_view text);
    [[nodiscard]] const Glyph& glyph(float size, char32_t code, int phase);

    // The glyphs drawn since the last call, to copy into the atlas.
    [[nodiscard]] const std::vector<Upload>& uploads() const noexcept {
        return uploads_;
    }
    [[nodiscard]] const std::vector<std::uint8_t>& pixels() const noexcept {
        return pixels_;
    }
    void uploaded();

private:
    struct Face;
    void forget();

    std::vector<Face> faces_;
    std::unordered_map<std::uint64_t, Glyph> glyphs_;
    std::vector<Upload> uploads_;
    std::vector<std::uint8_t> pixels_;
    float scale_{1.0F};
    std::size_t eastern_{};
    int pen_x_{1};
    int pen_y_{1};
    int row_{};
};

using lsfg::language::next_code;

class Canvas {
public:
    explicit Canvas(Font& font) noexcept : font_(font) {}

    void begin();
    [[nodiscard]] Font& font() noexcept {
        return font_;
    }
    [[nodiscard]] const std::vector<UiVertex>& vertices() const noexcept {
        return vertices_;
    }
    [[nodiscard]] const std::vector<Draw>& draws() const noexcept {
        return draws_;
    }

    void push_clip(Rect clip);
    void pop_clip();
    // Everything after is this much less solid and moved down by offset.
    void fade(float alpha, float offset) noexcept {
        alpha_ = alpha;
        offset_ = offset;
    }

    void fill(Rect box, float radius, Colour colour) {
        fill(box, radius, colour, colour);
    }
    void fill(Rect box, float radius, Colour top, Colour bottom);
    void fill_across(Rect box, Colour left, Colour right);
    void stroke(Rect box, float radius, float width, Colour colour);
    void shadow(Rect box, float radius, float soft, Colour colour);
    // from is the part of the texture, from 0 to 1. pixelated shows its
    // pixels as squares.
    void image(Texture texture, Rect box, Rect from, float radius, Colour tint = {}, bool pixelated = false);
    // The same, darker towards its edge, over that width: seen through a lens.
    void lens(Texture texture, Rect box, Rect from, float radius, float shade, float bright = 1.0F, bool pixelated = false);
    // One cell, melting into up to three around it: each is drawn by its own
    // call, up to where the next one begins. tight is the same in all of
    // them: small cells need more.
    void cell(const Cell& self, std::initializer_list<Cell> around = {}, float tight = 0.085F, float bright = 1.0F);
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, Colour colour);

    // y is the line's top; it takes line_height(size). Returns the width.
    float text(float x, float y, float size, std::string_view text, Colour colour, Align align = Align::left,
        bool bold = false);
    // Cut with three dots when it does not fit.
    float text_in(float x, float y, float size, float width, std::string_view text, Colour colour, bool bold = false);
    [[nodiscard]] static constexpr float line_height(const float size) noexcept {
        return size * 1.34F;
    }
    [[nodiscard]] std::vector<std::string> wrap(float size, std::string_view text, float width);
    // Lines of wrapped text; returns the y after the last one.
    float paragraph(float x, float y, float size, float width, std::string_view text, Colour colour, float leading = 1.4F);

private:
    void quad(Rect box, Rect uv, Rect shape, float radius, float border, float soft, float kind,
        const std::array<Colour, 4>& colours, const std::array<float, 4>& more = {});
    void use(Texture texture);

    Font& font_;
    std::vector<UiVertex> vertices_;
    std::vector<Draw> draws_;
    std::vector<Rect> clips_;
    float alpha_{1.0F};
    float offset_{};
};

} // namespace leaven::app
