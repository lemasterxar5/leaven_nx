// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui.hpp"

#include "help.hpp"

#include <lsfg/common/language.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace leaven::app {
namespace {

namespace language = lsfg::language;
using language::format;
using language::said;
using language::tr;

constexpr Colour night{0x0B, 0x0C, 0x0F};
constexpr Colour deep{0x05, 0x06, 0x08};
constexpr Colour panel{0x14, 0x16, 0x1A};
constexpr Colour raised{0x1F, 0x22, 0x29};
constexpr Colour line{0x2C, 0x30, 0x38};
constexpr Colour ink{0xF1, 0xF2, 0xF5};
constexpr Colour soft{0xA8, 0xAE, 0xBA};
constexpr Colour faint{0x76, 0x7D, 0x8A};
constexpr Colour accent{0x8C, 0xC8, 0xFF};
constexpr Colour on_accent{0x06, 0x12, 0x1E};
constexpr Colour warn{0xE9, 0xC1, 0x7B};
constexpr Colour good{0x7F, 0xD1, 0xA0};
constexpr Colour bad{0xFF, 0x91, 0x7C};

constexpr float edge = 56.0F;
constexpr float foot = 664.0F;

} // namespace

// ---- input and small things --------------------------------------------------

bool App::pressed(const Rect box) const noexcept {
    return in_.tapped && !question_ && box.has(in_.touch_x, in_.touch_y);
}

void App::move(int& cursor, const int count, const bool back, const bool forward) {
    if (count <= 0) {
        cursor = 0;
        return;
    }
    cursor = std::clamp(cursor, 0, count - 1);
    if (back) {
        cursor = cursor == 0 ? count - 1 : cursor - 1;
    }
    if (forward) {
        cursor = cursor == count - 1 ? 0 : cursor + 1;
    }
}

void App::go(const Page page) {
    save_now();
    page_ = page;
    page_age_ = 0.0F;
    focus_jump_ = 0.0F;
    focus_ = {};
    frozen_ = false;
    view_ = {};
}

void App::open(const Page page) {
    if (page == Page::help) {
        help_cursor_ = 0;
    }
    if (page == Page::languages) {
        const std::size_t chosen = language::find(host_.language());
        language_cursor_ = chosen == language::all.size() ? 0 : static_cast<int>(chosen) + 1;
    }
    if (page == Page::update) {
        notes_scroll_ = 0.0F;
        update_cursor_ = 0;
        if (host_.update_work().state == UpdateWork::State::idle || host_.update_work().state == UpdateWork::State::failed) {
            host_.check_update();
        }
    }
    go(page);
}

void App::open_game(const std::uint64_t id) {
    go(Page::game);
    game_id_ = id;
    values_ = Values{};
    readable_ = host_.load(id, values_);
    unsaved_ = false;
    group_ = 0;
    group_cursor_.fill(0);
    screen_choice_ = -1;
}

void App::say(std::string text, const bool fine) {
    toast_ = std::move(text);
    toast_good_ = fine;
    toast_left_ = 3.2F;
}

void App::ask(std::string title, std::string text, std::string yes, std::function<void()> act) {
    question_ = Question{std::move(title), std::move(text), std::move(yes), std::move(act), false};
}

void App::changed() {
    unsaved_ = true;
    save_in_ = 0.7F;
}

void App::save_now() {
    if (!unsaved_) {
        return;
    }
    unsaved_ = false;
    if (!host_.save(game_id_, values_)) {
        say(tr("This could not be saved to the card"), false);
    }
}

void App::leave() {
    save_now();
}

const Game* App::game_by(const std::uint64_t id) const noexcept {
    const auto& all = host_.games();
    const auto found = std::find_if(all.begin(), all.end(), [id](const Game& g) { return g.id == id; });
    return found == all.end() ? nullptr : &*found;
}

PreviewAsk App::ask_for(const Example example, const bool docked) const {
    PreviewAsk ask;
    ask.wanted = true;
    ask.example = example;
    ask.docked = docked;
    ask.settings = values_.control;
    ask.view = view_;
    ask.frozen = frozen_;
    return ask;
}

// ---- pieces ------------------------------------------------------------------

void App::background(const bool picture) {
    canvas_->fade(1.0F, 0.0F);
    canvas_->fill({0, 0, screen_width, screen_height}, 0, night, deep);
    if (picture) {
        canvas_->image(textures::with, {0, 0, screen_width, screen_height}, {0, 0, 1, 1}, 0);
    }
    const float age = std::min(1.0F, page_age_ / 0.16F);
    canvas_->fade(age, (1.0F - age) * 10.0F);
}

float App::button_mark(const float x, const float y, const std::string_view name, const Colour letters, const Colour paper) {
    const float width = name.size() == 1U ? 24.0F : 14.0F + 10.5F * static_cast<float>(name.size());
    canvas_->fill({x, y, width, 24.0F}, 12.0F, paper);
    canvas_->text(x + width * 0.5F, y + 1.5F, 15.0F, name, letters, Align::centre, true);
    return width;
}

void App::hints(const std::initializer_list<Hint> list, const std::string_view left) {
    canvas_->fill({edge, foot, screen_width - 2.0F * edge, 1.0F}, 0, line);
    float x = screen_width - edge;
    for (auto at = std::rbegin(list); at != std::rend(list); ++at) {
        const float wide = canvas_->font().width(17.0F, at->text);
        const std::string_view button = at->button;
        const float mark = button.size() == 1U ? 24.0F : 14.0F + 10.5F * static_cast<float>(button.size());
        x -= wide;
        canvas_->text(x, foot + 17.0F, 17.0F, at->text, soft);
        x -= mark + 8.0F;
        button_mark(x, foot + 16.0F, button, night, soft);
        x -= 24.0F;
    }
    if (!left.empty()) {
        canvas_->text_in(edge, foot + 17.0F, 17.0F, std::max(60.0F, x - edge), left, faint);
    }
}

void App::header(const std::string_view title, const std::string_view below) {
    canvas_->text_in(edge, 26.0F, 30.0F, 900.0F, title, ink, true);
    if (!below.empty()) {
        canvas_->text_in(edge, 66.0F, 17.0F, 1100.0F, below, soft);
    }
}

// The box around what is chosen, which slides from one to the next.
void App::focus_box(const Rect box, const float radius) {
    if (focus_.w == 0.0F) {
        focus_ = box;
    }
    const float step = 1.0F - std::exp(-in_.seconds * 26.0F);
    focus_.x += (box.x - focus_.x) * step;
    focus_.y += (box.y - focus_.y) * step;
    focus_.w += (box.w - focus_.w) * step;
    focus_.h += (box.h - focus_.h) * step;
    focus_drawn_ = true;
    const float pulse = 0.82F + 0.18F * static_cast<float>(std::sin(time_ * 4.2));
    canvas_->stroke(focus_.inset(-3.0F), radius + 3.0F, 3.0F, accent.alpha(pulse));
}

void App::switch_mark(const float right, const float middle, const bool on, const bool focused) {
    const Rect box{right - 58.0F, middle - 15.0F, 58.0F, 30.0F};
    canvas_->fill(box, 15.0F, on ? accent : Colour{0x3A, 0x3F, 0x49});
    canvas_->fill({on ? box.x + 31.0F : box.x + 3.0F, box.y + 3.0F, 24.0F, 24.0F}, 12.0F, on ? on_accent : soft);
    canvas_->text(box.x - 12.0F, middle - 13.0F, 19.0F, on ? tr("On") : tr("Off"), on ? accent : focused ? soft : faint, Align::right);
}

void App::check_mark(const float x, const float y, const bool fine, const bool pending) {
    const Colour colour = fine ? good : pending ? warn : bad;
    canvas_->fill({x, y, 18.0F, 18.0F}, 9.0F, colour);
    if (fine) {
        const auto stroke = [&](const float x0, const float y0, const float x1, const float y1) {
            const float dx = x1 - x0;
            const float dy = y1 - y0;
            const float length = std::sqrt(dx * dx + dy * dy);
            const float nx = -dy / length * 1.2F;
            const float ny = dx / length * 1.2F;
            canvas_->triangle(x0 - nx, y0 - ny, x1 - nx, y1 - ny, x1 + nx, y1 + ny, night);
            canvas_->triangle(x0 - nx, y0 - ny, x1 + nx, y1 + ny, x0 + nx, y0 + ny, night);
        };
        stroke(x + 4.6F, y + 9.2F, x + 8.0F, y + 12.6F);
        stroke(x + 7.6F, y + 12.8F, x + 13.6F, y + 5.8F);
    } else {
        canvas_->fill({x + 8.0F, y + 4.0F, 2.2F, 6.6F}, 1.0F, night);
        canvas_->fill({x + 7.9F, y + 12.0F, 2.4F, 2.4F}, 1.2F, night);
    }
}

void App::big_button(const Rect box, const std::string_view text, const bool focused, const bool enabled) {
    canvas_->fill(box, 12.0F, enabled ? accent : raised);
    canvas_->text(box.x + box.w * 0.5F, box.y + box.h * 0.5F - 15.0F, 21.0F, text, enabled ? on_accent : faint, Align::centre, true);
    if (focused) {
        focus_box(box, 12.0F);
    }
}

void App::bar(const Rect box, const float part, const Colour colour) {
    canvas_->fill(box, box.h * 0.5F, raised);
    const float width = box.w * std::clamp(part, 0.0F, 1.0F);
    if (width > 1.0F) {
        canvas_->fill({box.x, box.y, std::max(width, box.h), box.h}, box.h * 0.5F, colour);
    }
}

void App::scroll_bar(const Rect area, const float content, const float at) {
    if (content <= area.h) {
        return;
    }
    const float length = std::max(40.0F, area.h * area.h / content);
    canvas_->fill({area.x + area.w - 5.0F, area.y + (area.h - length) * at / (content - area.h), 5.0F, length}, 2.5F, line);
}

// 0 games, 1 shaders, 2 update, 3 power, 4 languages, 5 help.
void App::icon(const int which, const float x, const float y, const float s, const Colour colour) {
    const float m = s * 0.5F;
    switch (which) {
    case 0:
        canvas_->stroke({x, y + s * 0.14F, s, s * 0.72F}, s * 0.30F, s * 0.085F, colour);
        canvas_->fill({x + s * 0.20F, y + m - s * 0.045F, s * 0.26F, s * 0.09F}, 1.0F, colour);
        canvas_->fill({x + s * 0.285F, y + m - s * 0.13F, s * 0.09F, s * 0.26F}, 1.0F, colour);
        canvas_->fill({x + s * 0.60F, y + s * 0.50F, s * 0.12F, s * 0.12F}, s * 0.06F, colour);
        canvas_->fill({x + s * 0.72F, y + s * 0.38F, s * 0.12F, s * 0.12F}, s * 0.06F, colour);
        break;
    case 1:
        for (int layer = 2; layer >= 0; --layer) {
            const float at = y + s * (0.32F + 0.19F * static_cast<float>(layer));
            const Colour tone = colour.alpha(1.0F - 0.30F * static_cast<float>(layer));
            canvas_->triangle(x + s * 0.06F, at, x + m, at - s * 0.24F, x + s * 0.94F, at, tone);
            canvas_->triangle(x + s * 0.06F, at, x + m, at + s * 0.24F, x + s * 0.94F, at, tone);
        }
        break;
    case 2:
        canvas_->fill({x + m - s * 0.055F, y + s * 0.10F, s * 0.11F, s * 0.44F}, 1.0F, colour);
        canvas_->triangle(x + s * 0.24F, y + s * 0.44F, x + s * 0.76F, y + s * 0.44F, x + m, y + s * 0.72F, colour);
        canvas_->fill({x + s * 0.12F, y + s * 0.82F, s * 0.76F, s * 0.09F}, s * 0.045F, colour);
        break;
    case 3:
        canvas_->stroke({x + s * 0.08F, y + s * 0.08F, s * 0.84F, s * 0.84F}, m, s * 0.095F, colour);
        canvas_->fill({x + m - s * 0.05F, y + s * 0.26F, s * 0.10F, s * 0.30F}, s * 0.05F, colour);
        break;
    case 4: {
        // A globe: its outline, the equator and one meridian on each side.
        const float r = s * 0.42F;
        const float cx = x + m;
        const float cy = y + m;
        canvas_->stroke({cx - r, cy - r, 2.0F * r, 2.0F * r}, r, s * 0.075F, colour);
        canvas_->fill({cx - r, cy - s * 0.035F, 2.0F * r, s * 0.07F}, 0, colour);
        canvas_->stroke({cx - r * 0.5F, cy - r, r, 2.0F * r}, r * 0.5F, s * 0.07F, colour);
        break;
    }
    default:
        canvas_->stroke({x + s * 0.06F, y + s * 0.06F, s * 0.88F, s * 0.88F}, m, s * 0.085F, colour);
        canvas_->text(x + m, y + m - s * 0.365F, s * 0.56F, "?", colour, Align::centre, true);
        break;
    }
}

void App::question() {
    if (!question_) {
        return;
    }
    Question& now = *question_;
    canvas_->fade(1.0F, 0.0F);
    canvas_->fill({0, 0, screen_width, screen_height}, 0, deep.alpha(0.78F));
    constexpr float width = 680.0F;
    const std::vector<std::string> lines = canvas_->wrap(19.0F, now.text, width - 72.0F);
    const float height = 176.0F + 27.0F * static_cast<float>(lines.size());
    const Rect box{(screen_width - width) * 0.5F, (screen_height - height) * 0.5F, width, height};
    canvas_->shadow(box, 18.0F, 30.0F, Colour{0, 0, 0, 150});
    canvas_->fill(box, 18.0F, panel);
    canvas_->text_in(box.x + 36.0F, box.y + 28.0F, 24.0F, width - 72.0F, now.title, ink, true);
    float y = box.y + 72.0F;
    for (const std::string& text : lines) {
        canvas_->text(box.x + 36.0F, y, 19.0F, text, soft);
        y += 27.0F;
    }
    const Rect no{box.x + 36.0F, box.y + height - 78.0F, 292.0F, 50.0F};
    const Rect yes{box.x + width - 328.0F, box.y + height - 78.0F, 292.0F, 50.0F};
    const auto draw = [this](const Rect where, const std::string_view text, const bool chosen) {
        canvas_->fill(where, 12.0F, chosen ? accent : raised);
        canvas_->text(where.x + where.w * 0.5F, where.y + 11.0F, 20.0F, text, chosen ? on_accent : ink, Align::centre, true);
    };
    draw(no, tr("Cancel"), !now.chosen);
    draw(yes, now.yes, now.chosen);
    if (in_.left || in_.right) {
        now.chosen = !now.chosen;
    }
    const bool on_yes = in_.tapped && yes.has(in_.touch_x, in_.touch_y);
    const bool on_no = in_.tapped && no.has(in_.touch_x, in_.touch_y);
    if (in_.b || on_no || (in_.a && !now.chosen)) {
        question_.reset();
    } else if (on_yes || in_.a) {
        const std::function<void()> act = std::move(now.act);
        question_.reset();
        act();
    }
}

void App::toast() {
    if (toast_left_ <= 0.0F) {
        return;
    }
    toast_left_ -= in_.seconds;
    canvas_->fade(std::clamp(toast_left_ / 0.25F, 0.0F, 1.0F), 0.0F);
    const float width = std::min(canvas_->font().width(19.0F, toast_) + 78.0F, 1000.0F);
    const Rect box{(screen_width - width) * 0.5F, 596.0F, width, 48.0F};
    canvas_->shadow(box, 24.0F, 16.0F, Colour{0, 0, 0, 130});
    canvas_->fill(box, 24.0F, raised);
    check_mark(box.x + 22.0F, box.y + 15.0F, toast_good_, false);
    canvas_->text_in(box.x + 52.0F, box.y + 11.0F, 19.0F, width - 74.0F, toast_, ink);
}

// ---- the frame ----------------------------------------------------------------

void App::frame(const Input& input, Canvas& canvas) {
    canvas_ = &canvas;
    in_ = input;
    time_ += input.seconds;
    page_age_ += input.seconds;
    canvas.begin();
    if (unsaved_ && (save_in_ -= input.seconds) <= 0.0F) {
        save_now();
    }
    // A question takes every button.
    const Input whole = in_;
    const bool asked = question_.has_value();
    if (asked) {
        in_ = Input{};
        in_.seconds = whole.seconds;
    }
    focus_drawn_ = false;
    switch (page_) {
    case Page::home: home(); break;
    case Page::games: games(); break;
    case Page::game: game(); break;
    case Page::shaders: shaders(); break;
    case Page::update: update(); break;
    case Page::languages: languages(); break;
    case Page::help: help(); break;
    }
    if (!focus_drawn_) {
        focus_ = {};
    }
    // The button that brought a question does not answer it.
    in_ = asked ? whole : Input{};
    in_.seconds = whole.seconds;
    question();
    toast();
}

// ---- home ------------------------------------------------------------------------

void App::home() {
    const Health& health = host_.health();
    const PreviewState& shown = host_.preview_state();
    values_ = Values{};
    PreviewAsk wanted = ask_for(Example::motion, host_.docked());
    wanted.view.shift = 0.40F;
    host_.preview(wanted);

    background(shown.ready);
    // One picture in two halves: what crosses it goes from one to the other.
    constexpr float split = 900.0F;
    if (shown.ready && shown.generated) {
        canvas_->image(textures::without, {0, 0, split, screen_height}, {0, 0, split / screen_width, 1}, 0);
        canvas_->fill({split - 1.0F, 0, 2.0F, screen_height}, 0, ink.alpha(0.55F));
        const auto label = [this](const float centre, const std::string_view text, const bool mine) {
            const float wide = canvas_->font().width(18.0F, text) + 32.0F;
            canvas_->fill({centre - wide * 0.5F, 44.0F, wide, 34.0F}, 17.0F, mine ? accent : night.alpha(0.86F));
            canvas_->text(centre, 49.5F, 18.0F, text, mine ? on_accent : ink, Align::centre);
        };
        label(split - 110.0F, "30 fps", false);
        label(split + 150.0F, tr("30 + 30 generated"), true);
    }
    if (shown.ready) {
        canvas_->fill_across({0, 0, 470, screen_height}, night.alpha(0.96F), night.alpha(0.88F));
        canvas_->fill_across({470, 0, 330, screen_height}, night.alpha(0.88F), night.alpha(0.0F));
        canvas_->fill({0, 540, screen_width, 100}, 0, night.alpha(0.0F), night.alpha(0.94F));
        canvas_->fill({0, 640, screen_width, 80}, 0, night.alpha(0.94F));
    }
    canvas_->text(edge, 40.0F, 46.0F, "leaven_nx", ink, Align::left, true);
    canvas_->text(edge, 102.0F, 18.0F, tr("Smoother and sharper games on your Switch"), soft);

    // What is missing, in the order it has to be put right.
    std::string next;
    if (!health.saltynx) {
        next = tr("SaltyNX is missing: open Update to install it");
    } else if (!health.plugin) {
        next = tr("The plugin is missing: open Update to install it");
    } else if (health.prepared == 0 && !health.dll) {
        next = tr("Next: copy your Lossless.dll to /switch/leaven_nx/");
    } else if (health.prepared == 0) {
        next = tr("Next: prepare the shaders, just once");
    } else if (!health.saltynx_running) {
        next = tr("SaltyNX is not running: restart the console");
    }

    const auto& games = host_.games();
    const auto on = static_cast<unsigned>(std::count_if(games.begin(), games.end(), [](const Game& g) { return g.generating; }));
    std::string about_games = host_.games_loading() ? tr("Looking for your games...") : games.empty() ? tr("No games found")
        : on == 0 ? format(tr("%u games, none with Frame Generation on yet"), static_cast<unsigned>(games.size()))
                  : format(tr("%u games, %u with Frame Generation on"), static_cast<unsigned>(games.size()), on);
    const std::string about_shaders = health.prepared >= Health::configurations ? tr("Ready")
        : health.prepared != 0 ? format(tr("%u of %u prepared"), health.prepared, Health::configurations)
        : health.dll           ? tr("Your Lossless.dll is here: ready to prepare")
                               : tr("Your own Lossless.dll is needed");
    struct Entry {
        int icon;
        const char* title;
        std::string text;
    };
    const std::array<Entry, 6> entries{{
        {0, tr("Games"), about_games},
        {1, tr("Prepare LSFG shaders"), about_shaders},
        {2, tr("Update"), format(tr("Version %s"), host_.version())},
        {3, tr("Plugin"), !health.plugin ? tr("Not on the card") : health.plugin_on ? tr("On, as you chose in each game") : tr("Off in every game")},
        {4, tr("Language"), language::all[language::current()].name},
        {5, tr("Help"), tr("What to do when something goes wrong")},
    }};
    float y = 148.0F;
    if (!next.empty()) {
        const Rect box{edge, y, 520.0F, 42.0F};
        canvas_->fill(box, 10.0F, warn.alpha(0.16F));
        canvas_->fill({box.x, box.y, 4.0F, box.h}, 2.0F, warn);
        canvas_->text_in(box.x + 18.0F, box.y + 9.0F, 18.0F, box.w - 30.0F, next, warn);
    }
    y = 202.0F;
    move(home_cursor_, static_cast<int>(entries.size()), in_.up, in_.down);
    int chosen = in_.a ? home_cursor_ : -1;
    for (int index = 0; index < static_cast<int>(entries.size()); ++index) {
        const Entry& entry = entries[static_cast<std::size_t>(index)];
        const Rect box{edge, y, 520.0F, 68.0F};
        const bool focused = index == home_cursor_;
        if (pressed(box)) {
            home_cursor_ = index;
            chosen = index;
        }
        canvas_->fill(box, 14.0F, focused ? raised : panel.alpha(0.86F));
        icon(entry.icon, box.x + 22.0F, box.y + 18.0F, 32.0F, focused ? accent : soft);
        canvas_->text(box.x + 76.0F, box.y + 8.0F, 21.0F, entry.title, ink, Align::left, true);
        const float room = index == 3 && health.plugin ? 300.0F : 420.0F;
        canvas_->text_in(box.x + 76.0F, box.y + 37.0F, 16.5F, room, entry.text, soft);
        if (index == 3 && health.plugin) {
            switch_mark(box.x + box.w - 22.0F, box.y + box.h * 0.5F, health.plugin_on, focused);
        }
        if (focused) {
            focus_box(box, 14.0F);
        }
        y += 76.0F;
    }

    // What the picture is, and how everything stands.
    const std::array<std::pair<const char*, int>, 5> parts{{
        {"SaltyNX", health.saltynx ? health.saltynx_running ? 1 : 2 : 0},
        {tr("Plugin"), health.plugin ? health.plugin_on ? 1 : 2 : 0},
        {tr("Overlay"), health.overlay ? 1 : 0},
        {"Lossless.dll", health.dll ? 1 : health.prepared != 0 ? 2 : 0},
        {tr("Shaders"), health.prepared >= Health::configurations ? 1 : health.prepared != 0 ? 2 : 0},
    }};
    float at = screen_width - edge;
    for (auto each = parts.rbegin(); each != parts.rend(); ++each) {
        const auto& [name, state] = *each;
        at -= canvas_->font().width(16.5F, name);
        canvas_->text(at, 610.0F, 16.5F, name, state == 1 ? soft : ink);
        at -= 28.0F;
        check_mark(at, 611.0F, state == 1, state == 2);
        at -= 22.0F;
    }
    std::string caption;
    if (shown.ready && shown.generated) {
        caption = tr("Live: a 30 fps game on the left, the same with Frame Generation on the right");
    } else if (shown.ready) {
        caption = tr("A game at 30 fps");
    }
    hints({{"A", home_cursor_ == 3 ? tr("On or off") : tr("Open")}, {"+", tr("Exit")}}, caption);

    if (in_.plus) {
        exit_ = true;
    }
    switch (chosen) {
    case 0: go(Page::games); break;
    case 1: open(Page::shaders); break;
    case 2: open(Page::update); break;
    case 3:
        if (health.plugin) {
            const bool turn_on = !health.plugin_on;
            if (host_.turn_plugin(turn_on)) {
                say(turn_on ? tr("The plugin is on: games load it when they start") : tr("The plugin is off in every game from its next start"));
            } else {
                say(tr("The plugin's file could not be renamed"), false);
            }
        } else {
            open(Page::update);
        }
        break;
    case 4: open(Page::languages); break;
    case 5: open(Page::help); break;
    default: break;
    }
}

// ---- games ------------------------------------------------------------------------

void App::games() {
    host_.preview({});
    background(false);
    const auto& all = host_.games();
    std::vector<const Game*> list;
    unsigned on = 0;
    for (const Game& game : all) {
        on += game.generating ? 1U : 0U;
        if (!games_on_only_ || game.generating) {
            list.push_back(&game);
        }
    }
    header(tr("Games"), tr("Choose one to turn Frame Generation on and adjust it"));

    // The two lists.
    const std::array<std::string, 2> tabs{format(tr("All  %u"), static_cast<unsigned>(all.size())), format(tr("On  %u"), on)};
    float x = screen_width - edge - 2.0F * 122.0F - 38.0F;
    button_mark(x - 34.0F, 45.0F, "L", night, faint);
    for (std::size_t index = 0; index < tabs.size(); ++index) {
        const Rect box{x, 38.0F, 118.0F, 38.0F};
        const bool now = games_on_only_ == (index == 1);
        canvas_->fill(box, 19.0F, now ? raised : panel.alpha(0.5F));
        canvas_->text(box.x + box.w * 0.5F, box.y + 7.0F, 18.0F, tabs[index], now ? accent : soft, Align::centre);
        if (pressed(box) || (index == 0 ? in_.l : in_.r)) {
            games_on_only_ = index == 1;
            games_cursor_ = 0;
        }
        x += 122.0F;
    }
    button_mark(x + 6.0F, 45.0F, "R", night, faint);

    constexpr int columns = 6;
    constexpr float gap = 18.0F;
    constexpr float width = (screen_width - 2.0F * edge - gap * (columns - 1)) / columns;
    constexpr float height = width + 58.0F;
    const Rect area{0.0F, 100.0F, screen_width, foot - 100.0F};
    const int count = static_cast<int>(list.size());
    int cursor = std::clamp(games_cursor_, 0, std::max(0, count - 1));
    if (count != 0) {
        cursor = in_.left ? std::max(0, cursor - 1) : in_.right ? std::min(count - 1, cursor + 1) : cursor;
        cursor = in_.up && cursor >= columns ? cursor - columns : cursor;
        if (in_.down && cursor / columns < (count - 1) / columns) {
            cursor = std::min(count - 1, cursor + columns);
        }
    }
    const bool moved = cursor != games_cursor_;
    games_cursor_ = cursor;
    const int rows = (count + columns - 1) / columns;
    const float content = static_cast<float>(rows) * (height + gap) + 20.0F;
    const float most = std::max(0.0F, content - area.h);
    if (in_.touching && in_.dragged != 0.0F) {
        games_scroll_ -= in_.dragged;
    } else if (moved || page_age_ < 0.05F) {
        const float top = static_cast<float>(cursor / columns) * (height + gap);
        games_scroll_ = std::clamp(games_scroll_, top + height + 34.0F - area.h, std::max(0.0F, top - 6.0F));
    }
    games_scroll_ = std::clamp(games_scroll_, 0.0F, most);

    std::uint64_t chosen = 0;
    canvas_->push_clip(area);
    for (int index = 0; index < count; ++index) {
        const Game& game = *list[static_cast<std::size_t>(index)];
        const Rect box{edge + static_cast<float>(index % columns) * (width + gap),
            area.y + 12.0F + static_cast<float>(index / columns) * (height + gap) - games_scroll_, width, height};
        if (box.y > area.y + area.h || box.y + box.h < area.y) {
            continue;
        }
        const bool focused = index == cursor;
        canvas_->fill(box, 14.0F, focused ? raised : panel);
        const Rect picture{box.x + 8.0F, box.y + 8.0F, width - 16.0F, width - 16.0F};
        if (game.icon != textures::none) {
            canvas_->image(game.icon, picture, {0, 0, 1, 1}, 9.0F);
        } else {
            canvas_->fill(picture, 9.0F, line);
            icon(0, picture.x + picture.w * 0.5F - 26.0F, picture.y + picture.h * 0.5F - 26.0F, 52.0F, faint);
        }
        if (game.open) {
            const char* const text = tr("Open now");
            canvas_->fill({picture.x + 8.0F, picture.y + 8.0F, canvas_->font().width(15.0F, text) + 24.0F, 26.0F}, 13.0F, night.alpha(0.9F));
            canvas_->text(picture.x + 20.0F, picture.y + 10.0F, 15.0F, text, ink);
        }
        canvas_->text_in(box.x + 12.0F, box.y + width - 2.0F, 16.0F, width - 24.0F, game.name, ink);
        const std::string state = game.generating && game.upscaling ? tr("On, with upscaler")
            : game.generating                                       ? tr("On")
            : game.upscaling                                        ? tr("Upscaler on")
                                                                    : tr("Off");
        canvas_->fill({box.x + 12.0F, box.y + width + 31.0F, 9.0F, 9.0F}, 4.5F, game.generating || game.upscaling ? accent : line);
        canvas_->text_in(box.x + 28.0F, box.y + width + 24.0F, 15.0F, width - 38.0F, state,
            game.generating || game.upscaling ? accent : faint);
        if (focused) {
            focus_box(box, 14.0F);
        }
        if (pressed(box) && area.has(in_.touch_x, in_.touch_y)) {
            games_cursor_ = index;
            chosen = game.id;
        }
        if (focused && in_.a) {
            chosen = game.id;
        }
    }
    canvas_->pop_clip();
    scroll_bar({0, area.y + 8.0F, screen_width - 18.0F, area.h - 16.0F}, content, games_scroll_);
    if (count == 0) {
        const char* const text = host_.games_loading() ? tr("Looking for your games...")
            : games_on_only_                           ? tr("No game has Frame Generation on yet")
                                                       : tr("No games found on this console");
        canvas_->text(screen_width * 0.5F, 340.0F, 21.0F, text, faint, Align::centre);
    }
    hints({{"A", tr("Choose")}, {"B", tr("Back")}}, host_.games_loading() ? tr("Reading names and icons...") : "");
    if (chosen != 0) {
        open_game(chosen);
    } else if (in_.b) {
        go(Page::home);
    }
}

// ---- a game's settings ---------------------------------------------------------------

void App::option_row(const Option& option, const Rect box, const bool focused) {
    canvas_->fill(box, 12.0F, focused ? raised : panel);
    const float middle = box.y + box.h * 0.5F;
    const std::vector<std::string> names = option.names(values_);
    const std::size_t now = std::min(option.get(values_), names.size() - 1U);
    if (option.is_switch()) {
        canvas_->text_in(box.x + 20.0F, middle - 14.5F, 20.0F, box.w - 160.0F, tr(option.name), ink);
        switch_mark(box.x + box.w - 18.0F, middle, now == 1, focused);
        return;
    }
    // A choice: its value between two arrows, as wide as the widest.
    constexpr float room = 172.0F;
    const float right = box.x + box.w - 14.0F;
    canvas_->text_in(box.x + 20.0F, middle - 14.5F, 20.0F, box.w - room - 56.0F, tr(option.name), ink);
    const float centre = right - room * 0.5F;
    const float up = option.slider ? 4.0F : 0.0F;
    canvas_->text(centre, middle - 14.0F - up, 19.0F, names[now], focused ? accent : soft, Align::centre);
    if (focused) {
        const auto arrow = [&](const float x, const float way, const bool more) {
            canvas_->triangle(x, middle - 7.0F - up, x, middle + 7.0F - up, x + way * 8.0F, middle - up, more ? accent : line);
        };
        arrow(right - room + 10.0F, -1.0F, now > 0 || !option.slider);
        arrow(right - 10.0F, 1.0F, now + 1U < names.size() || !option.slider);
    }
    if (option.slider) {
        bar({right - room + 16.0F, box.y + box.h - 13.0F, room - 32.0F, 4.0F},
            static_cast<float>(now) / static_cast<float>(names.size() - 1U), focused ? accent : faint);
    }
}

void App::preview_pane(const Rect box, const Option* const option) {
    const PreviewState& shown = host_.preview_state();
    const Example example = option != nullptr ? option->example : Example::none;
    const bool compare = example != Example::none;
    canvas_->fill(box, 14.0F, panel);
    if (!shown.ready) {
        canvas_->text(box.x + box.w * 0.5F, box.y + box.h * 0.5F - 14.0F, 19.0F,
            shown.problem.empty() ? tr("Loading the example...") : said(shown.problem), faint, Align::centre);
        return;
    }

    const int zoom = zoom_[static_cast<std::size_t>(example)];
    const Focus focus = option != nullptr ? option->focus : Focus::middle;
    const Vec3 point = zoom == 0 ? scene::middle : focus == Focus::tail ? scene::tail : focus == Focus::letters ? scene::letters : focus == Focus::street ? scene::passing : scene::middle;
    const Spot spot = zoom == 0 ? Spot{project(shown.to_clip, point).x, 0.5F} : project(shown.to_clip, point);
    const auto width = static_cast<float>(shown.width);
    const auto height = static_cast<float>(shown.height);
    const auto part = [&](const Rect to) {
        float w = 0.0F;
        float h = 0.0F;
        if (zoom == 0) {
            h = 1.0F;
            w = to.w / to.h * height / width;
            if (w > 1.0F) {
                h /= w;
                w = 1.0F;
            }
        } else {
            // Whole squares: one pixel of the picture is 1, 2 or 4 of the screen.
            const float times = static_cast<float>(1U << static_cast<unsigned>(zoom - 1)) / canvas_->font().scale();
            w = to.w / times / width;
            h = to.h / times / height;
        }
        const float x = std::clamp(spot.x - w * 0.5F, 0.0F, std::max(0.0F, 1.0F - w));
        const float y = std::clamp(spot.y - h * 0.5F, 0.0F, std::max(0.0F, 1.0F - h));
        return zoom == 0 ? Rect{x, y, w, h} : Rect{std::floor(x * width) / width, std::floor(y * height) / height, w, h};
    };
    const auto label = [this](const Rect at, const std::string_view text, const bool mine) {
        const float wide = std::min(canvas_->font().width(16.0F, text) + 24.0F, at.w - 20.0F);
        canvas_->fill({at.x + 10.0F, at.y + 10.0F, wide, 28.0F}, 14.0F, mine ? accent : night.alpha(0.86F));
        canvas_->text_in(at.x + 22.0F, at.y + 13.0F, 16.0F, wide - 20.0F, text, mine ? on_accent : ink);
    };
    if (!compare) {
        canvas_->image(textures::with, box, part(box), 14.0F);
        label(box, tr("This option does not change the picture"), false);
        return;
    }

    const float half = box.w * 0.5F - 1.5F;
    const Rect left{box.x, box.y, half, box.h};
    const Rect right{box.x + box.w - half, box.y, half, box.h};
    Rect left_part = part(left);
    Rect right_part = part(right);
    if (example == Example::motion) {
        // One picture in two halves: what crosses it goes from one to the
        // other. A picture on each side for what is compared standing still.
        const Rect all = part(box);
        left_part = {all.x, all.y, all.w * half / box.w, all.h};
        right_part = {all.x + all.w * (right.x - box.x) / box.w, all.y, all.w * half / box.w, all.h};
    }
    canvas_->image(textures::without, left, left_part, 14.0F, {}, zoom != 0);
    const bool made = example == Example::upscaler || shown.generated;
    canvas_->image(textures::with, right, right_part, 14.0F, made ? Colour{} : Colour{64, 64, 64, 255}, zoom != 0);
    const char* filter = tr("Upscaled");
    switch (values_.control.upscale_docked.filter) {
    case protocol::UpscaleFilter::mako: filter = "Mako"; break;
    case protocol::UpscaleFilter::fsr1: filter = "FSR 1"; break;
    case protocol::UpscaleFilter::bilinear: filter = tr("Bilinear"); break;
    }
    label(left, example == Example::motion ? "30 fps" : example == Example::upscaler ? tr("Stretched") : tr("Really drawn"), false);
    label(right, example == Example::motion ? tr("30 + 30 generated") : example == Example::upscaler ? filter : frozen_ ? tr("Generated") : tr("With your settings"), true);
    if (!made) {
        const std::string text = shown.loading ? tr("Loading...") : said(shown.problem);
        float y = right.y + right.h * 0.5F - 24.0F;
        for (const std::string& words : canvas_->wrap(18.0F, text, right.w - 48.0F)) {
            canvas_->text(right.x + right.w * 0.5F, y, 18.0F, words, ink, Align::centre);
            y += 25.0F;
        }
    }
}

void App::option_text(const Rect box, const Option& option) {
    const std::vector<std::string> names = option.names(values_);
    const Values fresh{};
    const std::size_t usual = option.get(fresh);
    const std::vector<std::string> usual_names = option.names(fresh);
    canvas_->text_in(box.x, box.y, 22.0F, box.w - 210.0F, tr(option.name), ink, true);
    canvas_->text(box.x + box.w, box.y + 5.0F, 16.0F, format(tr("Default: %s"), usual_names[std::min(usual, usual_names.size() - 1U)].c_str()), faint, Align::right);
    float y = canvas_->paragraph(box.x, box.y + 34.0F, 17.5F, box.w, tr(option.text), soft, 1.36F);
    if (option.note != nullptr) {
        if (const std::string note = option.note(values_); !note.empty()) {
            y = canvas_->paragraph(box.x, y + 3.0F, 17.0F, box.w, note, accent, 1.36F);
        }
    }
    if (!option.effects.empty()) {
        float x = box.x;
        y += 9.0F;
        for (const Effect& effect : option.effects) {
            const char* const text = tr(effect.text);
            const float width = canvas_->font().width(15.5F, text) + 40.0F;
            const Colour tone = effect.good ? good : bad;
            canvas_->fill({x, y, width, 27.0F}, 13.5F, tone.alpha(0.14F));
            // Up for what is gained, down for what it costs.
            const float at = y + 13.5F;
            const float way = effect.good ? -1.0F : 1.0F;
            canvas_->triangle(x + 11.0F, at - way * 3.5F, x + 21.0F, at - way * 3.5F, x + 16.0F, at + way * 4.5F, tone);
            canvas_->text(x + 28.0F, y + 2.8F, 15.5F, text, tone);
            x += width + 8.0F;
        }
    }
}

void App::game() {
    const Game* const game = game_by(game_id_);
    const std::span<const Group> all = groups();
    background(false);

    const std::string name = game != nullptr ? game->name : format("%016llX", static_cast<unsigned long long>(game_id_));
    if (game != nullptr && game->icon != textures::none) {
        canvas_->image(game->icon, {edge, 20.0F, 60.0F, 60.0F}, {0, 0, 1, 1}, 10.0F);
    } else {
        canvas_->fill({edge, 20.0F, 60.0F, 60.0F}, 10.0F, line);
        icon(0, edge + 14.0F, 34.0F, 32.0F, faint);
    }
    canvas_->text_in(edge + 78.0F, 20.0F, 26.0F, 860.0F, name, ink, true);
    const bool open = game != nullptr && game->open;
    canvas_->text_in(edge + 78.0F, 55.0F, 17.0F, 1000.0F,
        open ? tr("This game is open: changes start the next time you open it. The overlay changes them right now.")
             : tr("Changes are saved by themselves and start with the game"),
        open ? warn : soft);

    if (!readable_) {
        host_.preview({});
        const Rect box{edge, 120.0F, screen_width - 2.0F * edge, 250.0F};
        canvas_->fill(box, 16.0F, panel);
        canvas_->text(box.x + 32.0F, box.y + 28.0F, 23.0F, tr("This game's profile cannot be read"), ink, Align::left, true);
        canvas_->paragraph(box.x + 32.0F, box.y + 72.0F, 19.0F, box.w - 64.0F,
            format(tr("Something in /SaltySD/plugins/leaven_nx/profiles/%016llX/profile.ini is not right. You can put it right on a PC, "
                   "or delete it and start again from the defaults."),
                static_cast<unsigned long long>(game_id_)),
            soft);
        const Rect button{box.x + 32.0F, box.y + 176.0F, 320.0F, 50.0F};
        big_button(button, tr("Back to defaults"), true, true);
        hints({{"A", tr("Back to defaults")}, {"B", tr("Back")}});
        if (in_.a || pressed(button)) {
            ask(tr("Delete this game's profile?"), tr("The game starts with everything off, as if you had never changed anything."), tr("Delete"), [this] {
                if (host_.forget(game_id_)) {
                    open_game(game_id_);
                    say(tr("Back to defaults"));
                } else {
                    say(tr("The profile could not be deleted"), false);
                }
            });
        } else if (in_.b) {
            go(Page::games);
        }
        return;
    }

    // The groups.
    const int group_count = static_cast<int>(all.size());
    constexpr Rect column{edge, 98.0F, 512.0F, 0.0F};
    // As wide as its name, and the same room around each one.
    constexpr float tab_size = 16.5F;
    float around = column.w;
    for (const Group& each : all) {
        around -= canvas_->font().width(tab_size, tr(each.name));
    }
    around /= static_cast<float>(group_count);
    int group = group_;
    if (in_.l || in_.r) {
        move(group, group_count, in_.l, in_.r);
    }
    float tab_x = column.x;
    for (int index = 0; index < group_count; ++index) {
        const char* const text = tr(all[static_cast<std::size_t>(index)].name);
        const Rect box{tab_x, column.y, canvas_->font().width(tab_size, text) + around, 36.0F};
        tab_x += box.w;
        const bool now = index == group_;
        if (now) {
            canvas_->fill(box, 18.0F, raised);
        }
        canvas_->text(box.x + box.w * 0.5F, box.y + 7.0F, tab_size, text, now ? accent : soft, Align::centre);
        if (pressed(box)) {
            group = index;
        }
    }
    if (group != group_) {
        group_ = group;
        focus_ = {};
        frozen_ = false;
    }

    const Group& shown = all[static_cast<std::size_t>(group_)];
    int& cursor = group_cursor_[static_cast<std::size_t>(group_)];
    const int option_count = static_cast<int>(shown.options.size());
    const int rows = option_count + (group_ == 0 ? 1 : 0);
    const int before = cursor;
    move(cursor, rows, in_.up, in_.down);

    constexpr float row_height = 62.0F;
    float y = column.y + 50.0F;
    bool press = in_.a;
    int step = in_.left ? -1 : in_.right ? 1 : 0;
    for (int index = 0; index < rows; ++index) {
        const Rect box{column.x, y, column.w, row_height};
        if (pressed(box)) {
            press = true;
            cursor = index;
            // On a choice, the side of the value it is on.
            if (index < option_count && !shown.options[static_cast<std::size_t>(index)].is_switch()) {
                press = false;
                step = in_.touch_x > box.x + box.w - 100.0F ? 1 : in_.touch_x > box.x + box.w - 190.0F ? -1 : 0;
            }
        }
        const bool focused = index == cursor;
        if (index < option_count) {
            option_row(shown.options[static_cast<std::size_t>(index)], box, focused);
        } else {
            canvas_->fill(box, 12.0F, focused ? raised : panel);
            canvas_->text(box.x + 20.0F, box.y + 16.5F, 20.0F, tr("Back to defaults"), ink);
        }
        if (focused) {
            focus_box(box, 12.0F);
        }
        y += row_height + 8.0F;
    }
    if (cursor != before) {
        frozen_ = false;
    }

    // The example and what the option does.
    const Option* const option = cursor < option_count ? &shown.options[static_cast<std::size_t>(cursor)] : nullptr;
    const Example example = option != nullptr ? option->example : Example::none;
    const bool docked = option != nullptr && option->screen != Screen::any ? option->screen == Screen::docked
        : screen_choice_ >= 0                                              ? screen_choice_ == 1
                                                                           : host_.docked();
    const bool turns = std::abs(in_.turn_x) > 0.15F || std::abs(in_.turn_y) > 0.15F;
    if (turns) {
        view_.yaw += in_.turn_x * in_.seconds * 1.8F;
        view_.pitch = std::clamp(view_.pitch + in_.turn_y * in_.seconds * 1.2F, -0.10F, 0.9F);
    }
    host_.preview(ask_for(example == Example::none ? Example::motion : example, docked));

    const Rect pane{608.0F, column.y, screen_width - edge - 608.0F, 318.0F};
    preview_pane(pane, option);
    const PreviewState& state = host_.preview_state();
    std::string facts;
    if (state.ready && example == Example::upscaler) {
        facts = format(tr("%s: %ux%u to %ux%u, %.1f ms of GPU here"), docked ? tr("TV") : tr("Handheld"), state.game_width, state.game_height,
            state.width, state.height, static_cast<double>(state.upscale_ms));
    } else if (state.ready && example != Example::none && state.generated) {
        facts = format(tr("%s: generated at %ux%u, %.1f ms of GPU here"), docked ? tr("TV") : tr("Handheld"), state.made_width, state.made_height,
            static_cast<double>(state.generate_ms));
    }
    const Rect words{pane.x, pane.y + pane.h + 9.0F, pane.w, 0.0F};
    if (!facts.empty()) {
        canvas_->text(words.x, words.y, 16.0F, facts, faint);
    }
    if (example != Example::none) {
        static constexpr std::array<const char*, 4> zooms{language::english("Whole"), language::english("Zoom 1x"),
            language::english("Zoom 2x"), language::english("Zoom 4x")};
        canvas_->text(words.x + words.w, words.y, 16.0F, tr(zooms[static_cast<std::size_t>(zoom_[static_cast<std::size_t>(example)])]), faint, Align::right);
    }
    const Rect below{pane.x, words.y + 31.0F, pane.w, foot - words.y - 31.0F};
    if (option != nullptr) {
        option_text(below, *option);
    } else {
        canvas_->text(below.x, below.y, 22.0F, tr("Back to defaults"), ink, Align::left, true);
        canvas_->paragraph(below.x, below.y + 34.0F, 17.5F, below.w,
            tr("Deletes this game's profile. The game starts with everything off, as if you had never changed anything. It is the "
            "first thing to try when a game closes or does not start."),
            soft);
    }

    const std::string_view left = unsaved_ ? tr("Saving...") : "";
    if (example == Example::none) {
        hints({{"L R", tr("Page")}, {"X", tr("Default")}, {"A", option != nullptr ? tr("Change") : tr("Choose")}, {"B", tr("Back")}}, left);
    } else {
        const Hint stop{"Y", frozen_ ? tr("Go on") : tr("Stop")};
        if (option->screen == Screen::any) {
            hints({{"L R", tr("Page")}, {"ZR", tr("Zoom")}, stop, {"-", docked ? tr("Handheld") : tr("TV")}, {"X", tr("Default")}, {"A", tr("Change")}, {"B", tr("Back")}}, left);
        } else {
            hints({{"L R", tr("Page")}, {"ZR", tr("Zoom")}, stop, {"X", tr("Default")}, {"A", tr("Change")}, {"B", tr("Back")}}, left);
        }
        int& zoom = zoom_[static_cast<std::size_t>(example)];
        if (in_.zr) {
            zoom = (zoom + 1) % 4;
        } else if (in_.zl) {
            zoom = (zoom + 3) % 4;
        }
        frozen_ = in_.y ? !frozen_ : frozen_;
        if (in_.minus && option->screen == Screen::any) {
            screen_choice_ = docked ? 0 : 1;
        }
    }

    // Changing it.
    if (option != nullptr) {
        const std::size_t count = option->names(values_).size();
        const std::size_t now = std::min(option->get(values_), count - 1U);
        std::size_t to = now;
        if (in_.x) {
            // By its name: the lists can have another value more, or no Off.
            const Values fresh{};
            const std::vector<std::string> usual = option->names(fresh);
            const std::vector<std::string> all_names = option->names(values_);
            const auto found = std::find(all_names.begin(), all_names.end(), usual[option->get(fresh)]);
            to = found == all_names.end() ? now : static_cast<std::size_t>(found - all_names.begin());
        } else if (press) {
            to = (now + 1U) % count;
        } else if (step != 0) {
            to = option->slider ? static_cast<std::size_t>(std::clamp(static_cast<int>(now) + step, 0, static_cast<int>(count) - 1))
                                : (now + count + static_cast<std::size_t>(step + static_cast<int>(count))) % count;
        }
        if (to != now) {
            option->set(values_, to);
            changed();
        }
    } else if (press) {
        ask(tr("Back to defaults?"), format(tr("This deletes what you chose for %s. The game starts with everything off."), name.c_str()), tr("Back to defaults"), [this] {
            unsaved_ = false;
            if (host_.forget(game_id_)) {
                open_game(game_id_);
                say(tr("Back to defaults"));
            } else {
                say(tr("The profile could not be deleted"), false);
            }
        });
    }
    if (in_.b) {
        go(Page::games);
    }
}

// ---- the shaders -----------------------------------------------------------------------

void App::shaders() {
    host_.preview({});
    background(false);
    const Health& health = host_.health();
    const ShaderWork work = host_.shader_work();
    const bool running = work.state == ShaderWork::State::running;
    header(tr("Prepare LSFG shaders"), tr("Needed once. Games read them when they start"));

    const Rect left{edge, 112.0F, 560.0F, 520.0F};
    const float text_x = left.x;
    float y = canvas_->paragraph(text_x, left.y, 18.5F, left.w,
        tr("Frame Generation works with the shaders of Lossless Scaling, a PC program you buy on Steam. leaven_nx does not include "
        "them: it makes them here from your own copy of Lossless.dll."),
        soft);
    y += 18.0F;

    const auto step = [&](const char* const number, const std::string_view title, const std::string_view text, const bool done, const Colour tone) {
        const std::vector<std::string> lines = canvas_->wrap(17.0F, text, left.w - 92.0F);
        const float height = 54.0F + 23.0F * static_cast<float>(lines.size());
        const Rect box{left.x, y, left.w, height};
        canvas_->fill(box, 14.0F, panel);
        canvas_->fill({box.x + 18.0F, box.y + 16.0F, 36.0F, 36.0F}, 18.0F, done ? good : raised);
        canvas_->text(box.x + 36.0F, box.y + 20.5F, 20.0F, number, done ? night : ink, Align::centre, true);
        canvas_->text_in(box.x + 72.0F, box.y + 12.0F, 20.0F, left.w - 92.0F, title, ink, true);
        float at = box.y + 41.0F;
        for (const std::string& words : lines) {
            canvas_->text(box.x + 72.0F, at, 17.0F, words, tone);
            at += 23.0F;
        }
        y += height + 10.0F;
    };
    const bool other = health.dll && !health.dll_version.empty() && health.dll_version != Health::tested_dll;
    step("1", health.dll ? tr("Lossless.dll is on the card") : tr("Copy your Lossless.dll"),
        health.dll ? health.dll_version.empty() ? tr("In /switch/leaven_nx/")
                : other ? format(tr("Version %s. Only 3.2.2 is tested, and 3.3 and later cannot be read."), health.dll_version.c_str())
                        : format(tr("Version %s, the one that is tested"), health.dll_version.c_str())
                   : tr("From your PC to /switch/leaven_nx/Lossless.dll. It must be version 3.2.2."),
        health.dll, other ? warn : soft);
    const bool ready = health.prepared >= Health::configurations;
    step("2", ready ? tr("The shaders are ready") : tr("Prepare the shaders"),
        ready ? tr("You only need to do it again if you change your Lossless.dll.")
              : health.prepared != 0 ? format(tr("%u of %u configurations are on the card."), health.prepared, Health::configurations)
                                     : tr("It takes a few minutes. You can stop and go on later."),
        ready, soft);
    step("3", tr("Open your game"), tr("If one was open, close it first."), false, soft);

    // The work.
    const Rect right{660.0F, 112.0F, screen_width - edge - 660.0F, 520.0F};
    canvas_->fill(right, 16.0F, panel);
    const float x = right.x + 32.0F;
    const float wide = right.w - 64.0F;
    const unsigned done = running || work.state == ShaderWork::State::done || work.state == ShaderWork::State::failed ? work.prepared : health.prepared;
    canvas_->text(x, right.y + 30.0F, 60.0F, format("%u", done), done >= Health::configurations ? good : ink, Align::left, true);
    const float number = canvas_->font().width(60.0F, format("%u", done));
    canvas_->text(x + number + 14.0F, right.y + 72.0F, 20.0F, format(tr("of %u configurations prepared"), Health::configurations), soft);
    constexpr float gap = 8.0F;
    const float piece = (wide - gap * 7.0F) / 8.0F;
    for (unsigned index = 0; index < Health::configurations; ++index) {
        const Rect box{x + static_cast<float>(index) * (piece + gap), right.y + 134.0F, piece, 14.0F};
        const float part = index < done ? 1.0F
            : running && index == done  ? static_cast<float>(work.modules) / static_cast<float>(std::max(1U, work.modules_each))
                                        : 0.0F;
        bar(box, part, index < done ? good : accent);
    }
    const Rect button{x, right.y + right.h - 84.0F, wide, 54.0F};
    if (running) {
        canvas_->text(x, right.y + 172.0F, 19.0F, said(work.doing), ink);
        canvas_->paragraph(x, right.y + 208.0F, 17.5F, wide,
            tr("Do not turn the console off or close the app. If you stop, it finishes the configuration it is on first."), soft);
        big_button(button, tr("Stop"), true, true);
        hints({{"A", tr("Stop")}}, tr("Preparing..."));
        if (in_.a || in_.b || pressed(button)) {
            host_.stop_shaders();
            say(tr("Stopping after this configuration"));
        }
        return;
    }
    if (work.state == ShaderWork::State::failed) {
        canvas_->text(x, right.y + 172.0F, 20.0F, tr("It could not finish"), bad, Align::left, true);
        canvas_->paragraph(x, right.y + 206.0F, 18.0F, wide, said(work.problem), soft);
    } else if (work.state == ShaderWork::State::done || ready) {
        canvas_->text(x, right.y + 172.0F, 20.0F, ready ? tr("Everything is ready") : tr("Stopped"), ready ? good : warn, Align::left, true);
        canvas_->paragraph(x, right.y + 206.0F, 18.0F, wide,
            ready ? tr("Now choose a game in Games and turn on Frame Generation. The examples there show the real thing, made by this console.")
                  : tr("Go on when you want: what is prepared stays."),
            soft);
    } else if (!health.full_memory) {
        canvas_->text(x, right.y + 172.0F, 20.0F, tr("There may not be enough memory"), warn, Align::left, true);
        canvas_->paragraph(x, right.y + 206.0F, 18.0F, wide,
            tr("You opened the homebrew menu from the album, which gives apps little memory. If it fails, open the menu by holding R while you "
            "open any game, and try again."),
            soft);
    }
    big_button(button, ready ? tr("Prepare them again") : health.prepared != 0 ? tr("Go on") : tr("Prepare"), true, health.dll);
    if (health.dll) {
        hints({{"A", tr("Prepare")}, {"B", tr("Back")}});
        if (in_.a || pressed(button)) {
            host_.prepare_shaders();
        }
    } else {
        hints({{"Y", tr("Look again")}, {"B", tr("Back")}});
        if (in_.y) {
            host_.look_again();
        }
    }
    if (in_.b) {
        go(Page::home);
    }
}

// ---- update -----------------------------------------------------------------------------

void App::update() {
    host_.preview({});
    background(false);
    const UpdateWork work = host_.update_work();
    using State = UpdateWork::State;
    const bool busy = work.state == State::checking || work.state == State::downloading || work.state == State::installing;
    header(tr("Update"), tr("From github.com/lemasterxar5/leaven_nx, over the console's own internet connection"));

    const Rect left{edge, 112.0F, 500.0F, 520.0F};
    canvas_->fill(left, 16.0F, panel);
    const float x = left.x + 32.0F;
    const float wide = left.w - 64.0F;
    canvas_->text(x, left.y + 26.0F, 17.0F, tr("You have"), soft);
    canvas_->text(x, left.y + 48.0F, 34.0F, host_.version(), ink, Align::left, true);
    const int order = work.release ? compare_versions(work.release->version, host_.version()) : 0;
    const bool newer = order > 0;
    const bool older = order < 0;
    if (work.release) {
        canvas_->text(x + wide * 0.5F, left.y + 26.0F, 17.0F, tr("Published"), soft);
        canvas_->text(x + wide * 0.5F, left.y + 48.0F, 34.0F, work.release->version, newer ? accent : ink, Align::left, true);
    }
    canvas_->fill({x, left.y + 112.0F, wide, 1.0F}, 0, line);

    std::string title;
    std::string text;
    Colour tone = ink;
    switch (work.state) {
    case State::idle: title = tr("Not checked yet"); break;
    case State::checking: title = tr("Looking for a new version..."); break;
    case State::current:
        title = older ? tr("Yours is newer") : tr("You have the newest version");
        tone = good;
        text = older ? tr("The published one is older than what you have: installing it goes back to it.")
                     : tr("You can install it again if a file is missing or broken.");
        break;
    case State::available:
        title = tr("There is a new version");
        tone = accent;
        text = tr("Everything in it is installed: the plugin, the overlay, this app and SaltyNX. Your games' profiles, your "
               "Lossless.dll and the prepared shaders stay as they are.");
        break;
    case State::downloading: title = tr("Downloading..."); break;
    case State::installing: title = tr("Installing..."); text = tr("Do not turn the console off."); break;
    case State::done:
        title = tr("Installed");
        tone = good;
        text = work.restart        ? tr("SaltyNX changed too: restart the console before you play.")
            : work.other_saltynx ? tr("Close any open game so it loads the new plugin. The package has another SaltyNX than yours: yours was kept.")
                                 : tr("Close any open game so it loads the new plugin.");
        break;
    case State::failed: title = tr("It did not work"); tone = bad; text = said(work.problem); break;
    }
    canvas_->text(x, left.y + 134.0F, 21.0F, title, tone, Align::left, true);
    canvas_->paragraph(x, left.y + 168.0F, 17.5F, wide, text, soft);
    if (work.state == State::downloading && work.total != 0) {
        bar({x, left.y + 176.0F, wide, 12.0F}, static_cast<float>(work.received) / static_cast<float>(work.total), accent);
        canvas_->text(x, left.y + 198.0F, 17.0F, format(tr("%.1f of %.1f MB"), static_cast<double>(work.received) / 1048576.0,
            static_cast<double>(work.total) / 1048576.0), soft);
    }

    const bool can = work.state == State::available || work.state == State::current;
    const Rect salty{x, left.y + left.h - 176.0F, wide, 72.0F};
    const Rect button{x, left.y + left.h - 84.0F, wide, 54.0F};
    move(update_cursor_, can ? 2 : 1, in_.up && can, in_.down && can);
    const int cursor = can ? update_cursor_ : 0;
    bool act = in_.a && cursor == 0;
    if (can) {
        const bool focused = cursor == 1;
        canvas_->fill(salty, 12.0F, raised);
        canvas_->text(salty.x + 16.0F, salty.y + 10.0F, 18.0F, tr("SaltyNX too"), ink);
        canvas_->text_in(salty.x + 16.0F, salty.y + 38.0F, 15.5F, wide - 150.0F, tr("Off: keep the one you have"), soft);
        switch_mark(salty.x + salty.w - 16.0F, salty.y + 36.0F, saltynx_too_, focused);
        if (focused) {
            focus_box(salty, 12.0F);
        }
        if ((focused && in_.a) || pressed(salty)) {
            saltynx_too_ = !saltynx_too_;
        }
    }
    const char* const label = work.state == State::done ? tr("Open the new version")
        : work.state == State::available                ? tr("Install")
        : work.state == State::current && older         ? tr("Go back to it")
        : work.state == State::current                  ? tr("Install it again")
        : busy                                          ? tr("Please wait")
                                                        : tr("Check again");
    big_button(button, label, cursor == 0, !busy);
    act = act || pressed(button);

    // What is new.
    const Rect right{600.0F, 112.0F, screen_width - edge - 600.0F, 520.0F};
    canvas_->fill(right, 16.0F, panel);
    canvas_->text(right.x + 30.0F, right.y + 24.0F, 21.0F, tr("What is new"), ink, Align::left, true);
    if (work.release && notes_of_ != work.release->version) {
        notes_of_ = work.release->version;
        notes_ = read_notes(work.release->notes);
        notes_scroll_ = 0.0F;
    }
    const Rect area{right.x + 30.0F, right.y + 64.0F, right.w - 52.0F, right.h - 84.0F};
    canvas_->push_clip(area);
    float y = area.y - notes_scroll_;
    if (work.release) {
        for (const Note& note : notes_) {
            if (note.kind == Note::Kind::heading) {
                y += 6.0F;
                for (const std::string& words : canvas_->wrap(19.0F, note.text, area.w - 20.0F)) {
                    canvas_->text(area.x, y, 19.0F, words, accent, Align::left, true);
                    y += 27.0F;
                }
            } else {
                const float in = note.kind == Note::Kind::point ? 20.0F : 0.0F;
                if (in != 0.0F) {
                    canvas_->fill({area.x + 4.0F, y + 9.0F, 6.0F, 6.0F}, 3.0F, accent);
                }
                y = canvas_->paragraph(area.x + in, y, 17.5F, area.w - in - 20.0F, note.text, soft) + 7.0F;
            }
        }
    } else {
        canvas_->text(area.x, y, 18.0F, busy ? "..." : tr("It shows here once it is checked"), faint);
        y += 26.0F;
    }
    canvas_->pop_clip();
    const float content = y + notes_scroll_ - area.y;
    if (in_.touching) {
        notes_scroll_ -= in_.dragged;
    }
    notes_scroll_ += (std::abs(in_.turn_y) > 0.15F ? -in_.turn_y : 0.0F) * in_.seconds * 700.0F;
    notes_scroll_ = std::clamp(notes_scroll_, 0.0F, std::max(0.0F, content - area.h));
    scroll_bar({area.x, area.y, area.w, area.h}, content, notes_scroll_);

    if (busy) {
        hints({}, work.state == State::checking ? "" : tr("The app stays here until it finishes"));
        if (work.state == State::checking && in_.b) {
            go(Page::home);
        }
        return;
    }
    hints({{"A", cursor == 1 ? tr("On or off") : tr("Choose")}, {"B", tr("Back")}}, content > area.h ? tr("Right stick: read on") : "");
    if (act) {
        if (work.state == State::done) {
            host_.restart();
        } else if (can) {
            const auto install = [this] { host_.install_update(saltynx_too_); };
            if (older) {
                ask(tr("Go back to an older version?"), tr("The plugin, the overlay and this app become those of the published version, which is "
                    "older than yours."), tr("Go back"), install);
            } else {
                install();
            }
        } else {
            host_.check_update();
        }
    } else if (in_.b) {
        go(Page::home);
    }
}

// ---- the language -------------------------------------------------------------------------

void App::languages() {
    host_.preview({});
    background(false);
    header(tr("Language"), tr("For this app and for the overlay inside the games"));
    const std::string kept = host_.language();
    // The console's first, then each one by its own name.
    constexpr int count = static_cast<int>(language::all.size()) + 1;
    move(language_cursor_, count, in_.up, in_.down);
    int chosen = in_.a ? language_cursor_ : -1;
    float y = 108.0F;
    for (int index = 0; index < count; ++index) {
        const Rect box{edge, y, 420.0F, 43.0F};
        const std::string_view code = index == 0 ? std::string_view{} : language::all[static_cast<std::size_t>(index - 1)].code;
        const bool focused = index == language_cursor_;
        const bool now = code == kept;
        canvas_->fill(box, 11.0F, focused ? raised : panel);
        canvas_->text_in(box.x + 20.0F, box.y + 7.5F, 20.0F, box.w - 74.0F,
            index == 0 ? tr("Automatic") : language::all[static_cast<std::size_t>(index - 1)].name, now ? accent : focused ? ink : soft);
        if (now) {
            check_mark(box.x + box.w - 38.0F, box.y + 12.5F, true, false);
        }
        if (focused) {
            focus_box(box, 11.0F);
        }
        if (pressed(box)) {
            language_cursor_ = index;
            chosen = index;
        }
        y += 49.0F;
    }
    const Rect right{510.0F, 108.0F, screen_width - edge - 510.0F, 533.0F};
    canvas_->fill(right, 16.0F, panel);
    icon(4, right.x + 34.0F, right.y + 32.0F, 44.0F, accent);
    canvas_->text_in(right.x + 96.0F, right.y + 34.0F, 27.0F, right.w - 130.0F, language::all[language::current()].name, ink, true);
    canvas_->paragraph(right.x + 34.0F, right.y + 104.0F, 19.0F, right.w - 68.0F,
        tr("Automatic follows the console's language when it is one of these. If it is not, everything is in English.\n\n"
           "The overlay reads this each time you open it.\n\n"
           "What is new in each version, and the reports for GitHub, are always in English.\n\n"
           "If a text reads badly in your language, tell us at github.com/lemasterxar5/leaven_nx."),
        soft, 1.45F);
    hints({{"A", tr("Choose")}, {"B", tr("Back")}});
    if (chosen >= 0) {
        if (!host_.speak(chosen == 0 ? std::string_view{} : language::all[static_cast<std::size_t>(chosen - 1)].code)) {
            say(tr("This could not be saved to the card"), false);
        }
    } else if (in_.b) {
        go(Page::home);
    }
}

// ---- help ---------------------------------------------------------------------------------

void App::help() {
    host_.preview({});
    background(false);
    header(tr("Help"), tr("The same steps are in the package's README.txt"));
    move(help_cursor_, static_cast<int>(topics().size()), in_.up, in_.down);
    float y = 112.0F;
    for (int index = 0; index < static_cast<int>(topics().size()); ++index) {
        const Rect box{edge, y, 420.0F, 57.0F};
        const bool focused = index == help_cursor_;
        canvas_->fill(box, 12.0F, focused ? raised : panel);
        canvas_->text_in(box.x + 20.0F, box.y + 14.0F, 20.0F, box.w - 40.0F, tr(topics()[static_cast<std::size_t>(index)].title), focused ? ink : soft);
        if (focused) {
            focus_box(box, 12.0F);
        }
        if (pressed(box)) {
            help_cursor_ = index;
        }
        y += 65.0F;
    }
    const Topic& topic = topics()[static_cast<std::size_t>(help_cursor_)];
    const Rect right{510.0F, 112.0F, screen_width - edge - 510.0F, 520.0F};
    canvas_->fill(right, 16.0F, panel);
    canvas_->text_in(right.x + 34.0F, right.y + 28.0F, 25.0F, right.w - 68.0F, tr(topic.title), ink, true);
    canvas_->paragraph(right.x + 34.0F, right.y + 78.0F, 19.0F, right.w - 68.0F, tr(topic.text), soft, 1.45F);
    hints({{"B", tr("Back")}}, std::string("leaven_nx ") + host_.version());
    if (in_.b) {
        go(Page::home);
    }
}

} // namespace leaven::app
