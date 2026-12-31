// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace leaven::app {
namespace {

// shaders/ui.frag
enum Kind : int { kind_shape, kind_glyph, kind_image, kind_pixels, kind_cell };

constexpr int phases = 4;  // a glyph's place inside a pixel, in quarters

} // namespace

struct Font::Face {
    stbtt_fontinfo info;
};

Font::Font() = default;
Font::~Font() = default;

bool Font::add(const unsigned char* const bytes) {
    Face face{};
    const int offset = stbtt_GetFontOffsetForIndex(bytes, 0);
    if (offset < 0 || stbtt_InitFont(&face.info, bytes, offset) == 0) {
        return false;
    }
    faces_.push_back(face);
    return true;
}

void Font::scale(const float pixels_per_line) {
    if (pixels_per_line != scale_) {
        scale_ = pixels_per_line;
        forget();
    }
}

void Font::eastern(const std::size_t face) {
    if (face != eastern_) {
        eastern_ = face;
        forget();
    }
}

void Font::forget() {
    glyphs_.clear();
    uploads_.clear();
    pixels_.clear();
    pen_x_ = 1;
    pen_y_ = 1;
    row_ = 0;
}

void Font::uploaded() {
    uploads_.clear();
    pixels_.clear();
    // Nearly full: everything again from the next frame on, which draws only
    // what is on the screen.
    if (pen_y_ > atlas_side - 160) {
        forget();
    }
}

const Font::Glyph& Font::glyph(const float size, const char32_t code, const int phase) {
    const auto pixels = static_cast<std::uint64_t>(std::lround(size * scale_ * 4.0F));
    const std::uint64_t key = (std::uint64_t{code} << 24U) | (pixels << 4U) | static_cast<std::uint64_t>(phase);
    if (const auto known = glyphs_.find(key); known != glyphs_.end()) {
        return known->second;
    }

    Glyph out{};
    const stbtt_fontinfo* face = nullptr;
    int index = 0;
    const std::size_t first = code >= 0x2E80U ? eastern_ : 0U;
    for (std::size_t each = 0; each < faces_.size(); ++each) {
        const stbtt_fontinfo* const candidate = &faces_[(first + each) % faces_.size()].info;
        index = stbtt_FindGlyphIndex(candidate, static_cast<int>(code));
        if (index != 0) {
            face = candidate;
            break;
        }
    }
    if (face == nullptr) {
        if (code != U'?' && !faces_.empty()) {
            out = glyph(size, U'?', phase);
        }
        return glyphs_.emplace(key, out).first->second;
    }

    const float factor = stbtt_ScaleForMappingEmToPixels(face, static_cast<float>(pixels) / 4.0F);
    int advance = 0;
    int bearing = 0;
    stbtt_GetGlyphHMetrics(face, index, &advance, &bearing);
    out.advance = static_cast<float>(advance) * factor;
    const float shift = static_cast<float>(phase) / static_cast<float>(phases);
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(face, index, factor, factor, shift, 0.0F, &x0, &y0, &x1, &y1);
    const int width = x1 - x0;
    const int height = y1 - y0;
    if (width > 0 && height > 0 && width < atlas_side - 2 && height < atlas_side - 2) {
        if (pen_x_ + width + 1 > atlas_side) {
            pen_x_ = 1;
            pen_y_ += row_ + 1;
            row_ = 0;
        }
        if (pen_y_ + height + 1 <= atlas_side) {
            const std::size_t offset = pixels_.size();
            pixels_.resize(offset + static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
            stbtt_MakeGlyphBitmapSubpixel(face, pixels_.data() + offset, width, height, width, factor, factor, shift, 0.0F, index);
            uploads_.push_back({pen_x_, pen_y_, width, height, offset});
            constexpr float side = atlas_side;
            out.u0 = static_cast<float>(pen_x_) / side;
            out.v0 = static_cast<float>(pen_y_) / side;
            out.u1 = static_cast<float>(pen_x_ + width) / side;
            out.v1 = static_cast<float>(pen_y_ + height) / side;
            out.left = static_cast<float>(x0);
            out.top = static_cast<float>(y0);
            out.width = static_cast<float>(width);
            out.height = static_cast<float>(height);
            out.visible = true;
            pen_x_ += width + 1;
            row_ = std::max(row_, height);
        }
    }
    return glyphs_.emplace(key, out).first->second;
}

float Font::width(const float size, const std::string_view text) {
    float pen = 0.0F;
    for (std::size_t at = 0; at < text.size();) {
        pen += glyph(size, next_code(text, at), 0).advance;
    }
    return pen / scale_;
}

void Canvas::begin() {
    vertices_.clear();
    draws_.clear();
    clips_.assign(1, {0.0F, 0.0F, screen_width, screen_height});
    alpha_ = 1.0F;
    offset_ = 0.0F;
}

void Canvas::push_clip(const Rect clip) {
    const Rect& now = clips_.back();
    const float x = std::max(now.x, clip.x);
    const float y = std::max(now.y, clip.y + offset_);
    const float right = std::min(now.x + now.w, clip.x + clip.w);
    const float bottom = std::min(now.y + now.h, clip.y + offset_ + clip.h);
    clips_.push_back({x, y, std::max(0.0F, right - x), std::max(0.0F, bottom - y)});
}

void Canvas::pop_clip() {
    if (clips_.size() > 1U) {
        clips_.pop_back();
    }
}

void Canvas::use(const Texture texture) {
    const Rect& clip = clips_.back();
    if (!draws_.empty()) {
        Draw& last = draws_.back();
        const bool same_clip = last.clip.x == clip.x && last.clip.y == clip.y && last.clip.w == clip.w && last.clip.h == clip.h;
        // A shape samples nothing: it goes with any texture.
        if (same_clip && (last.texture == texture || texture == textures::none || last.texture == textures::none)) {
            last.texture = last.texture == textures::none ? texture : last.texture;
            return;
        }
    }
    draws_.push_back({texture, clip, static_cast<std::uint32_t>(vertices_.size()), 0});
}

void Canvas::quad(const Rect box, const Rect uv, const Rect shape, const float radius, const float border,
    const float soft, const float kind, const std::array<Colour, 4>& colours, const std::array<float, 4>& more) {
    const float middle_x = shape.x + shape.w * 0.5F;
    const float middle_y = shape.y + shape.h * 0.5F;
    const auto corner = [&](const int which) {
        const float right = which == 1 || which == 2 ? 1.0F : 0.0F;
        const float bottom = which >= 2 ? 1.0F : 0.0F;
        const float x = box.x + box.w * right;
        const float y = box.y + box.h * bottom;
        return UiVertex{x, y + offset_, uv.x + uv.w * right, uv.y + uv.h * bottom, x - middle_x, y - middle_y,
            shape.w * 0.5F, shape.h * 0.5F, radius, border, soft, kind, {more[0], more[1], more[2], more[3]},
            colours[static_cast<std::size_t>(which)].alpha(alpha_)};
    };
    const std::array<UiVertex, 4> corners{corner(0), corner(1), corner(2), corner(3)};
    for (const std::size_t index : {0U, 1U, 2U, 0U, 2U, 3U}) {
        vertices_.push_back(corners[index]);
    }
    draws_.back().count += 6;
}

void Canvas::fill(const Rect box, const float radius, const Colour top, const Colour bottom) {
    use(textures::none);
    quad(box, {}, box, std::min(radius, std::min(box.w, box.h) * 0.5F), 0.0F, 0.0F, kind_shape, {top, top, bottom, bottom});
}

void Canvas::fill_across(const Rect box, const Colour left, const Colour right) {
    use(textures::none);
    quad(box, {}, box, 0.0F, 0.0F, 0.0F, kind_shape, {left, right, right, left});
}

void Canvas::stroke(const Rect box, const float radius, const float width, const Colour colour) {
    use(textures::none);
    quad(box, {}, box, std::min(radius, std::min(box.w, box.h) * 0.5F), width, 0.0F, kind_shape, {colour, colour, colour, colour});
}

void Canvas::shadow(const Rect box, const float radius, const float soft, const Colour colour) {
    use(textures::none);
    quad(box.inset(-soft), {}, box, radius, 0.0F, soft, kind_shape, {colour, colour, colour, colour});
}

void Canvas::image(const Texture texture, const Rect box, const Rect from, const float radius, const Colour tint,
    const bool pixelated) {
    use(texture);
    quad(box, from, box, radius, 0.0F, 0.0F, pixelated ? kind_pixels : kind_image, {tint, tint, tint, tint});
}

void Canvas::lens(const Texture texture, const Rect box, const Rect from, const float radius, const float shade,
    const float bright, const bool pixelated) {
    use(texture);
    const auto level = static_cast<std::uint8_t>(255.0F * std::clamp(bright, 0.0F, 1.0F));
    const Colour tint{level, level, level, 255};
    quad(box, from, box, radius, shade, 0.0F, pixelated ? kind_pixels : kind_image, {tint, tint, tint, tint});
}

void Canvas::cell(const Cell& self, const std::initializer_list<Cell> around, const float tight, const float bright) {
    if (self.r <= 0.5F) {
        return;
    }
    use(textures::none);
    // Its tone goes with its radius: negative when made, and from 1000 on
    // when asleep.
    const auto size = [](const Cell& one) {
        return one.tone == Cell::Tone::made ? -one.r : one.tone == Cell::Tone::asleep ? one.r + 1000.0F : one.r;
    };
    std::array<std::array<float, 3>, 3> near{};
    std::size_t count = 0;
    for (const Cell& one : around) {
        if (one.r > 0.5F && count < near.size()) {
            near[count++] = {one.x - self.x, one.y - self.y, size(one)};
        }
    }
    // Its light reaches this far (shaders/ui.frag).
    const float reach = self.r + 34.0F * std::clamp(0.085F / tight, 0.35F, 1.0F);
    const Rect box{self.x - reach, self.y - reach, 2.0F * reach, 2.0F * reach};
    const auto level = static_cast<std::uint8_t>(255.0F * std::clamp(bright, 0.0F, 1.0F));
    const Colour colour{level, level, level, 255};
    const float middle_x = self.x;
    const float middle_y = self.y;
    for (const auto [right, bottom] : std::initializer_list<std::array<float, 2>>{{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}) {
        const float x = box.x + box.w * right;
        const float y = box.y + box.h * bottom;
        vertices_.push_back({x, y + offset_, near[0][0], near[0][1], x - middle_x, y - middle_y, near[1][0], near[1][1], size(self),
            near[0][2], near[1][2], kind_cell, {near[2][0], near[2][1], near[2][2], tight}, colour.alpha(alpha_)});
    }
    draws_.back().count += 6;
}

void Canvas::triangle(const float x0, const float y0, const float x1, const float y1, const float x2, const float y2,
    const Colour colour) {
    use(textures::none);
    const std::array<std::array<float, 2>, 3> points{{{x0, y0}, {x1, y1}, {x2, y2}}};
    for (const auto& point : points) {
        vertices_.push_back({point[0], point[1] + offset_, 0, 0, 0, 0, 1000.0F, 1000.0F, 0, 0, 0, kind_shape, {}, colour.alpha(alpha_)});
    }
    draws_.back().count += 3;
}

float Canvas::text(const float x, const float y, const float size, const std::string_view text, const Colour colour,
    const Align align, const bool bold) {
    const float scale = font_.scale();
    const float width = font_.width(size, text);
    use(textures::glyphs);
    float pen = (x - (align == Align::left ? 0.0F : align == Align::centre ? width * 0.5F : width)) * scale;
    const float base = std::round((y + size * 1.03F) * scale);
    // The typeface has one weight: bold is the same letter once more, half a
    // pixel or so to the right.
    const int passes = bold ? 2 : 1;
    const float heavier = std::max(0.5F, size * scale * 0.028F);
    for (std::size_t at = 0; at < text.size();) {
        const char32_t code = next_code(text, at);
        float advance = 0.0F;
        for (int pass = 0; pass < passes; ++pass) {
            const float place = pen + heavier * static_cast<float>(pass);
            const float whole = std::floor(place);
            const int phase = static_cast<int>((place - whole) * phases);
            const Font::Glyph& glyph = font_.glyph(size, code, phase);
            advance = glyph.advance;
            if (glyph.visible) {
                const Rect box{(whole + glyph.left) / scale, (base + glyph.top) / scale, glyph.width / scale, glyph.height / scale};
                quad(box, {glyph.u0, glyph.v0, glyph.u1 - glyph.u0, glyph.v1 - glyph.v0}, box, 0.0F, 0.0F, 0.0F, kind_glyph,
                    {colour, colour, colour, colour});
            }
        }
        pen += advance;
    }
    return width;
}

float Canvas::text_in(const float x, const float y, const float size, const float width, const std::string_view text,
    const Colour colour, const bool bold) {
    if (font_.width(size, text) <= width) {
        return this->text(x, y, size, text, colour, Align::left, bold);
    }
    constexpr std::string_view dots = "...";
    const float room = width - font_.width(size, dots);
    std::size_t end = 0;
    float used = 0.0F;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t start = at;
        static_cast<void>(next_code(text, at));
        used += font_.width(size, text.substr(start, at - start));
        if (used > room) {
            break;
        }
        end = at;
    }
    while (end > 0 && text[end - 1U] == ' ') {
        --end;
    }
    return this->text(x, y, size, std::string(text.substr(0, end)).append(dots), colour, Align::left, bold);
}

std::vector<std::string> Canvas::wrap(const float size, const std::string_view text, const float width) {
    return lsfg::language::wrap(text, width, [this, size](const std::string_view letter) { return font_.width(size, letter); });
}

float Canvas::paragraph(const float x, float y, const float size, const float width, const std::string_view text,
    const Colour colour, const float leading) {
    for (const std::string& line : wrap(size, text, width)) {
        this->text(x, y, size, line, colour);
        y += size * leading;
    }
    return y;
}

} // namespace leaven::app
