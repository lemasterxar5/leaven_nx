// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/language.hpp>

#include <algorithm>
#include <cstring>

namespace lsfg::language {
namespace {

const Table* g_table = nullptr;
std::size_t g_language = english_index;
std::vector<const char*> g_english;  // each text's start
std::vector<const char*> g_shown;    // the same in g_language; empty in English

[[nodiscard]] std::vector<const char*> starts(const char* text, const std::size_t count) {
    std::vector<const char*> out;
    out.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        out.push_back(text);
        text += std::strlen(text) + 1U;
    }
    return out;
}

// Its place among the English texts, or their count.
[[nodiscard]] std::size_t place_of(const std::string_view text) noexcept {
    const auto at = std::lower_bound(g_english.begin(), g_english.end(), text,
        [](const char* const each, const std::string_view wanted) { return std::string_view{each} < wanted; });
    return at != g_english.end() && std::string_view{*at} == text ? static_cast<std::size_t>(at - g_english.begin())
                                                                  : g_english.size();
}

// A text with one %s or %u and no other: where that is, or npos.
[[nodiscard]] std::size_t only_gap(const std::string_view text) noexcept {
    const std::size_t at = text.find('%');
    if (at == std::string_view::npos || at + 1U >= text.size() || (text[at + 1U] != 's' && text[at + 1U] != 'u')) {
        return std::string_view::npos;
    }
    return text.find('%', at + 2U) == std::string_view::npos ? at : std::string_view::npos;
}

[[nodiscard]] constexpr bool in(const std::u32string_view set, const char32_t code) noexcept {
    return set.find(code) != std::u32string_view::npos;
}

// Written with no spaces between words. Not Korean, which has them.
[[nodiscard]] constexpr bool without_spaces(const char32_t code) noexcept {
    return (code >= 0x2E80U && code < 0x3130U) || (code >= 0x3190U && code < 0xA000U) || (code >= 0xF900U && code < 0xFB00U)
        || (code >= 0xFF00U && code < 0xFFA0U);
}

// Whether a line can end after the first and the next start with the second.
[[nodiscard]] constexpr bool can_break(const char32_t before, const char32_t after) noexcept {
    constexpr std::u32string_view never_first
        = U"、。，．・：；！？）」』】〕〉》”’…ーぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ々〜～),.:;!?%/";
    constexpr std::u32string_view never_last = U"（「『【〔〈《“‘(/";
    return (without_spaces(before) || without_spaces(after)) && !in(never_first, after) && !in(never_last, before);
}

} // namespace

std::size_t find(const std::string_view code) noexcept {
    const std::string_view first = code.substr(0, code.find('-'));
    const auto at = std::find_if(all.begin(), all.end(), [first](const Language& each) { return each.code == first; });
    return static_cast<std::size_t>(at - all.begin());
}

std::size_t pick(const std::string_view chosen, const std::string_view console) noexcept {
    if (const std::size_t one = find(chosen); one != all.size()) {
        return one;
    }
    const std::size_t one = find(console);
    return one != all.size() ? one : english_index;
}

std::string read_choice(const char* const path) {
    std::FILE* const file = std::fopen(path, "rb");
    if (file == nullptr) {
        return {};
    }
    std::array<char, 16> text{};
    const std::size_t size = std::fread(text.data(), 1, text.size(), file);
    std::fclose(file);
    const std::string_view all_of_it{text.data(), size};
    const std::size_t end = std::min(all_of_it.find_first_of(" \t\r\n"), size);
    const std::string_view code = all_of_it.substr(0, end);
    return find(code) != all.size() ? std::string(code) : std::string{};
}

bool write_choice(const char* const path, const std::string_view code) {
    if (code.empty()) {
        std::FILE* const file = std::fopen(path, "rb");
        if (file == nullptr) {
            return true;
        }
        std::fclose(file);
        return std::remove(path) == 0;
    }
    std::FILE* const file = std::fopen(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(code.data(), 1, code.size(), file) == code.size() && std::fputc('\n', file) != EOF;
    return std::fclose(file) == 0 && written;
}

void start(const Table& table) {
    g_table = &table;
    g_english = starts(table.texts[english_index], table.count);
    use(g_language);
}

void use(const std::size_t language) {
    g_language = language < all.size() ? language : english_index;
    const char* const texts = g_table != nullptr && g_language != english_index ? g_table->texts[g_language] : nullptr;
    g_shown = texts != nullptr ? starts(texts, g_table->count) : std::vector<const char*>{};
}

std::size_t current() noexcept {
    return g_language;
}

const char* tr(const char* const text) noexcept {
    if (g_shown.empty()) {
        return text;
    }
    const std::size_t at = place_of(text);
    return at < g_shown.size() && *g_shown[at] != '\0' ? g_shown[at] : text;
}

std::string said(const std::string_view message) {
    if (g_shown.empty() || message.empty()) {
        return std::string(message);
    }
    if (const std::size_t at = place_of(message); at < g_shown.size()) {
        return *g_shown[at] != '\0' ? g_shown[at] : std::string(message);
    }
    // The pattern with the most of it, where more than one could be.
    std::size_t best = g_shown.size();
    std::size_t best_gap = 0;
    std::size_t best_size = 2;
    for (std::size_t index = 0; index < g_shown.size(); ++index) {
        const std::string_view pattern = g_english[index];
        const std::size_t gap = only_gap(pattern);
        if (gap == std::string_view::npos || pattern.size() <= best_size || message.size() < pattern.size() - 2U
            || !message.starts_with(pattern.substr(0, gap)) || !message.ends_with(pattern.substr(gap + 2U))) {
            continue;
        }
        const std::string_view filled = message.substr(gap, message.size() - (pattern.size() - 2U));
        if (pattern[gap + 1U] == 'u'
            && (filled.empty() || filled.find_first_not_of("0123456789") != std::string_view::npos)) {
            continue;
        }
        best = index;
        best_gap = gap;
        best_size = pattern.size();
    }
    if (best == g_shown.size()) {
        return std::string(message);
    }
    const std::string_view shown = g_shown[best];
    const std::size_t gap = only_gap(shown);
    if (gap == std::string_view::npos) {
        return std::string(message);
    }
    return std::string(shown.substr(0, gap))
        .append(message.substr(best_gap, message.size() - (best_size - 2U)))
        .append(shown.substr(gap + 2U));
}

char32_t next_code(const std::string_view text, std::size_t& at) noexcept {
    const auto byte = [&text](const std::size_t index) { return static_cast<unsigned char>(text[index]); };
    const unsigned char first = byte(at++);
    if (first < 0x80U) {
        return first;
    }
    const int more = first >= 0xF0U ? 3 : first >= 0xE0U ? 2 : first >= 0xC0U ? 1 : 0;
    if (more == 0) {
        return U'?';
    }
    char32_t code = first & (0x3FU >> static_cast<unsigned>(more));
    for (int index = 0; index < more; ++index) {
        if (at >= text.size() || (byte(at) & 0xC0U) != 0x80U) {
            return U'?';
        }
        code = (code << 6U) | (byte(at++) & 0x3FU);
    }
    return code;
}

std::vector<std::string> wrap(
    const std::string_view text, const float width, const std::function<float(std::string_view)>& measure) {
    constexpr std::size_t none = std::string_view::npos;
    std::vector<std::string> lines;
    std::size_t start = 0;     // of the line
    std::size_t end = none;    // where it can end, past its last word
    std::size_t next = 0;      // and where the next one would start
    float used = 0.0F;         // from start
    float used_to_next = 0.0F;
    char32_t before = 0;
    const auto close = [&](const std::size_t to, const std::size_t from) {
        lines.emplace_back(text.substr(start, to - start));
        start = from;
        end = none;
    };
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t here = at;
        const char32_t code = next_code(text, at);
        if (code == U'\n') {
            const std::size_t last = text.find_last_not_of(' ', here == 0 ? 0 : here - 1U);
            close(here == start || last == none || last < start ? start : last + 1U, at);
            used = 0.0F;
            before = 0;
            continue;
        }
        const float wide = measure(text.substr(here, at - here));
        if (code == U' ') {
            if (here == start) {
                start = at;
                continue;
            }
            used += wide;
            std::size_t ahead = at;
            const char32_t after = ahead < text.size() ? next_code(text, ahead) : U'\0';
            if (before == U' ' ? end != none : before != U'«' && !in(U":;!?%»", after)) {
                end = before == U' ' ? end : here;
                next = at;
                used_to_next = used;
            }
            before = code;
            continue;
        }
        if (before != 0 && before != U' ' && can_break(before, code)) {
            end = here;
            next = here;
            used_to_next = used;
        }
        if (used + wide > width && end != none) {
            close(end, next);
            used -= used_to_next;
        }
        if (used + wide > width && here > start) {
            close(here, here);
            used = 0.0F;
        }
        used += wide;
        before = code;
    }
    if (start < text.size()) {
        const std::size_t last = text.find_last_not_of(' ');
        if (last != none && last >= start) {
            close(last + 1U, text.size());
        }
    }
    return lines;
}

std::size_t columns(const std::string_view text) noexcept {
    std::size_t out = 0;
    for (std::size_t at = 0; at < text.size();) {
        const char32_t code = next_code(text, at);
        out += without_spaces(code) || (code >= 0x1100U && code < 0x1200U) || (code >= 0x3130U && code < 0x3190U)
                || (code >= 0xAC00U && code < 0xD7A4U)
            ? 2U
            : 1U;
    }
    return out;
}

} // namespace lsfg::language
