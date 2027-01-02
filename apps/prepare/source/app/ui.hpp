// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The app's pages. Each frame reads the input and draws all of it again.

#include "host.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

class App {
public:
    explicit App(Host& host) : host_(host) {}

    void frame(const Input& input, Canvas& canvas);
    // Saves what is still waiting to be: before the app closes.
    void leave();
    [[nodiscard]] bool wants_exit() const noexcept {
        return exit_;
    }

    enum class Page : std::uint8_t { home, games, game, shaders, update, languages, help, community, culture };
    // Straight to a page, as if chosen.
    void open(Page page);
    void open_game(std::uint64_t id);
    // The profiles shared for a game, or for all of them with 0.
    void open_community(std::uint64_t id);
    [[nodiscard]] Page page() const noexcept {
        return page_;
    }

private:
    struct Hint {
        const char* button;
        const char* text;
    };
    struct Question {
        std::string title;
        std::string text;
        std::string yes;
        std::function<void()> act;
        bool chosen{};
    };

    void home();
    void games();
    void game();
    void shaders();
    void update();
    void languages();
    void help();
    void community_page();  // these two in pages.cpp
    void culture();

    // Pieces of a page.
    void background();
    void header(std::string_view title, std::string_view below);
    void hints(std::initializer_list<Hint> list, std::string_view left = {});
    float button_mark(float x, float y, std::string_view name, Colour ink, Colour paper);
    [[nodiscard]] float fit(std::string_view text, float most, float least, float width);
    void follow(int cursor);
    [[nodiscard]] float share(int index) const noexcept;
    float grow(std::size_t which, bool on);
    void light(Rect box);
    void row_cell(float x, float y, float size, float chosen, Cell::Tone tone, float bud);
    void on_off(float right, float middle, bool on, float chosen);
    void frames(Rect box, float part);
    void check_mark(float x, float y, bool good, bool pending);
    void big_button(Rect box, std::string_view text, bool focused, bool enabled);
    void icon(int which, float x, float y, float size, Colour colour);
    void scroll_bar(Rect area, float content, float at);
    void question();
    void toast();
    void preview_pane(Rect box, const Option* option);
    void option_row(const Option& option, Rect box, int index);
    void option_text(Rect box, const Option& option);
    void shared_text(Rect box, const community::Shared& shared, bool installed);
    // How far a profile is to be trusted, with its right side at x: its width.
    float trust_mark(float x, float y, community::Trust trust);

    [[nodiscard]] bool pressed(Rect box) const noexcept;
    void move(int& cursor, int count, bool back, bool forward);
    void go(Page page);
    void say(std::string text, bool good = true);
    void ask(std::string title, std::string text, std::string yes, std::function<void()> act);
    void changed();
    void save_now();
    [[nodiscard]] const Game* game_by(std::uint64_t id) const noexcept;
    [[nodiscard]] PreviewAsk ask_for(Example example, bool docked) const;

    Host& host_;
    Canvas* canvas_{};
    Input in_{};
    double time_{};

    Page page_{Page::home};
    float page_age_{1.0F};
    bool exit_{};

    int home_cursor_{};
    int games_cursor_{};
    bool games_on_only_{};
    float games_scroll_{};
    float games_to_{};  // where it is going
    std::array<float, 2> games_at_{};
    std::uint64_t peek_id_{};  // the game whose profile peek_ is
    Values peek_{};
    bool peek_readable_{true};

    std::uint64_t game_id_{};
    Values values_{};
    bool readable_{true};
    bool unsaved_{};
    float save_in_{};
    int group_{};
    std::array<int, 8> group_cursor_{};
    std::array<int, example_count> zoom_{0, 0, 2, 2, 2};
    bool frozen_{};
    int screen_choice_{-1};  // -1: the console's own; 0 handheld, 1 TV
    scene::View view_{};

    float notes_scroll_{};
    bool saltynx_too_{true};
    int update_cursor_{};
    std::string notes_of_;
    std::vector<Note> notes_;
    int language_cursor_{};
    int help_cursor_{};

    std::uint64_t community_of_{};  // the game whose profiles are shown, 0 for all
    bool community_all_{};          // those of games that are not here too
    int community_cursor_{};
    float community_scroll_{};
    std::shared_ptr<const community::List> community_list_;
    std::vector<const community::Shared*> community_rows_;
    std::array<unsigned, 2> community_counts_{};
    std::size_t community_games_{};
    bool community_fresh_{true};
    bool community_aside_{};  // the game's own is kept
    const community::Shared* community_read_{};
    Values community_values_{};
    int culture_cursor_{};

    // What is chosen, on its way from the last one.
    float focus_at_{};
    float focus_age_{};
    int focus_of_{};
    bool focus_fresh_{true};
    std::array<float, 16> grown_{};
    bool grown_fresh_{true};
    std::optional<Question> question_;
    std::string toast_;
    bool toast_good_{true};
    float toast_left_{};
};

} // namespace leaven::app
