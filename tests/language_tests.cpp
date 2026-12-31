// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The language the app and the overlay are shown in: how it is chosen and
// kept, the texts of the real tables, and lines cut to a width.

#include <lsfg/common/language.hpp>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <vector>

const lsfg::language::Table& app_texts() noexcept;
const lsfg::language::Table& overlay_texts() noexcept;

namespace {

namespace language = lsfg::language;

int g_failures = 0;

void require(const bool condition, const std::string& what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

void require_same(const std::string_view got, const std::string_view wanted, const std::string& what) {
    require(got == wanted, what + ": \"" + std::string(got) + "\", not \"" + std::string(wanted) + "\"");
}

void choosing() {
    require(language::find("en") == language::english_index, "English is the first");
    require(language::all[language::find("es-419")].code == "es", "the console's Spanish of America");
    require(language::all[language::find("zh-Hans")].code == "zh", "the console's Chinese");
    require(language::find("nl") == language::all.size() && language::find("") == language::all.size(), "none of these");
    require(language::pick("ja", "es") == language::find("ja"), "what was chosen goes first");
    require(language::pick("", "fr-CA") == language::find("fr"), "the console's when nothing was");
    require(language::pick("xx", "nl") == language::english_index, "English when it is neither");

    std::random_device random;
    const std::filesystem::path file
        = std::filesystem::temp_directory_path() / ("leaven_nx-language-" + std::to_string(random()));
    const std::string path = file.string();
    require(language::read_choice(path.c_str()).empty(), "no file: nothing was chosen");
    require(language::write_choice(path.c_str(), ""), "taking away what is not there");
    require(language::write_choice(path.c_str(), "ko") && language::read_choice(path.c_str()) == "ko", "a choice is kept");
    require(language::write_choice(path.c_str(), "") && !std::filesystem::exists(file), "and taken away");
    const auto written = [&](const char* const text) {
        std::FILE* const out = std::fopen(path.c_str(), "wb");
        std::fputs(text, out);
        std::fclose(out);
        return language::read_choice(path.c_str());
    };
    require(written("es\r\n") == "es" && written("de") == "de", "one written by hand");
    require(written("").empty() && written("klingon\n").empty() && written("es and a lot more than fits").size() == 2U,
        "one that says something else");
    std::filesystem::remove(file);
}

// Every text of a table, in every language, is found by its English.
void table(const language::Table& texts, const std::string& name) {
    language::start(texts);
    require(texts.count > 100U, name + " has its texts");
    for (std::size_t each = 0; each < language::all.size(); ++each) {
        language::use(each);
        const char* wanted = texts.texts[each];
        const char* text = texts.texts[language::english_index];
        for (std::size_t index = 0; index < texts.count; ++index) {
            const std::string what = name + " / " + std::string(language::all[each].code) + " / " + text;
            require_same(language::tr(text), *wanted != '\0' ? wanted : text, what);
            require_same(language::said(text), language::tr(text), what + ", said");
            wanted += std::strlen(wanted) + 1U;
            text += std::strlen(text) + 1U;
        }
        require_same(language::tr("no table has this"), "no table has this", name);
    }
    language::use(language::english_index);
}

void messages() {
    static constexpr char english[] = "%u MB\0%u of %u\0Done\0It failed: %s\0It failed: %s.\0Left alone\0";
    static constexpr char spanish[] = "%u megas\0%u de %u\0Hecho\0No pudo ser: %s\0No pudo ser: %s.\0\0";
    language::Table made{6, {}};
    made.texts[0] = english;
    made.texts[1] = spanish;
    language::start(made);
    language::use(1);
    require(language::current() == 1U, "the language in use");
    require_same(language::tr("Done"), "Hecho", "a text");
    require_same(language::tr("Left alone"), "Left alone", "one not translated");
    require_same(language::said("12 MB"), "12 megas", "a number filled in");
    require_same(language::said("some MB"), "some MB", "what is not a number");
    require_same(language::said("It failed: no card"), "No pudo ser: no card", "a word filled in");
    require_same(language::said("It failed: no card."), "No pudo ser: no card.", "the pattern with the most of it");
    require_same(language::said("3 of 8"), "3 of 8", "two values are nobody's to guess");
    require_same(language::said(""), "", "nothing");
    language::use(2);
    require_same(language::tr("Done"), "Done", "a language with no texts");
    language::use(99);
    require(language::current() == language::english_index, "a language that is not there");
    require_same(language::format("%s, %u Hz", "docked", 120U), "docked, 120 Hz", "values");
}

void lines() {
    const auto letters = [](const std::string_view letter) { return letter.size() >= 3U ? 2.0F : 1.0F; };
    const auto wrapped = [&](const std::string_view text, const float width) {
        std::string out;
        for (const std::string& line : language::wrap(text, width, letters)) {
            out.append(out.empty() ? "" : "|").append(line);
        }
        return out;
    };
    require_same(wrapped("one two three", 7), "one two|three", "at the spaces");
    require_same(wrapped("one two three", 100), "one two three", "all in one");
    require_same(wrapped("one\n\ntwo", 7), "one||two", "an empty line is kept");
    require_same(wrapped("unbreakable", 5), "unbre|akabl|e", "a word wider than the line");
    require_same(wrapped("a unbreakable", 5), "a|unbre|akabl|e", "and after another");
    require_same(wrapped("", 5), "", "nothing");
    require_same(wrapped("游戏的画面，很好", 10), "游戏的画|面，很好", "Chinese, and no comma at the start");
    require_same(wrapped("这个（好）", 6), "这个|（好）", "no opening bracket at the end");
    require_same(wrapped("ゲームデータ", 8), "ゲーム|データ", "Japanese, and no long mark at the start");
    require_same(wrapped("프레임 생성 켬", 11), "프레임 생성|켬", "Korean, only at the spaces");
    require_same(wrapped("trois mots : oui", 11), "trois|mots : oui", "French, with its colon");
    require_same(wrapped("dit « non » ici", 9), "dit|« non »|ici", "and its quotes");
    require(language::columns("Off") == 3U && language::columns("关") == 2U && language::columns("프레임") == 6U
            && language::columns("Выкл") == 4U,
        "how wide it is");
}

} // namespace

int main() {
    choosing();
    table(app_texts(), "app");
    table(overlay_texts(), "overlay");
    messages();
    lines();
    if (g_failures == 0) {
        std::printf("language tests passed\n");
    }
    return g_failures == 0 ? 0 : 1;
}
