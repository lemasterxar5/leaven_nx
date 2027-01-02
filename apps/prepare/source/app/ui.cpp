// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ui.hpp"

#include "culture.hpp"
#include "help.hpp"
#include "palette.hpp"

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

// Why the plugin stays out of a game (Kept).
[[nodiscard]] const char* why_out(const Kept kept) {
    return kept == Kept::crashed
        ? tr("It closed as it opened with leaven_nx, so now it opens without it. It is tried again when you change something in it.")
        : tr("It showed no picture twice in a row with leaven_nx, so now it opens without it. It is tried again when you change something in it.");
}

constexpr std::size_t whole_game = 15;  // grown_'s place for Frame Generation itself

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
    focus_fresh_ = true;
    grown_fresh_ = true;
    peek_id_ = 0;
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
    if (page == Page::culture) {
        culture_cursor_ = 0;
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

void App::background() {
    canvas_->fade(1.0F, 0.0F);
    canvas_->fill({0, 0, screen_width, screen_height}, 0, night, deep);
    // The lamp under the dish, and what floats in it out of focus.
    constexpr float lamp = 430.0F;
    canvas_->shadow({900.0F - lamp, 300.0F - lamp, 2.0F * lamp, 2.0F * lamp}, lamp, lamp, Colour{0x1F, 0x40, 0x4E, 0xB0});
    for (int index = 0; index < 18; ++index) {
        const double n = index;
        const auto r = static_cast<float>(9.0 + std::fmod(n * 7.3, 19.0));
        const auto x = static_cast<float>(std::fmod(n * 197.0 + time_ * (2.0 + std::fmod(n, 3.0)), 1380.0) - 50.0);
        const auto y = static_cast<float>(std::fmod(n * 131.0 + 40.0, 740.0) + std::sin(time_ * 0.3 + n) * 8.0);
        canvas_->stroke({x - r, y - r, 2.0F * r, 2.0F * r}, r, 1.4F, real.alpha(0.03F + 0.02F * static_cast<float>(index % 3)));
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
    canvas_->text_in(edge, 24.0F, 32.0F, 840.0F, title, ink, true);
    if (!below.empty()) {
        canvas_->text_in(edge, 66.0F, 17.0F, 1100.0F, below, soft);
    }
}

// The largest size, from most down to least, a text fits in a width at.
float App::fit(const std::string_view text, const float most, const float least, const float width) {
    const float wide = canvas_->font().width(most, text) * 1.03F;  // bold is a little wider
    // In few steps: every size of a letter is drawn once and kept.
    return wide <= width ? most : std::max(least, std::floor(most * width / wide));
}

// What is chosen moves from one to the next: how much of it each one has.
void App::follow(const int cursor) {
    if (focus_fresh_) {
        focus_at_ = static_cast<float>(cursor);
        focus_age_ = 0.0F;
    } else if (cursor != focus_of_) {
        focus_age_ = 0.0F;
    }
    focus_fresh_ = false;
    focus_of_ = cursor;
    focus_age_ += in_.seconds;
    focus_at_ += (static_cast<float>(cursor) - focus_at_) * ease(in_.seconds, 18.0F);
}

float App::share(const int index) const noexcept {
    return std::clamp(1.0F - std::abs(focus_at_ - static_cast<float>(index)), 0.0F, 1.0F);
}

// The bud of what is on grows, and goes back when it is turned off.
float App::grow(const std::size_t which, const bool on) {
    float& now = grown_[which];
    const float to = on ? 1.0F : 0.0F;
    now = grown_fresh_ ? to : now + (to - now) * ease(in_.seconds, 8.0F);
    return now;
}

// The light on the row that is chosen.
void App::light(const Rect box) {
    const Colour colour = real.alpha(0.15F);
    canvas_->fill_across({box.x - 40.0F, box.y, 70.0F, box.h}, real.alpha(0.0F), colour);
    canvas_->fill_across({box.x + 30.0F, box.y, box.w - 30.0F, box.h}, colour, real.alpha(0.0F));
}

// The cell of a row: small, larger when chosen, with a bud when it is on.
void App::row_cell(const float x, const float y, const float size, const float chosen, const Cell::Tone tone, const float bud) {
    const float r = size * mix(0.76F, 1.0F, chosen);
    const float b = r * 0.62F * bud;
    constexpr float tight = 0.19F;
    const Cell self{x, y, r, tone};
    const Cell young{x + (r + b * 0.55F) * 0.74F, y - (r + b * 0.55F) * 0.67F, b, Cell::Tone::made};
    canvas_->cell(self, {young}, tight, mix(0.86F, 1.0F, chosen));
    canvas_->cell(young, {self}, tight);
}

void App::on_off(const float right, const float middle, const bool on, const float chosen) {
    canvas_->text(right, middle - 13.5F, 19.0F, on ? tr("On") : tr("Off"), on ? made : mix(faint, soft, chosen), Align::right, on);
}

// The frames as they are shown: the game's, and those that grow between them.
void App::frames(const Rect box, const float part) {
    constexpr float pitch = 38.0F;
    constexpr float tight = 0.30F;
    const float middle = box.y + box.h * 0.5F;
    const auto gone = static_cast<float>(std::fmod(time_ * 15.0, static_cast<double>(pitch)));
    const auto one = [&](const int index) {
        const float at = static_cast<float>(index) * pitch * 0.5F - gone;
        // Born at one end and gone at the other, and a new one after another.
        const float size = std::clamp(std::min(at, box.w - at) / 26.0F, 0.0F, 1.0F);
        const float grown = std::clamp(part * 2.0F - at / box.w, 0.0F, 1.0F);
        return index % 2 == 0 ? Cell{box.x + at, middle, 8.6F * size, Cell::Tone::real}
                              : Cell{box.x + at, middle, 6.8F * size * grown, Cell::Tone::made};
    };
    const int count = static_cast<int>((box.w + pitch) / pitch * 2.0F) + 1;
    for (int index = 1; index < count; ++index) {
        canvas_->cell(one(index), {one(index - 1), one(index + 1)}, tight);
    }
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
    const float round = box.h * 0.5F;
    if (focused && enabled) {
        const float pulse = 0.20F + 0.08F * static_cast<float>(std::sin(time_ * 3.2));
        canvas_->shadow(box, round, 18.0F, real.alpha(pulse));
    }
    canvas_->fill(box, round, !enabled ? panel : focused ? real : raised);
    const float size = fit(text, 21.0F, 14.0F, box.w - 40.0F);
    canvas_->text(box.x + box.w * 0.5F, box.y + box.h * 0.5F - size * 0.7F, size, text, !enabled ? faint : focused ? on_bright : ink,
        Align::centre, true);
}

void App::scroll_bar(const Rect area, const float content, const float at) {
    if (content <= area.h) {
        return;
    }
    const float length = std::max(40.0F, area.h * area.h / content);
    canvas_->fill({area.x + area.w - 4.0F, area.y + (area.h - length) * at / (content - area.h), 4.0F, length}, 2.0F, line.alpha(0.7F));
}

// 0 games, 1 shaders, 2 update, 3 power, 4 languages, 5 help, 6 community,
// 7 culture.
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
    case 6: {
        // One that reaches two others.
        const auto dot = [&](const float dx, const float dy, const float r) {
            canvas_->fill({x + s * dx - s * r, y + s * dy - s * r, 2.0F * s * r, 2.0F * s * r}, s * r, colour);
        };
        const auto arm = [&](const float to) {
            const float half = s * 0.04F;
            canvas_->triangle(x + s * 0.24F, y + m - half, x + s * 0.76F, y + s * to - half, x + s * 0.76F, y + s * to + half, colour);
            canvas_->triangle(x + s * 0.24F, y + m - half, x + s * 0.24F, y + m + half, x + s * 0.76F, y + s * to + half, colour);
        };
        arm(0.22F);
        arm(0.78F);
        dot(0.22F, 0.5F, 0.15F);
        dot(0.78F, 0.20F, 0.15F);
        dot(0.78F, 0.80F, 0.15F);
        break;
    }
    case 7: {
        // A dish with what grows in it.
        canvas_->stroke({x + s * 0.06F, y + s * 0.06F, s * 0.88F, s * 0.88F}, m, s * 0.075F, colour);
        for (const auto& [dx, dy, r] : {std::array<float, 3>{0.42F, 0.44F, 0.15F}, {0.64F, 0.36F, 0.085F}, {0.60F, 0.64F, 0.11F}}) {
            canvas_->fill({x + s * (dx - r), y + s * (dy - r), 2.0F * s * r, 2.0F * s * r}, s * r, colour);
        }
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
    canvas_->fill({0, 0, screen_width, screen_height}, 0, deep.alpha(0.80F));
    constexpr float width = 700.0F;
    const std::vector<std::string> lines = canvas_->wrap(19.0F, now.text, width - 88.0F);
    const float height = 190.0F + 27.0F * static_cast<float>(lines.size());
    const Rect box{(screen_width - width) * 0.5F, (screen_height - height) * 0.5F, width, height};
    canvas_->shadow(box, 46.0F, 34.0F, real.alpha(0.16F));
    canvas_->fill(box, 46.0F, panel, night);
    canvas_->stroke(box, 46.0F, 2.5F, real.alpha(0.75F));
    canvas_->text_in(box.x + 44.0F, box.y + 34.0F, 24.0F, width - 88.0F, now.title, ink, true);
    float y = box.y + 78.0F;
    for (const std::string& text : lines) {
        canvas_->text(box.x + 44.0F, y, 19.0F, text, soft);
        y += 27.0F;
    }
    const Rect no{box.x + 40.0F, box.y + height - 84.0F, 300.0F, 50.0F};
    const Rect yes{box.x + width - 340.0F, box.y + height - 84.0F, 300.0F, 50.0F};
    big_button(no, tr("Cancel"), !now.chosen, true);
    big_button(yes, now.yes, now.chosen, true);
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
    canvas_->shadow(box, 24.0F, 16.0F, Colour{0, 0, 0, 150});
    canvas_->fill(box, 24.0F, raised);
    canvas_->stroke(box, 24.0F, 1.5F, (toast_good_ ? real : bad).alpha(0.6F));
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
    switch (page_) {
    case Page::home: home(); break;
    case Page::games: games(); break;
    case Page::game: game(); break;
    case Page::shaders: shaders(); break;
    case Page::update: update(); break;
    case Page::languages: languages(); break;
    case Page::help: help(); break;
    case Page::community: community(); break;
    case Page::share: share_page(); break;
    case Page::culture: culture(); break;
    }
    grown_fresh_ = false;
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
    host_.preview(ask_for(Example::motion, host_.docked()));
    background();

    // The example through the eyepiece. One picture in two halves: what
    // crosses it goes from the game alone to the game with leaven_nx.
    constexpr float r = 288.0F;
    constexpr float middle_x = 916.0F;
    constexpr float middle_y = 336.0F;
    const Rect eye{middle_x - r, middle_y - r, 2.0F * r, 2.0F * r};
    const std::array<Rect, 2> halves{{{0, 0, middle_x, screen_height}, {middle_x, 0, screen_width - middle_x, screen_height}}};
    const bool both = shown.ready && shown.generated;
    for (std::size_t half = 0; half < halves.size(); ++half) {
        const Colour colour = half == 1 && both ? made : real;
        canvas_->push_clip(halves[half]);
        canvas_->shadow(eye, r, 26.0F, colour.alpha(0.17F));
        if (shown.ready) {
            constexpr float part = 9.0F / 16.0F;
            canvas_->lens(half == 0 && both ? textures::without : textures::with, eye, {0.5F - part * 0.5F, 0.0F, part, 1.0F}, r, 96.0F);
        } else {
            canvas_->fill(eye, r, panel, night);
        }
        canvas_->stroke(eye.inset(-4.0F), r + 4.0F, 5.0F, colour.alpha(0.92F));
        canvas_->pop_clip();
    }
    if (both) {
        canvas_->fill({middle_x - 1.0F, eye.y + 8.0F, 2.0F, eye.h - 16.0F}, 0, ink.alpha(0.6F));
    }
    if (!shown.ready) {
        canvas_->text(middle_x, middle_y - 14.0F, 19.0F, shown.problem.empty() ? tr("Loading the example...") : said(shown.problem), faint, Align::centre);
    }
    // A second around it: 30 frames on one side, and twice as many on the
    // other. The light goes by them as they are shown.
    for (int index = 0; index < 60; ++index) {
        const float angle = static_cast<float>(index) / 60.0F * 6.2831853F;
        const bool between = index % 2 == 1;
        if (between && (index > 30 || !both)) {
            continue;
        }
        const double behind = time_ / 3.0 - static_cast<double>(index) / 60.0;
        const auto lag = static_cast<float>(behind - std::floor(behind));
        const float lit = 0.34F + 0.66F * (1.0F - lag) * (1.0F - lag) * (1.0F - lag);
        const float size = between ? 2.6F : 3.0F;
        const float x = middle_x + std::sin(angle) * (r + 18.0F);
        const float y = middle_y - std::cos(angle) * (r + 18.0F);
        canvas_->fill({x - size, y - size, 2.0F * size, 2.0F * size}, size, (between ? made : real).alpha(lit));
    }
    if (shown.ready) {
        canvas_->text(700.0F, 36.0F, 25.0F, "30 fps", real, Align::right, true);
    }
    if (both) {
        // The figures large, and the word under them.
        const std::string_view text = tr("30 + 30 generated");
        constexpr std::string_view figures = "30 + 30";
        const std::size_t end = text.starts_with(figures) ? figures.size() : 0U;
        canvas_->text(1240.0F, 36.0F, 25.0F, figures, made, Align::right, true);
        std::string_view word = text.substr(end);
        while (!word.empty() && word.front() == ' ') {
            word.remove_prefix(1);
        }
        canvas_->text(1240.0F, 70.0F, fit(word, 16.0F, 11.0F, 104.0F), word, made, Align::right);
    }

    canvas_->text(edge, 26.0F, 38.0F, "leaven_nx", ink, Align::left, true);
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
    } else if (health.log) {
        next = tr("SaltyNX's log slows every game's start: turn it off in Help");
    } else {
        const auto& all = host_.games();
        if (std::any_of(all.begin(), all.end(), [](const Game& g) { return g.kept != Kept::no; })) {
            next = tr("leaven_nx stays out of a game that closed: see Games");
        }
    }
    if (next.empty()) {
        canvas_->text_in(edge, 78.0F, 17.0F, 560.0F, tr("Smoother and sharper games on your Switch"), soft);
    } else {
        check_mark(edge, 80.0F, false, true);
        canvas_->text_in(edge + 28.0F, 78.0F, 17.0F, 560.0F, next, warn);
    }

    const auto& games = host_.games();
    const auto on = static_cast<unsigned>(std::count_if(games.begin(), games.end(), [](const Game& g) { return g.generating; }));
    std::string about_games = host_.games_loading() ? tr("Looking for your games...") : games.empty() ? tr("No games found")
        : on == 0 ? format(tr("%u games, none with Frame Generation on yet"), static_cast<unsigned>(games.size()))
                  : format(tr("%u games, %u with Frame Generation on"), static_cast<unsigned>(games.size()), on);
    const bool ready = health.prepared >= Health::configurations;
    const std::string about_shaders = ready ? tr("Ready")
        : health.prepared != 0 ? format(tr("%u of %u prepared"), health.prepared, Health::configurations)
        : health.dll           ? tr("Your Lossless.dll is here: ready to prepare")
                               : tr("Your own Lossless.dll is needed");
    const bool working = health.plugin && health.plugin_on;
    const std::string newer = host_.new_version();
    std::uint64_t grown = 0;
    for (const Game& game : games) {
        grown += game.grown;
    }
    struct Entry {
        Page page;
        int icon;
        const char* title;
        std::string text;
        bool awake;
        bool bright{};  // its text in coral
    };
    const std::array<Entry, 8> entries{{
        {Page::games, 0, tr("Games"), about_games, true},
        {Page::community, 6, tr("Community"), tr("Profiles made by other players, and yours for them"), true},
        {Page::culture, 7, tr("Your culture"),
            grown == 0 ? tr("It grows with the frames you generate") : format(tr("%s frames grown"), grouped(grown).c_str()), grown != 0},
        {Page::shaders, 1, tr("Prepare LSFG shaders"), about_shaders, ready},
        {Page::update, 2, tr("Update"), newer.empty() ? format(tr("Version %s"), host_.version()) : format(tr("Version %s is out"), newer.c_str()),
            true, !newer.empty()},
        {Page::home, 3, tr("Plugin"), !health.plugin ? tr("Not on the card") : health.plugin_on ? tr("On, as you chose in each game") : tr("Off in every game"),
            working, working},
        {Page::languages, 4, tr("Language"), language::all[language::current()].name, true},
        {Page::help, 5, tr("Help"), tr("What to do when something goes wrong"), true},
    }};
    constexpr int count = static_cast<int>(entries.size());
    move(home_cursor_, count, in_.up, in_.down);
    follow(home_cursor_);

    // The colony: every entry is a cell, and the chosen one grows and buds.
    std::array<Cell, entries.size()> colony{};
    constexpr float apart = 5.0F;
    float y = 112.0F;
    for (int index = 0; index < count; ++index) {
        const double n = index;
        const float size = mix(21.5F, 42.0F, share(index));
        const auto x = static_cast<float>(112.0 + std::sin(n * 1.7 + 0.5) * 20.0 + std::sin(time_ * 0.7 + n) * 1.6);
        y += size + apart;
        colony[static_cast<std::size_t>(index)] = {x, y, size, entries[static_cast<std::size_t>(index)].awake ? Cell::Tone::real : Cell::Tone::asleep};
        y += size + apart;
    }
    const float after = std::clamp((focus_age_ - 0.12F) / 0.55F, 0.0F, 1.0F);
    const float bud = after * after * (3.0F - 2.0F * after);
    const Cell& mother = colony[static_cast<std::size_t>(home_cursor_)];
    const Cell young{mother.x - (mother.r + 13.0F * bud) * 0.74F, mother.y + (mother.r + 9.0F * bud) * 0.60F, 19.0F * bud, Cell::Tone::made};
    constexpr float room = 398.0F;
    int chosen = in_.a ? home_cursor_ : -1;
    for (int index = 0; index < count; ++index) {
        const auto at = static_cast<std::size_t>(index);
        const Entry& entry = entries[at];
        const Cell& self = colony[at];
        const float n = share(index);
        canvas_->cell(self, {index > 0 ? colony[at - 1U] : Cell{}, index + 1 < count ? colony[at + 1U] : Cell{}, index == home_cursor_ ? young : Cell{}},
            0.085F, mix(0.88F, 1.0F, n));
        const float mark = self.r * 0.84F;
        icon(entry.icon, self.x - mark * 0.5F, self.y - mark * 0.5F, mark, (entry.awake ? real : faint).alpha(mix(0.62F, 1.0F, n)));
        // In a few steps, for the letters' sake: each size is kept.
        const float step = std::round(n * 6.0F) / 6.0F;
        const float size = mix(20.0F, fit(entry.title, 34.0F, 20.0F, room), step);
        const std::vector<std::string> lines = canvas_->wrap(16.5F, entry.text, room);
        const float high = canvas_->line_height(size) + 22.0F * static_cast<float>(lines.size()) * n;
        const float x = mix(180.0F, 194.0F, n);
        const float top = self.y - high * 0.5F;
        const float after_it = x + canvas_->text(x, top, size, entry.title, mix(soft, ink, n), Align::left, n > 0.5F);
        // Something new is seen before it is chosen.
        if (entry.page == Page::update && entry.bright) {
            canvas_->fill({after_it + 11.0F, top + size * 0.52F, 9.0F, 9.0F}, 4.5F, made);
        }
        if (n > 0.4F) {
            float under = top + canvas_->line_height(size);
            for (const std::string& words : lines) {
                canvas_->text(x + 1.0F, under, 16.5F, words, (entry.bright ? made : soft).alpha((n - 0.4F) / 0.6F));
                under += 22.0F;
            }
        }
        if (pressed({edge - 20.0F, self.y - self.r - apart, 580.0F, 2.0F * (self.r + apart)})) {
            home_cursor_ = index;
            chosen = index;
        }
    }
    canvas_->cell(young, {mother, home_cursor_ + 1 < count ? colony[static_cast<std::size_t>(home_cursor_) + 1U] : Cell{}});

    // How everything stands.
    const std::array<std::pair<const char*, int>, 5> parts{{
        {"SaltyNX", health.saltynx ? health.saltynx_running ? 1 : 2 : 0},
        {tr("Plugin"), health.plugin ? health.plugin_on ? 1 : 2 : 0},
        {tr("Overlay"), health.overlay ? 1 : 0},
        {"Lossless.dll", health.dll ? 1 : health.prepared != 0 ? 2 : 0},
        {tr("Shaders"), ready ? 1 : health.prepared != 0 ? 2 : 0},
    }};
    float at = edge;
    for (const auto& [name, state] : parts) {
        check_mark(at, 619.0F, state == 1, state == 2);
        canvas_->text(at + 25.0F, 618.0F, 15.5F, name, state == 1 ? faint : ink);
        at += 25.0F + canvas_->font().width(15.5F, name) + 20.0F;
    }
    std::string caption;
    if (both) {
        caption = tr("Live: a 30 fps game on the left, the same with Frame Generation on the right");
    } else if (shown.ready) {
        caption = tr("A game at 30 fps");
    }
    const bool on_plugin = entries[static_cast<std::size_t>(home_cursor_)].page == Page::home;
    hints({{"A", on_plugin ? tr("On or off") : tr("Open")}, {"+", tr("Exit")}}, caption);

    if (in_.plus) {
        exit_ = true;
    }
    if (chosen < 0) {
        return;
    }
    switch (const Page page = entries[static_cast<std::size_t>(chosen)].page) {
    case Page::home:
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
    case Page::help:
        open(Page::help);
        if (health.log) {
            const auto all = topics();
            help_cursor_ = static_cast<int>(
                std::find_if(all.begin(), all.end(), [](const Topic& t) { return t.turns == Topic::Turns::log; }) - all.begin());
        }
        break;
    case Page::community: open_community(0); break;
    default: open(page); break;
    }
}

// ---- games ------------------------------------------------------------------------

void App::games() {
    host_.preview({});
    background();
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
    float x = screen_width - edge - 2.0F * 122.0F - 30.0F;
    button_mark(x - 32.0F, 37.0F, "L", night, faint);
    for (std::size_t index = 0; index < tabs.size(); ++index) {
        const Rect box{x, 30.0F, 118.0F, 38.0F};
        const bool now = games_on_only_ == (index == 1);
        if (now) {
            canvas_->fill(box, 19.0F, raised);
        }
        canvas_->text(box.x + box.w * 0.5F, box.y + 7.0F, 18.0F, tabs[index], now ? index == 1 ? made : real : soft, Align::centre);
        if (pressed(box) || (index == 0 ? in_.l : in_.r)) {
            games_on_only_ = index == 1;
            games_cursor_ = 0;
        }
        x += 122.0F;
    }
    button_mark(x + 4.0F, 37.0F, "R", night, faint);

    // A colony in rows, each one half a cell further than the last.
    constexpr int columns = 5;
    constexpr float pitch_x = 164.0F;
    constexpr float pitch_y = 146.0F;
    constexpr float room = 102.0F;  // from the top to the middle of the first
    const Rect area{0.0F, 88.0F, 944.0F, foot + 8.0F - 88.0F};
    const auto place = [](const int index) {
        const int row = index / columns;
        return std::array<float, 2>{114.0F + static_cast<float>(index % columns) * pitch_x + (row % 2 != 0 ? pitch_x * 0.5F : 0.0F),
            room + static_cast<float>(row) * pitch_y};
    };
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
    const float content = 2.0F * room + static_cast<float>(std::max(0, rows - 1)) * pitch_y;
    const float most = std::max(0.0F, content - area.h);
    const std::array<float, 2> to = place(cursor);
    if (in_.touching && in_.dragged != 0.0F) {
        games_scroll_ -= in_.dragged;
        games_to_ = games_scroll_;
    } else if (moved || page_age_ < 0.05F) {
        games_to_ = std::clamp(games_to_, to[1] + room - area.h, std::max(0.0F, to[1] - room));
    }
    games_to_ = std::clamp(games_to_, 0.0F, most);
    games_scroll_ = page_age_ < 0.05F ? games_to_ : games_scroll_ + (games_to_ - games_scroll_) * ease(in_.seconds, 16.0F);
    if (focus_fresh_) {
        games_at_ = to;
    }
    follow(cursor);
    for (std::size_t axis = 0; axis < 2; ++axis) {
        games_at_[axis] += (to[axis] - games_at_[axis]) * ease(in_.seconds, 18.0F);
    }

    std::uint64_t chosen = 0;
    canvas_->push_clip(area);
    const auto draw = [&](const int index) {
        const Game& game = *list[static_cast<std::size_t>(index)];
        const std::array<float, 2> where = place(index);
        const float far_x = where[0] - games_at_[0];
        const float far_y = where[1] - games_at_[1];
        const float away = std::sqrt(far_x * far_x + far_y * far_y);
        const float n = std::clamp(1.0F - away / 140.0F, 0.0F, 1.0F);
        // Smaller as they come to the top or the bottom, until they are gone.
        const float across = where[1] - games_scroll_;
        const float whole = std::clamp((std::min(across, area.h - across) + 4.0F) / 88.0F, 0.0F, 1.0F);
        const float r = mix(55.0F, 74.0F, n) * whole;
        // The others make room.
        const float push = away > 1.0F && n == 0.0F ? 9.0F * std::clamp(2.0F - away / 170.0F, 0.0F, 1.0F) / away : 0.0F;
        const Cell self{where[0] + far_x * push, area.y + where[1] + far_y * push - games_scroll_, r,
            game.generating || game.upscaling || game.smoothing ? Cell::Tone::real : Cell::Tone::asleep};
        if (r < 6.0F) {
            return;
        }
        const float swing = static_cast<float>(std::sin(time_ * 0.9 + index * 1.3)) * 0.05F;
        const float bud = game.generating ? mix(19.0F, 24.0F, n) * whole : 0.0F;
        const Cell young{self.x + (r + bud * 0.62F) * std::cos(0.80F + swing), self.y - (r + bud * 0.62F) * std::sin(0.80F + swing), bud, Cell::Tone::made};
        canvas_->cell(self, {young}, 0.11F, mix(0.86F, 1.0F, n));
        canvas_->cell(young, {self}, 0.11F);
        const float cover = r - 9.0F * whole;
        const Rect picture{self.x - cover, self.y - cover, 2.0F * cover, 2.0F * cover};
        const float bright = game.generating || game.upscaling || game.smoothing ? mix(0.90F, 1.0F, n) : mix(0.42F, 1.0F, n);
        if (game.icon != textures::none) {
            const auto level = static_cast<std::uint8_t>(255.0F * bright);
            canvas_->image(game.icon, picture, {0, 0, 1, 1}, cover, {level, level, level, 255});
        } else {
            icon(0, self.x - r * 0.42F, self.y - r * 0.42F, r * 0.84F, soft.alpha(bright));
        }
        if ((game.open || game.kept != Kept::no) && whole > 0.9F) {
            const char* const text = game.kept != Kept::no ? tr("Stays out") : tr("Open now");
            const float wide = canvas_->font().width(14.0F, text) + 22.0F;
            canvas_->fill({self.x - wide * 0.5F, self.y + r - 21.0F, wide, 25.0F}, 12.5F, warn);
            canvas_->text(self.x, self.y + r - 18.5F, 14.0F, text, on_bright, Align::centre);
        }
        if (in_.touch_y >= area.y && in_.touch_y < area.y + area.h && pressed({self.x - r, self.y - r, 2.0F * r, 2.0F * r})) {
            // A round one: its corners are the next one's.
            const float dx = in_.touch_x - self.x;
            const float dy = in_.touch_y - self.y;
            if (dx * dx + dy * dy < (r + 6.0F) * (r + 6.0F)) {
                games_cursor_ = index;
                chosen = game.id;
            }
        }
    };
    for (int index = 0; index < count; ++index) {
        if (index != cursor) {
            draw(index);
        }
    }
    if (count != 0) {
        draw(cursor);
        if (in_.a) {
            chosen = list[static_cast<std::size_t>(cursor)]->id;
        }
    }
    canvas_->pop_clip();
    scroll_bar({0, area.y + 12.0F, area.w - 4.0F, area.h - 24.0F}, content, games_scroll_);
    if (count == 0) {
        const char* const text = host_.games_loading() ? tr("Looking for your games...")
            : games_on_only_                           ? tr("No game has Frame Generation on yet")
                                                       : tr("No games found on this console");
        canvas_->text(screen_width * 0.5F, 340.0F, 21.0F, text, faint, Align::centre);
    } else {
        // The chosen one, and what its profile says once the cursor rests.
        const Game& game = *list[static_cast<std::size_t>(cursor)];
        const Rect side{966.0F, 0.0F, screen_width - 40.0F - 966.0F, 0.0F};
        if (peek_id_ != game.id && focus_age_ > 0.15F) {
            peek_id_ = game.id;
            peek_ = Values{};
            peek_readable_ = host_.load(game.id, peek_);
        }
        float y = 176.0F;
        const std::vector<std::string> name = canvas_->wrap(25.0F, game.name, side.w);
        for (std::size_t index = 0; index < std::min<std::size_t>(name.size(), 4); ++index) {
            canvas_->text(side.x, y, 25.0F, name[index], ink, Align::left, true);
            y += 34.0F;
        }
        y += 14.0F;
        frames({side.x - 8.0F, y, side.w + 8.0F, 30.0F}, grow(whole_game, game.generating));
        y += 52.0F;
        const auto fact = [&](const char* const what, const std::string_view value, const Colour colour) {
            const float wide = canvas_->font().width(16.5F, value);
            canvas_->text(side.x + side.w, y, 16.5F, value, colour, Align::right);
            canvas_->text(side.x, y, fit(what, 16.5F, 12.0F, side.w - wide - 14.0F), what, faint);
            y += 28.0F;
        };
        const std::span<const Group> groups = app::groups();
        fact(tr(groups[0].options[0].name), game.generating ? tr("On") : tr("Off"), game.generating ? made : soft);
        if (peek_id_ == game.id && !peek_readable_) {
            canvas_->paragraph(side.x, y, 16.5F, side.w, tr("This game's profile cannot be read"), warn);
        } else if (peek_id_ == game.id) {
            const auto setting = [&](const char* const what, const Option& option) {
                const std::vector<std::string> names = option.names(peek_);
                fact(what, names[std::min(option.get(peek_), names.size() - 1U)], soft);
            };
            for (std::size_t index = 1; index < groups[0].options.size(); ++index) {
                setting(tr(groups[0].options[index].name), groups[0].options[index]);
            }
            setting(tr(groups[1].name), groups[1].options[0]);
        }
        if (game.grown != 0) {
            fact(tr("Frames grown"), grouped(game.grown), made);
        }
        if (game.kept != Kept::no) {
            canvas_->paragraph(side.x, y + 8.0F, 16.5F, side.w, why_out(game.kept), warn);
        }
    }
    hints({{"A", tr("Choose")}, {"B", tr("Back")}}, host_.games_loading() ? tr("Reading names and icons...") : "");
    if (chosen != 0) {
        open_game(chosen);
    } else if (in_.b) {
        go(Page::home);
    }
}

// ---- a game's settings ---------------------------------------------------------------

void App::option_row(const Option& option, const Rect box, const int index) {
    const float n = share(index);
    const bool focused = n > 0.5F;
    const float middle = box.y + box.h * 0.5F;
    const std::vector<std::string> names = option.names(values_);
    const std::size_t now = std::min(option.get(values_), names.size() - 1U);
    const float text_x = box.x + 58.0F;
    const Colour colour = mix(soft, ink, n);
    // Asleep when it is off, and with a bud when it is on: what has no Off
    // is only there.
    const std::string_view none = tr("Off");
    const bool can_be_off = std::find(names.begin(), names.end(), none) != names.end();
    const bool on = can_be_off && names[now] != none;
    row_cell(box.x + 24.0F, middle, 17.0F, n, can_be_off && !on ? Cell::Tone::asleep : Cell::Tone::real, grow(static_cast<std::size_t>(index), on));
    if (option.is_switch()) {
        const float word = canvas_->font().width(19.0F, now == 1 ? tr("On") : tr("Off"));
        canvas_->text_in(text_x, middle - 14.5F, 20.0F, box.x + box.w - 24.0F - word - 14.0F - text_x, tr(option.name), colour);
        on_off(box.x + box.w - 20.0F, middle, now == 1, n);
        return;
    }
    // A choice: its value between two arrows, as wide as the widest.
    constexpr float room = 172.0F;
    const float right = box.x + box.w - 6.0F;
    canvas_->text_in(text_x, middle - 14.5F, 20.0F, right - room - 6.0F - text_x, tr(option.name), colour);
    const float centre = right - room * 0.5F;
    const float up = option.slider ? 5.0F : 0.0F;
    canvas_->text(centre, middle - 14.0F - up, 19.0F, names[now], on ? made : can_be_off ? mix(faint, soft, n) : mix(soft, real, n), Align::centre);
    if (focused) {
        const auto arrow = [&](const float x, const float way, const bool more) {
            canvas_->triangle(x, middle - 7.0F - up, x, middle + 7.0F - up, x + way * 8.0F, middle - up, more ? real : line);
        };
        arrow(right - room + 10.0F, -1.0F, now > 0 || !option.slider);
        arrow(right - 10.0F, 1.0F, now + 1U < names.size() || !option.slider);
    }
    if (option.slider) {
        const Rect track{right - room + 22.0F, box.y + box.h - 15.0F, room - 44.0F, 3.0F};
        const float part = static_cast<float>(now) / static_cast<float>(names.size() - 1U);
        canvas_->fill(track, 1.5F, line);
        canvas_->fill({track.x, track.y, track.w * part, track.h}, 1.5F, real.alpha(mix(0.45F, 0.9F, n)));
        const float r = mix(5.0F, 6.5F, n);
        canvas_->fill({track.x + track.w * part - r, track.y + 1.5F - r, 2.0F * r, 2.0F * r}, r, mix(soft, real, n));
    }
}

// Two eyepieces, a cell that has just divided: how it is, and how it gets.
void App::preview_pane(const Rect box, const Option* const option) {
    const PreviewState& shown = host_.preview_state();
    const Example example = option != nullptr ? option->example : Example::none;
    const bool compare = example != Example::none;
    // Even numbers: on the TV the zoomed pixels then fall on its own.
    const float r = box.h * 0.5F;
    const float inner = r - 10.0F;
    const float middle = box.y + box.h * 0.5F;
    const Cell before{box.x + r, middle, r, compare ? Cell::Tone::real : Cell::Tone::asleep};
    const Cell after{box.x + box.w - r, middle, compare ? r : 0.0F, Cell::Tone::made};
    canvas_->cell(before, {after});
    canvas_->cell(after, {before});
    const Rect left{before.x - inner, middle - inner, 2.0F * inner, 2.0F * inner};
    const Rect right{after.x - inner, middle - inner, 2.0F * inner, 2.0F * inner};
    const auto words = [this](const Rect at, const std::string_view text, const Colour colour) {
        const std::vector<std::string> lines = canvas_->wrap(18.0F, text, at.w - 56.0F);
        float y = at.y + at.h * 0.5F - 12.5F * static_cast<float>(lines.size());
        for (const std::string& each : lines) {
            canvas_->text(at.x + at.w * 0.5F, y, 18.0F, each, colour, Align::centre);
            y += 25.0F;
        }
    };
    if (!shown.ready) {
        words(left, shown.problem.empty() ? tr("Loading the example...") : said(shown.problem), soft);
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
    constexpr float shade = 34.0F;
    if (!compare) {
        canvas_->lens(textures::with, left, part(left), inner, shade);
        const float x = left.x + left.w + 34.0F;
        const std::vector<std::string> lines = canvas_->wrap(18.0F, tr("This option does not change the picture"), box.x + box.w - x);
        float y = middle - 12.5F * static_cast<float>(lines.size());
        for (const std::string& each : lines) {
            canvas_->text(x, y, 18.0F, each, faint);
            y += 25.0F;
        }
        return;
    }

    canvas_->lens(textures::without, left, part(left), inner, shade, 1.0F, zoom != 0);
    const bool smoothing = example == Example::antialiasing;
    const bool real_thing = example == Example::upscaler || smoothing || shown.generated;
    canvas_->lens(textures::with, right, part(right), inner, shade, real_thing ? 1.0F : 0.22F, zoom != 0);
    if (!real_thing) {
        words(right, shown.loading ? tr("Loading...") : said(shown.problem), ink);
    }
    const char* const smoother = values_.control.antialiasing == protocol::Antialiasing::fxaa ? "FXAA" : "SMAA";
    const char* filter = tr("Upscaled");
    switch (values_.control.upscale_docked.filter) {
    case protocol::UpscaleFilter::mako: filter = "Mako"; break;
    case protocol::UpscaleFilter::fsr1: filter = "FSR 1"; break;
    case protocol::UpscaleFilter::bilinear: filter = tr("Bilinear"); break;
    }
    const auto label = [&](const float x, const std::string_view text, const bool mine) {
        const float size = fit(text, 16.0F, 12.0F, 250.0F);
        const float wide = canvas_->font().width(size, text) + 28.0F;
        const Rect at{x - wide * 0.5F, box.y + box.h - 27.0F, wide, 28.0F};
        canvas_->fill(at, 14.0F, mine ? made : real);
        canvas_->text(x, at.y + 14.0F - size * 0.69F, size, text, on_bright, Align::centre);
    };
    label(before.x, example == Example::motion ? "30 fps" : example == Example::upscaler ? tr("Stretched") : smoothing ? tr("As the game draws it") : tr("Really drawn"), false);
    label(after.x, example == Example::motion ? tr("30 + 30 generated") : example == Example::upscaler ? filter : smoothing ? smoother : frozen_ ? tr("Generated") : tr("With your settings"), true);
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
            y = canvas_->paragraph(box.x, y + 3.0F, 17.0F, box.w, note, real, 1.36F);
        }
    }
    if (!option.effects.empty()) {
        float x = box.x;
        y += 9.0F;
        for (const Effect& effect : option.effects) {
            const char* const text = tr(effect.text);
            const float width = canvas_->font().width(15.5F, text) + 40.0F;
            const Colour tone = effect.good ? good : warn;
            canvas_->fill({x, y, width, 27.0F}, 13.5F, tone.alpha(0.11F));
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
    background();

    const std::string name = game != nullptr ? game->name : format("%016llX", static_cast<unsigned long long>(game_id_));
    const float bud = grow(whole_game, values_.control.enabled);
    const Cell self{86.0F, 50.0F, 34.0F, values_.control.enabled || values_.control.upscale_docked.mode != protocol::UpscaleMode::off ? Cell::Tone::real : Cell::Tone::asleep};
    const Cell young{self.x + (self.r + 7.0F * bud) * 0.72F, self.y - (self.r + 7.0F * bud) * 0.60F, 12.0F * bud, Cell::Tone::made};
    canvas_->cell(self, {young}, 0.15F);
    canvas_->cell(young, {self}, 0.15F);
    constexpr float cover = 27.0F;
    if (game != nullptr && game->icon != textures::none) {
        canvas_->image(game->icon, {self.x - cover, self.y - cover, 2.0F * cover, 2.0F * cover}, {0, 0, 1, 1}, cover);
    } else {
        icon(0, self.x - 15.0F, self.y - 15.0F, 30.0F, soft);
    }
    canvas_->text_in(144.0F, 18.0F, 27.0F, 800.0F, name, ink, true);
    frames({974.0F, 20.0F, 258.0F, 30.0F}, bud);
    const bool open = game != nullptr && game->open;
    const bool out = game != nullptr && game->kept != Kept::no;
    canvas_->text_in(144.0F, 56.0F, 17.0F, 1080.0F,
        out ? tr("It stays out of this game. Change something here, or press + to try again as it is.")
            : open ? tr("This game is open: changes start the next time you open it. The overlay changes them right now.")
             : tr("Changes are saved by themselves and start with the game"),
        open || out ? warn : soft);
    if (out && in_.plus) {
        if (host_.try_again(game_id_)) {
            say(tr("leaven_nx is in this game again from its next start"));
        } else {
            say(tr("This could not be saved to the card"), false);
        }
    }

    if (!readable_) {
        host_.preview({});
        canvas_->text(edge, 150.0F, 25.0F, tr("This game's profile cannot be read"), ink, Align::left, true);
        canvas_->paragraph(edge, 196.0F, 19.0F, 1000.0F,
            format(tr("Something in /SaltySD/plugins/leaven_nx/profiles/%016llX/profile.ini is not right. You can put it right on a PC, "
                   "or delete it and start again from the defaults."),
                static_cast<unsigned long long>(game_id_)),
            soft);
        const Rect button{edge, 312.0F, 340.0F, 52.0F};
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
    constexpr Rect column{edge, 98.0F, 524.0F, 0.0F};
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
        canvas_->text(box.x + box.w * 0.5F, box.y + 7.0F, tab_size, text, now ? real : soft, Align::centre);
        if (pressed(box)) {
            group = index;
        }
    }
    if (group != group_) {
        group_ = group;
        focus_fresh_ = true;
        grown_fresh_ = true;
        frozen_ = false;
    }

    const Group& shown = all[static_cast<std::size_t>(group_)];
    int& cursor = group_cursor_[static_cast<std::size_t>(group_)];
    const int option_count = static_cast<int>(shown.options.size());
    // After the first page's options: the community's profiles, and the defaults.
    const int rows = option_count + (group_ == 0 ? 2 : 0);
    const auto of_community = [option_count](const int index) { return index == option_count; };
    const int before = cursor;
    move(cursor, rows, in_.up, in_.down);
    follow(cursor);

    constexpr float row_height = 62.0F;
    float y = column.y + 50.0F;
    light({column.x, y + focus_at_ * (row_height + 8.0F), column.w, row_height});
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
                step = in_.touch_x > box.x + box.w - 92.0F ? 1 : in_.touch_x > box.x + box.w - 184.0F ? -1 : 0;
            }
        }
        if (index < option_count) {
            option_row(shown.options[static_cast<std::size_t>(index)], box, index);
        } else {
            const float n = share(index);
            row_cell(box.x + 24.0F, box.y + 31.0F, 17.0F, n, Cell::Tone::asleep, 0.0F);
            canvas_->text(box.x + 58.0F, box.y + 16.5F, 20.0F, of_community(index) ? tr("Community profiles") : tr("Back to defaults"), mix(soft, ink, n));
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

    const Rect pane{612.0F, column.y, screen_width - edge - 612.0F, 312.0F};
    preview_pane(pane, option);
    const PreviewState& state = host_.preview_state();
    std::string facts;
    if (state.ready && example == Example::upscaler) {
        facts = format(tr("%s: %ux%u to %ux%u, %.1f ms of GPU here"), docked ? tr("TV") : tr("Handheld"), state.game_width, state.game_height,
            state.width, state.height, static_cast<double>(state.upscale_ms));
    } else if (state.ready && example == Example::antialiasing) {
        facts = format(tr("%s: %ux%u, %.1f ms of GPU here"), docked ? tr("TV") : tr("Handheld"), state.width, state.height,
            static_cast<double>(state.upscale_ms));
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
    } else if (of_community(cursor)) {
        canvas_->text(below.x, below.y, 22.0F, tr("Community profiles"), ink, Align::left, true);
        canvas_->paragraph(below.x, below.y + 34.0F, 17.5F, below.w,
            tr("What other players use in this game, ready to put in with one button, and the way to share yours with them. What you "
               "have now is kept, and you can go back to it."),
            soft);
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
    } else if (press && of_community(cursor)) {
        open_community(game_id_);
        return;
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
    background();
    const Health& health = host_.health();
    const ShaderWork work = host_.shader_work();
    const bool running = work.state == ShaderWork::State::running;
    header(tr("Prepare LSFG shaders"), tr("Needed once. Games read them when they start"));

    const Rect left{edge, 116.0F, 540.0F, 520.0F};
    float y = canvas_->paragraph(left.x, left.y, 18.0F, left.w,
        tr("Frame Generation works with the shaders of Lossless Scaling, a PC program you buy on Steam. leaven_nx does not include "
        "them: it makes them here from your own copy of Lossless.dll."),
        soft);
    y += 24.0F;

    // The steps, on a thread: what is done is awake.
    float thread = 0.0F;
    const auto step = [&](const char* const number, const std::string_view title, const std::string_view text, const bool done, const Colour tone) {
        const std::vector<std::string> lines = canvas_->wrap(17.0F, text, left.w - 74.0F);
        const float height = 34.0F + 23.0F * static_cast<float>(lines.size());
        const float middle = y + 21.0F;
        if (thread != 0.0F) {
            canvas_->fill({left.x + 23.0F, thread + 22.0F, 2.0F, middle - thread - 44.0F}, 1.0F, line);
        }
        thread = middle;
        canvas_->cell({left.x + 24.0F, middle, 20.0F, done ? Cell::Tone::real : Cell::Tone::asleep}, {}, 0.17F);
        canvas_->text(left.x + 24.0F, middle - 13.5F, 19.0F, number, done ? ink : soft, Align::centre, true);
        canvas_->text_in(left.x + 66.0F, y, 20.0F, left.w - 74.0F, title, ink, true);
        float at = y + 30.0F;
        for (const std::string& words : lines) {
            canvas_->text(left.x + 66.0F, at, 17.0F, words, tone);
            at += 23.0F;
        }
        y += height + 24.0F;
    };
    const bool other = health.dll && !health.dll_version.empty() && health.dll_version != Health::tested_dll;
    step("1", health.dll ? tr("Lossless.dll is on the card") : tr("Copy your Lossless.dll"),
        health.dll ? health.dll_version.empty() ? tr("In /switch/leaven_nx/")
                : other ? format(tr("Version %s. It can be read, but only 3.2.2 is tested."), health.dll_version.c_str())
                        : format(tr("Version %s, the one that is tested"), health.dll_version.c_str())
                   : tr("From your PC to /switch/leaven_nx/Lossless.dll. The tested version is 3.2.2."),
        health.dll, other ? warn : soft);
    const bool ready = health.prepared >= Health::configurations;
    step("2", ready ? tr("The shaders are ready") : tr("Prepare the shaders"),
        ready ? tr("You only need to do it again if you change your Lossless.dll.")
              : health.prepared != 0 ? format(tr("%u of %u configurations are on the card."), health.prepared, Health::configurations)
                                     : tr("It takes a few minutes. You can stop and go on later."),
        ready, soft);
    step("3", tr("Open your game"), tr("If one was open, close it first."), false, soft);

    // Your copy, and the eight configurations that grow from it.
    const Rect right{650.0F, 100.0F, screen_width - edge - 650.0F, 536.0F};
    const float x = right.x;
    const float wide = right.w;
    const unsigned done = running || work.state == ShaderWork::State::done || work.state == ShaderWork::State::failed ? work.prepared : health.prepared;
    constexpr float tight = 0.12F;
    const Cell mother{right.x + right.w * 0.5F, 236.0F, 70.0F, health.dll || done != 0 ? Cell::Tone::real : Cell::Tone::asleep};
    std::array<Cell, Health::configurations> buds{};
    for (unsigned index = 0; index < Health::configurations; ++index) {
        const float part = index < done ? 1.0F
            : running && index == done  ? 0.25F + 0.65F * static_cast<float>(work.modules) / static_cast<float>(std::max(1U, work.modules_each))
                                        : 0.0F;
        const float breath = running && index == done ? 0.6F * static_cast<float>(std::sin(time_ * 5.0)) : 0.0F;
        const float r = part == 0.0F ? 5.0F : 28.0F * part + breath;
        const float angle = static_cast<float>(index) * 0.78539816F + 0.0001F;
        const float far = mother.r + r * 0.80F + (part == 0.0F ? 15.0F : 0.0F);
        buds[index] = {mother.x + std::sin(angle) * far, mother.y - std::cos(angle) * far, r, part == 0.0F ? Cell::Tone::asleep : Cell::Tone::made};
    }
    // A cell melts into three at the most: a quarter of it at a time.
    for (unsigned quarter = 0; quarter < 4; ++quarter) {
        const bool to_right = quarter < 2;
        const bool below = quarter == 1 || quarter == 2;
        constexpr float reach = 180.0F;
        canvas_->push_clip({to_right ? mother.x : mother.x - reach, below ? mother.y : mother.y - reach, reach, reach});
        canvas_->cell(mother, {buds[quarter * 2U], buds[quarter * 2U + 1U], buds[(quarter * 2U + 2U) % Health::configurations]}, tight);
        canvas_->pop_clip();
    }
    for (unsigned index = 0; index < Health::configurations; ++index) {
        canvas_->cell(buds[index], {mother, buds[(index + 1U) % Health::configurations], buds[(index + Health::configurations - 1U) % Health::configurations]}, tight);
    }
    canvas_->text(mother.x, mother.y - 41.0F, 58.0F, format("%u", done), done != 0 ? made : soft, Align::centre, true);
    const std::string of = format(tr("of %u configurations prepared"), Health::configurations);
    canvas_->text(mother.x, 372.0F, fit(of, 19.0F, 14.0F, wide), of, soft, Align::centre);

    constexpr float says = 418.0F;
    const Rect button{x + 60.0F, right.y + right.h - 56.0F, wide - 120.0F, 54.0F};
    if (running) {
        canvas_->text_in(x, says, 20.0F, wide, said(work.doing), ink, true);
        canvas_->paragraph(x, says + 34.0F, 17.5F, wide,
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
        canvas_->text(x, says, 20.0F, tr("It could not finish"), bad, Align::left, true);
        canvas_->paragraph(x, says + 34.0F, 17.5F, wide, said(work.problem), soft);
    } else if (work.state == ShaderWork::State::done || ready) {
        canvas_->text(x, says, 20.0F, ready ? tr("Everything is ready") : tr("Stopped"), ready ? good : warn, Align::left, true);
        canvas_->paragraph(x, says + 34.0F, 17.5F, wide,
            ready ? tr("Now choose a game in Games and turn on Frame Generation. The examples there show the real thing, made by this console.")
                  : tr("Go on when you want: what is prepared stays."),
            soft);
    } else if (!health.full_memory) {
        canvas_->text(x, says, 20.0F, tr("There may not be enough memory"), warn, Align::left, true);
        canvas_->paragraph(x, says + 34.0F, 17.5F, wide,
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
    background();
    const UpdateWork work = host_.update_work();
    using State = UpdateWork::State;
    const bool busy = work.state == State::checking || work.state == State::downloading || work.state == State::installing;
    header(tr("Update"), tr("From github.com/lemasterxar5/leaven_nx, over the console's own internet connection"));

    const Rect left{edge, 104.0F, 520.0F, 532.0F};
    const float x = left.x;
    const float wide = left.w;
    const int order = work.release ? compare_versions(work.release->version, host_.version()) : 0;
    const bool newer = order > 0;
    const bool older = order < 0;

    // The version you have, and the published one at its side: a new one is
    // a bud, which grows as it comes.
    const bool coming = work.state == State::downloading || work.state == State::installing;
    const float arrived = work.state == State::downloading
        ? work.total != 0 ? static_cast<float>(static_cast<double>(work.received) / static_cast<double>(work.total)) : 0.0F
        : 1.0F;
    const Cell yours{x + 76.0F, left.y + 84.0F, 64.0F, Cell::Tone::real};
    const float breath = coming ? 0.8F * static_cast<float>(std::sin(time_ * 4.0)) : 0.0F;
    const float size = work.release ? (newer || coming ? mix(18.0F, 52.0F, std::clamp(arrived, 0.0F, 1.0F)) : 52.0F) + breath : 0.0F;
    const Cell published{yours.x + yours.r + size * 0.93F, yours.y, size,
        newer || coming ? Cell::Tone::made : older ? Cell::Tone::asleep : Cell::Tone::real};
    canvas_->cell(yours, {published}, 0.11F);
    canvas_->cell(published, {yours}, 0.11F);
    const std::string_view version = host_.version();
    const float number = fit(version, 27.0F, 13.0F, 106.0F);
    canvas_->text(yours.x, yours.y - number * 0.70F, number, version, ink, Align::centre, true);
    canvas_->text(yours.x, yours.y + 74.0F, 17.0F, tr("You have"), soft, Align::centre);
    if (work.release) {
        const float beside = published.x + 52.0F + 18.0F;
        if (size > 40.0F) {
            const float small = fit(work.release->version, 23.0F, 12.0F, 84.0F);
            canvas_->text(published.x, published.y - small * 0.70F, small, work.release->version, older ? soft : ink, Align::centre, true);
        }
        canvas_->text_in(beside, yours.y - 12.0F, 17.0F, x + wide - beside, tr("Published"), newer ? made : soft);
    }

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
        tone = made;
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
    constexpr float says = 298.0F;
    canvas_->text(x, says, 21.0F, title, tone, Align::left, true);
    canvas_->paragraph(x, says + 34.0F, 17.5F, wide, text, soft);
    if (work.state == State::downloading && work.total != 0) {
        canvas_->text(x, says + 34.0F, 17.5F, format(tr("%.1f of %.1f MB"), static_cast<double>(work.received) / 1048576.0,
            static_cast<double>(work.total) / 1048576.0), soft);
    }

    const bool can = work.state == State::available || work.state == State::current;
    const Rect button{x, left.y + left.h - 56.0F, wide - 40.0F, 54.0F};
    // From the button up: SaltyNX's when there is something to install, and
    // whether this is looked at by itself.
    const int looks = can ? 2 : 1;
    move(update_cursor_, busy ? 1 : looks + 1, in_.down && !busy, in_.up && !busy);
    const int cursor = update_cursor_;
    follow(cursor);
    bool act = in_.a && cursor == 0;
    const auto toggle = [&](const int place, const char* const name, const char* const below, const bool on) {
        const Rect row{x, button.y - 12.0F - 62.0F * static_cast<float>(place), wide, 60.0F};
        const float n = share(place);
        if (n > 0.02F) {
            canvas_->fill_across(row, real.alpha(0.15F * n), real.alpha(0.0F));
        }
        row_cell(row.x + 24.0F, row.y + 30.0F, 17.0F, n, on ? Cell::Tone::real : Cell::Tone::asleep, grow(static_cast<std::size_t>(place), on));
        canvas_->text_in(row.x + 56.0F, row.y + 6.0F, 19.0F, wide - 150.0F, name, mix(soft, ink, n));
        canvas_->text_in(row.x + 56.0F, row.y + 32.0F, 15.5F, wide - 150.0F, below, faint);
        on_off(row.x + row.w - 40.0F, row.y + 30.0F, on, n);
        return (cursor == place && in_.a) || pressed(row);
    };
    if (can && toggle(1, tr("SaltyNX too"), tr("Off: keep the one you have"), saltynx_too_)) {
        saltynx_too_ = !saltynx_too_;
    }
    if (!busy) {
        const bool looked = host_.health().update_check;
        if (toggle(looks, tr("Look when the app opens"), tr("It only tells you: nothing is installed"), looked)
            && !host_.turn_update_check(!looked)) {
            say(tr("This could not be saved to the card"), false);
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
    canvas_->fill({604.0F, 112.0F, 1.0F, 520.0F}, 0, line, line.alpha(0.0F));
    const Rect right{640.0F, 104.0F, screen_width - edge - 640.0F, 532.0F};
    canvas_->text(right.x, right.y, 21.0F, tr("What is new"), ink, Align::left, true);
    if (work.release && notes_of_ != work.release->version) {
        notes_of_ = work.release->version;
        notes_ = read_notes(work.release->notes);
        notes_scroll_ = 0.0F;
    }
    const Rect area{right.x, right.y + 40.0F, right.w, right.h - 40.0F};
    canvas_->push_clip(area);
    float y = area.y - notes_scroll_;
    if (work.release) {
        for (const Note& note : notes_) {
            if (note.kind == Note::Kind::heading) {
                y += 6.0F;
                for (const std::string& words : canvas_->wrap(19.0F, note.text, area.w - 20.0F)) {
                    canvas_->text(area.x, y, 19.0F, words, real, Align::left, true);
                    y += 27.0F;
                }
            } else {
                const float in = note.kind == Note::Kind::point ? 20.0F : 0.0F;
                if (in != 0.0F) {
                    canvas_->fill({area.x + 3.0F, y + 8.0F, 7.0F, 7.0F}, 3.5F, made);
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
    hints({{"A", cursor != 0 ? tr("On or off") : tr("Choose")}, {"B", tr("Back")}}, content > area.h ? tr("Right stick: read on") : "");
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
    background();
    header(tr("Language"), tr("For this app and for the overlay inside the games"));
    const std::string kept = host_.language();
    // The console's first, then each one by its own name.
    constexpr int count = static_cast<int>(language::all.size()) + 1;
    move(language_cursor_, count, in_.up, in_.down);
    follow(language_cursor_);
    int chosen = in_.a ? language_cursor_ : -1;
    float y = 108.0F;
    constexpr float pitch = 49.0F;
    light({edge, y + focus_at_ * pitch, 420.0F, 43.0F});
    for (int index = 0; index < count; ++index) {
        const Rect box{edge, y, 420.0F, 43.0F};
        const std::string_view code = index == 0 ? std::string_view{} : language::all[static_cast<std::size_t>(index - 1)].code;
        const bool now = code == kept;
        const float n = share(index);
        row_cell(box.x + 22.0F, box.y + 21.5F, 13.0F, n, now ? Cell::Tone::real : Cell::Tone::asleep, grow(static_cast<std::size_t>(index), now));
        canvas_->text_in(box.x + 54.0F, box.y + 7.5F, 20.0F, box.w - 60.0F,
            index == 0 ? tr("Automatic") : language::all[static_cast<std::size_t>(index - 1)].name, now ? made : mix(soft, ink, n));
        if (pressed(box)) {
            language_cursor_ = index;
            chosen = index;
        }
        y += pitch;
    }
    constexpr float right = 560.0F;
    const Cell self{right + 62.0F, 176.0F, 58.0F, Cell::Tone::real};
    const Cell young{self.x + 52.0F, self.y - 45.0F, 19.0F, Cell::Tone::made};
    canvas_->cell(self, {young}, 0.11F);
    canvas_->cell(young, {self}, 0.11F);
    icon(4, self.x - 24.0F, self.y - 24.0F, 48.0F, real);
    const std::string_view name = language::all[language::current()].name;
    constexpr float room = screen_width - edge - right - 160.0F;
    canvas_->text(right + 160.0F, self.y - 25.0F, fit(name, 36.0F, 20.0F, room), name, ink, Align::left, true);
    canvas_->paragraph(right, 272.0F, 18.5F, screen_width - edge - right,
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
    background();
    header(tr("Help"), tr("The same steps are in the package's README.txt"));
    move(help_cursor_, static_cast<int>(topics().size()), in_.up, in_.down);
    follow(help_cursor_);
    float y = 112.0F;
    constexpr float pitch = 65.0F;
    light({edge, y + focus_at_ * pitch, 460.0F, 57.0F});
    for (int index = 0; index < static_cast<int>(topics().size()); ++index) {
        const Rect box{edge, y, 460.0F, 57.0F};
        const float n = share(index);
        row_cell(box.x + 24.0F, box.y + 28.5F, 16.0F, n, n > 0.5F ? Cell::Tone::real : Cell::Tone::asleep, n);
        canvas_->text_in(box.x + 58.0F, box.y + 14.0F, 20.0F, box.w - 62.0F, tr(topics()[static_cast<std::size_t>(index)].title), mix(soft, ink, n));
        if (pressed(box)) {
            help_cursor_ = index;
        }
        y += pitch;
    }
    const Topic& topic = topics()[static_cast<std::size_t>(help_cursor_)];
    constexpr float right = 560.0F;
    canvas_->text_in(right, 116.0F, 26.0F, screen_width - edge - right, tr(topic.title), ink, true);
    const float end = canvas_->paragraph(right, 166.0F, 19.0F, screen_width - edge - right, tr(topic.text), soft, 1.45F);
    const std::string version = std::string("leaven_nx ") + host_.version();
    const Rect box{right, end + 14.0F, screen_width - edge - right, 44.0F};
    const auto state = [&](const bool fine, const char* const text) {
        check_mark(right, end + 26.0F, fine, !fine);
        canvas_->text_in(right + 30.0F, end + 24.0F, 19.0F, box.w - 30.0F, text, fine ? ink : warn);
        return pressed(box) || in_.a;
    };
    if (topic.turns == Topic::Turns::safe_start) {
        const bool on = host_.health().safe_start;
        if (state(on, on ? tr("Safe start is on") : tr("Safe start is off: a game that closes keeps closing"))
            && !host_.turn_safe_start(!on)) {
            say(tr("This could not be saved to the card"), false);
        }
        hints({{"A", on ? tr("Turn it off") : tr("Turn it on")}, {"B", tr("Back")}}, version);
    } else if (topic.turns == Topic::Turns::log) {
        const bool on = host_.health().log;
        if (state(!on, on ? tr("SaltyNX's log is on: games take longer to start") : tr("SaltyNX's log is off"))) {
            if (host_.turn_log(!on)) {
                say(on ? tr("SaltyNX's log is off from each game's next start") : tr("SaltyNX's log is on from each game's next start"));
            } else {
                say(tr("The log's file could not be changed"), false);
            }
        }
        hints({{"A", on ? tr("Turn the log off") : tr("Turn the log on")}, {"B", tr("Back")}}, version);
    } else {
        hints({{"B", tr("Back")}}, version);
    }
    if (in_.b) {
        go(Page::home);
    }
}

} // namespace leaven::app
