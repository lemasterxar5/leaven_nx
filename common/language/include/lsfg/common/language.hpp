// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The language the app and the overlay are shown in. Both are written in
// English and ask here for each text when they show it: tr("Off"). The
// translations are in their texts/ folders, one .po file a language, which
// scripts/language-tables.py makes into a Table. What a file lacks is shown
// in English.

#include <array>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lsfg::language {

struct Language {
    std::string_view code;  // its .po file's name, and how the choice is kept
    const char* name;       // in itself
};

// English first: the one the texts are written in. The rest are the most
// spoken of those the console's own fonts can write.
inline constexpr std::array<Language, 10> all{{
    {"en", "English"},
    {"es", "Español"},
    {"pt", "Português"},
    {"fr", "Français"},
    {"de", "Deutsch"},
    {"it", "Italiano"},
    {"ru", "Русский"},
    {"zh", "简体中文"},
    {"ja", "日本語"},
    {"ko", "한국어"},
}};
inline constexpr std::size_t english_index = 0;

// Every text in English, in strcmp's order, and in each language in that
// same order, a zero after each one. Empty: not translated.
struct Table {
    std::size_t count{};
    std::array<const char*, all.size()> texts{};
};

// The app writes the choice here and the overlay reads it: a language's code.
// No file, or anything else in it: the console's language.
inline constexpr const char* choice_file = "sdmc:/switch/leaven_nx/language.txt";

// The language of a code, the console's too ("es-419", "zh-Hans"): its place
// in all, or all.size().
[[nodiscard]] std::size_t find(std::string_view code) noexcept;
// What was chosen if it is one of these, or the console's, or English.
[[nodiscard]] std::size_t pick(std::string_view chosen, std::string_view console) noexcept;

// The code in the file, empty when none was chosen.
[[nodiscard]] std::string read_choice(const char* path);
// An empty code takes the choice away.
[[nodiscard]] bool write_choice(const char* path, std::string_view code);

// The texts to look in, which must outlive their use, and the language of
// all to show them in from now on. Not while another thread asks for texts.
void start(const Table& table);
void use(std::size_t language);
[[nodiscard]] std::size_t current() noexcept;

// The text in the language in use, or itself when there is no translation.
[[nodiscard]] const char* tr(const char* text) noexcept;

// For a text kept in English until it is shown, by tr() or said(): it goes
// to a log too, or the language can change before. It only marks it for the
// script.
[[nodiscard]] constexpr const char* english(const char* const text) noexcept {
    return text;
}
// A message that arrives already made, in the language in use: one of the
// texts, or one of them with its only %s or %u filled in.
[[nodiscard]] std::string said(std::string_view message);

// printf's, to a string as long as it takes.
template <typename... Args>
[[nodiscard]] std::string format(const char* const pattern, const Args... args) {
    const int size = std::snprintf(nullptr, 0, pattern, args...);
    std::string out(size > 0 ? static_cast<std::size_t>(size) : 0U, '\0');
    std::snprintf(out.data(), out.size() + 1U, pattern, args...);
    return out;
}

// ---- lines --------------------------------------------------------------------

// The next character of text from at, which moves past it.
[[nodiscard]] char32_t next_code(std::string_view text, std::size_t& at) noexcept;

// text in lines no wider than width, by what measure says a character takes.
// It breaks at spaces, and between the characters of Chinese and Japanese,
// which have none; a word wider than the line is cut where it has to be.
[[nodiscard]] std::vector<std::string> wrap(
    std::string_view text, float width, const std::function<float(std::string_view)>& measure);

// How many letters wide a text is, about: those of Chinese, Japanese and
// Korean count as two.
[[nodiscard]] std::size_t columns(std::string_view text) noexcept;

} // namespace lsfg::language
