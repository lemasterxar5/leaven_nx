// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The community's profiles, and the culture.

#include "culture.hpp"
#include "palette.hpp"
#include "ui.hpp"

#include <lsfg/common/community.hpp>
#include <lsfg/common/language.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>
#include <utility>

namespace leaven::app {
namespace {

using lsfg::language::format;
using lsfg::language::said;
using lsfg::language::tr;

using State = CommunityWork::State;

using community::Shared;
using community::Trust;

[[nodiscard]] constexpr Colour tone_of(const Trust trust) noexcept {
    return trust == Trust::verified ? good : trust == Trust::very_old ? warn : soft;
}

// "30 + 30 fps, TV", or only where it was played.
[[nodiscard]] std::string title_of(const Shared& shared) {
    const std::string rate = community::rate_text(shared);
    const char* const where = shared.docked ? tr("TV") : tr("Handheld");
    return rate.empty() ? where : rate + "  ·  " + where;
}

} // namespace

// ---- the community ------------------------------------------------------------------

void App::open_community(const std::uint64_t id) {
    community_of_ = id;
    community_cursor_ = 0;
    community_scroll_ = 0.0F;
    community_fresh_ = true;
    community_aside_ = id != 0 && host_.kept_aside(id);
    // Each time: another can have been shared since. The list of before stays
    // in sight meanwhile.
    if (host_.community_work().state != State::looking) {
        host_.look_community();
    }
    go(Page::community);
}

float App::trust_mark(const float x, const float y, const Trust trust) {
    const char* const name = tr(community::trust_name(trust));
    const float wide = canvas_->font().width(15.0F, name) + 22.0F;
    canvas_->fill({x - wide, y, wide, 24.0F}, 12.0F, tone_of(trust).alpha(0.16F));
    canvas_->text(x - wide * 0.5F, y + 2.5F, 15.0F, name, tone_of(trust), Align::centre);
    return wide;
}

void App::shared_text(const Rect box, const Shared& shared, const bool installed) {
    float y = box.y;
    const Trust trust = community::trust_of(shared, community_list_->old_before);
    const float taken = trust_mark(box.x + box.w, y + 7.0F, trust);
    canvas_->text_in(box.x, y, 25.0F, box.w - taken - 14.0F, title_of(shared), ink, true);
    y += 40.0F;
    canvas_->text_in(box.x, y, 17.0F, box.w, shared.game_name, real);
    y += 30.0F;
    y = canvas_->paragraph(box.x, y, 16.5F, box.w, tr(community::trust_text(trust)), tone_of(trust)) + 14.0F;

    // What it changes, as this app calls it.
    if (community_read_ != &shared) {
        community_read_ = &shared;
        community_values_ = read_values(community::unpack_profile(shared.settings, shared.game, {}, 60)).value_or(Values{});
    }
    const std::span<const Group> groups = app::groups();
    const auto line_of = [&](const char* const name, const std::string& value) {
        const float wide = canvas_->font().width(16.5F, value);
        canvas_->text(box.x + box.w, y, 16.5F, value, soft, Align::right);
        canvas_->text_in(box.x, y, 16.5F, box.w - wide - 14.0F, name, faint);
        y += 26.0F;
    };
    const auto fact = [&](const Option& option, const char* const name) {
        const std::vector<std::string> names = option.names(community_values_);
        line_of(name, names[std::min(option.get(community_values_), names.size() - 1U)]);
    };
    for (const Option& option : groups[0].options) {
        fact(option, tr(option.name));
    }
    fact(groups[1].options[0], tr(groups[1].name));
    fact(groups[2].options[0], tr(groups[2].options[0].name));
    fact(groups[4].options[1], tr(groups[4].options[1].name));
    y += 12.0F;
    // And what it was measured with.
    if (shared.gpu_mhz != 0) {
        line_of(tr("Console's GPU"), std::to_string(shared.gpu_mhz) + " MHz");
    }
    if (shared.cost_us != 0) {
        std::array<char, 24> text{};
        std::snprintf(text.data(), text.size(), "%u.%02u ms", static_cast<unsigned>(shared.cost_us / 1000U),
            static_cast<unsigned>(shared.cost_us % 1000U / 10U));
        line_of(tr("leaven_nx, for each frame"), text.data());
    }
    line_of(tr("Shared"), shared.date + "  ·  leaven_nx " + shared.version);
    if (!installed) {
        canvas_->text_in(box.x, box.y + box.h + 4.0F, 16.5F, box.w, tr("This game is not on this console"), warn);
    }
}

void App::community_page() {
    host_.preview({});
    background();
    const CommunityWork work = host_.community_work();
    const Game* const game = community_of_ != 0 ? game_by(community_of_) : nullptr;
    header(community_of_ == 0 ? std::string_view{tr("Community")} : game != nullptr ? std::string_view{game->name} : std::string_view{},
        tr("Profiles of other players. Share yours from the overlay, with the game open"));

    // Made again only when something it is made of changed.
    const auto& games = host_.games();
    if (community_fresh_ || community_list_ != work.list || community_games_ != games.size()) {
        community_fresh_ = false;
        community_list_ = work.list;
        community_games_ = games.size();
        community_rows_.clear();
        community_counts_ = {};
        community_read_ = nullptr;
        if (community_list_ != nullptr) {
            for (const Shared& shared : community_list_->profiles) {
                const bool here = game_by(shared.game) != nullptr;
                community_counts_[0] += here ? 1U : 0U;
                ++community_counts_[1];
                if (community_of_ != 0 ? shared.game == community_of_ : here || community_all_) {
                    community_rows_.push_back(&shared);
                }
            }
        }
    }
    if (community_of_ == 0) {
        const std::array<std::string, 2> tabs{format(tr("Your games  %u"), community_counts_[0]), format(tr("All  %u"), community_counts_[1])};
        const float wide = std::max(118.0F, std::max(canvas_->font().width(18.0F, tabs[0]), canvas_->font().width(18.0F, tabs[1])) + 30.0F);
        float x = screen_width - edge - 2.0F * (wide + 4.0F) - 30.0F;
        button_mark(x - 32.0F, 37.0F, "L", night, faint);
        for (std::size_t index = 0; index < tabs.size(); ++index) {
            const Rect box{x, 30.0F, wide, 38.0F};
            const bool now = community_all_ == (index == 1);
            if (now) {
                canvas_->fill(box, 19.0F, raised);
            }
            canvas_->text(box.x + box.w * 0.5F, box.y + 7.0F, 18.0F, tabs[index], now ? real : soft, Align::centre);
            if (!now && (pressed(box) || (index == 0 ? in_.l : in_.r))) {
                community_all_ = index == 1;
                community_cursor_ = 0;
                community_fresh_ = true;
            }
            x += wide + 4.0F;
        }
        button_mark(x + 2.0F, 37.0F, "R", night, faint);
    }

    // What the player had first, and then the profiles.
    const int own = community_of_ != 0 && community_aside_ ? 1 : 0;
    const int count = own + static_cast<int>(community_rows_.size());
    const Rect area{edge, 104.0F, 556.0F, foot - 108.0F};
    constexpr float pitch = 68.0F;
    const int before = community_cursor_;
    move(community_cursor_, count, in_.up, in_.down);
    follow(community_cursor_);
    const float content = static_cast<float>(count) * pitch;
    const float most = std::max(0.0F, content - area.h);
    if (in_.touching && in_.dragged != 0.0F) {
        community_scroll_ -= in_.dragged;
    } else if (before != community_cursor_ || page_age_ < 0.05F) {
        const float top = static_cast<float>(community_cursor_) * pitch;
        community_scroll_ = std::clamp(community_scroll_, top + pitch - area.h, top);
    }
    community_scroll_ = std::clamp(community_scroll_, 0.0F, most);

    bool act = in_.a;
    // The bud of the first one goes a little over it.
    canvas_->push_clip({0.0F, area.y - 10.0F, area.x + area.w, area.h + 10.0F});
    if (count != 0) {
        light({area.x, area.y + focus_at_ * pitch - community_scroll_, area.w - 12.0F, pitch - 6.0F});
    }
    const int first = std::max(0, static_cast<int>(community_scroll_ / pitch));
    const int last = std::min(count, static_cast<int>((community_scroll_ + area.h) / pitch) + 1);
    for (int index = first; index < last; ++index) {
        const Rect box{area.x, area.y + static_cast<float>(index) * pitch - community_scroll_, area.w - 12.0F, pitch - 6.0F};
        const float n = share(index);
        const float middle = box.y + box.h * 0.5F;
        const float r = mix(21.0F, 25.0F, n);
        std::string title;
        std::string below;
        float room = box.w - 74.0F;
        if (index >= own) {
            const Shared& shared = *community_rows_[static_cast<std::size_t>(index - own)];
            const Game* const its = game_by(shared.game);
            canvas_->cell({box.x + 30.0F, middle, r, its != nullptr ? Cell::Tone::real : Cell::Tone::asleep}, {}, 0.085F, mix(0.86F, 1.0F, n));
            if (its != nullptr && its->icon != textures::none) {
                const float cover = r - 4.0F;
                canvas_->image(its->icon, {box.x + 30.0F - cover, middle - cover, 2.0F * cover, 2.0F * cover}, {0, 0, 1, 1}, cover);
            } else {
                icon(0, box.x + 18.0F, middle - 12.0F, 24.0F, soft);
            }
            title = title_of(shared);
            below = community_of_ == 0 ? shared.game_name : shared.date + "  ·  leaven_nx " + shared.version;
            room -= trust_mark(box.x + box.w - 8.0F, box.y + 8.0F, community::trust_of(shared, community_list_->old_before)) + 12.0F;
        } else {
            row_cell(box.x + 30.0F, middle, 21.0F, n, Cell::Tone::asleep, 0.0F);
            title = tr("Back to what you had");
            below = tr("Your own profile, kept since then");
        }
        canvas_->text_in(box.x + 68.0F, box.y + 7.0F, 20.0F, room, title, mix(soft, ink, n));
        canvas_->text_in(box.x + 68.0F, box.y + 34.0F, 15.5F, box.w - 74.0F, below, faint);
        if (in_.touch_y >= area.y && in_.touch_y < area.y + area.h && pressed(box)) {
            // The first touch chooses it, and the next one does it.
            act = community_cursor_ == index;
            community_cursor_ = index;
        }
    }
    canvas_->pop_clip();
    scroll_bar({area.x, area.y, area.w, area.h}, content, community_scroll_);
    canvas_->fill({628.0F, 112.0F, 1.0F, 520.0F}, 0, line, line.alpha(0.0F));

    // How the list is, when it is not there.
    const Rect right{660.0F, 108.0F, screen_width - edge - 660.0F, 452.0F};
    std::string note;
    Colour tone = faint;
    if (work.state == State::looking && community_rows_.empty()) {
        note = tr("Looking for profiles...");
    } else if (work.state == State::failed && community_rows_.empty()) {
        note = said(work.problem);
        tone = bad;
    } else if (community_rows_.empty()) {
        note = community_of_ != 0 ? tr("Nobody has shared one for this game yet. Yours can be the first: open the overlay in the game, and Community.")
            : community_all_ || community_counts_[1] == 0
            ? tr("There are no shared profiles yet.")
            : tr("There are none for your games yet. The other list has all of them.");
    }
    if (!note.empty()) {
        const float top = area.y + content + 26.0F;
        canvas_->paragraph(area.x + 4.0F, std::min(top, 560.0F), 18.0F, area.w - 24.0F, note, tone);
    }

    // The chosen one.
    const Rect button{right.x, 592.0F, right.w, 50.0F};
    const Shared* chosen = nullptr;
    const Game* its = nullptr;
    const char* label = nullptr;
    if (count != 0) {
        if (community_cursor_ >= own) {
            chosen = community_rows_[static_cast<std::size_t>(community_cursor_ - own)];
            its = game_by(chosen->game);
            shared_text(right, *chosen, its != nullptr);
            label = tr("Use this profile");
        } else {
            canvas_->text_in(right.x, right.y, 25.0F, right.w, tr("Back to what you had"), ink, true);
            canvas_->paragraph(right.x, right.y + 46.0F, 18.0F, right.w,
                tr("The profile you had before you used one of the community's. The one you have now is lost."), soft, 1.45F);
            label = tr("Bring it back");
        }
        const bool can = chosen == nullptr || its != nullptr;
        big_button(button, label, true, can);
        act = (act || pressed(button)) && can;
    }
    hints({{"A", tr("Choose")}, {"X", tr("Look again")}, {"B", tr("Back")}}, work.state == State::looking ? tr("Looking for profiles...") : "");

    if (act && label != nullptr) {
        if (chosen != nullptr) {
            const std::uint64_t id = chosen->game;
            ask(tr("Use this profile?"),
                format(tr("%s starts with these settings from its next start. What you have now is kept, and you can go back to it from this page."),
                    its->name.c_str()),
                tr("Use it"), [this, id, list = community_list_, chosen] {
                    if (host_.use(id, *chosen)) {
                        open_game(id);
                        say(tr("The community's profile is in place"));
                    } else {
                        say(tr("This could not be saved to the card"), false);
                    }
                });
        } else if (host_.bring_back(community_of_)) {
            open_game(community_of_);
            say(tr("Your own profile is back"));
        } else {
            say(tr("This could not be saved to the card"), false);
        }
    } else if (in_.x) {
        host_.look_community();
    } else if (in_.b) {
        if (community_of_ != 0) {
            open_game(community_of_);
        } else {
            go(Page::home);
        }
    }
}

// ---- the culture --------------------------------------------------------------------

void App::culture() {
    host_.preview({});
    background();
    std::vector<const Game*> grown;
    std::uint64_t total = 0;
    for (const Game& game : host_.games()) {
        if (game.grown != 0) {
            grown.push_back(&game);
            total += game.grown;
        }
    }
    std::stable_sort(grown.begin(), grown.end(), [](const Game* const a, const Game* const b) { return a->grown > b->grown; });
    header(tr("Your culture"), tr("Every frame leaven_nx makes grows here. Each game is a colony"));

    constexpr float r = 272.0F;
    constexpr float middle_x = 384.0F;
    constexpr float middle_y = 387.0F;
    const Rect dish{middle_x - r, middle_y - r, 2.0F * r, 2.0F * r};
    canvas_->shadow(dish, r, 30.0F, real.alpha(0.14F));
    canvas_->fill(dish, r, panel, night);
    canvas_->stroke(dish.inset(-4.0F), r + 4.0F, 5.0F, real.alpha(0.85F));
    canvas_->stroke(dish.inset(9.0F), r - 9.0F, 1.5F, real.alpha(0.18F));

    const int count = static_cast<int>(grown.size());
    move(culture_cursor_, count, in_.left || in_.up, in_.right || in_.down);
    follow(culture_cursor_);
    std::vector<float> radii;
    radii.reserve(grown.size());
    for (const Game* const game : grown) {
        radii.push_back(colony_radius(cells_of(game->grown)));
    }
    const Dish places = place_colonies(radii, r - 20.0F);
    bool open = in_.a && count != 0;
    for (int index = 0; index < count; ++index) {
        const auto at = static_cast<std::size_t>(index);
        const Game& game = *grown[at];
        const float n = share(index);
        const float s = places.scale;
        const Cell mother{middle_x + places.middles[at].x * s, middle_y + places.middles[at].y * s, mother_radius * s * mix(0.94F, 1.06F, n),
            Cell::Tone::real};
        if (n > 0.02F) {
            const float halo = radii[at] * s + 5.0F;
            canvas_->fill({mother.x - halo, mother.y - halo, 2.0F * halo, 2.0F * halo}, halo, real.alpha(0.10F * n));
        }
        // They are born one after another when the page opens.
        const int cells = cells_of(game.grown);
        Cell previous = mother;
        for (int cell = 0; cell < cells; ++cell) {
            const Seat seat = cell_seat(cell);
            const auto k = static_cast<float>(cell);
            const float born = std::clamp((page_age_ - 0.10F - k * 0.028F) / 0.35F, 0.0F, 1.0F);
            const double sway = time_ * 0.9 + static_cast<double>(k) * 1.7 + static_cast<double>(index);
            const Cell young{mother.x + (seat.x + static_cast<float>(std::sin(sway)) * 0.9F) * s * mix(0.72F, 1.0F, born),
                mother.y + (seat.y + static_cast<float>(std::cos(sway)) * 0.9F) * s * mix(0.72F, 1.0F, born),
                cell_radius * s * born * (0.86F + 0.14F * std::cos(k * 2.1F)), Cell::Tone::made};
            if (young.r > 0.5F) {
                canvas_->cell(young, {mother, previous}, 0.19F, mix(0.82F, 1.0F, n));
                previous = young;
            }
        }
        canvas_->cell(mother, {}, 0.085F, mix(0.86F, 1.0F, n));
        const float cover = mother.r - 4.0F * s;
        if (game.icon != textures::none) {
            canvas_->image(game.icon, {mother.x - cover, mother.y - cover, 2.0F * cover, 2.0F * cover}, {0, 0, 1, 1}, cover);
        } else {
            icon(0, mother.x - cover * 0.6F, mother.y - cover * 0.6F, cover * 1.2F, soft);
        }
        const float reach = radii[at] * s;
        if (pressed({mother.x - reach, mother.y - reach, 2.0F * reach, 2.0F * reach})) {
            open = culture_cursor_ == index;
            culture_cursor_ = index;
        }
    }

    constexpr float right = 752.0F;
    constexpr float wide = screen_width - edge - right;
    if (count == 0) {
        canvas_->text(middle_x, middle_y - 14.0F, 19.0F, tr("Nothing yet"), faint, Align::centre);
        canvas_->paragraph(right, 220.0F, 19.0F, wide,
            tr("Play a game with Frame Generation on for a few minutes and come back.\n\nIt counts from this version of leaven_nx on."), soft, 1.45F);
        hints({{"B", tr("Back")}});
    } else {
        const Game& game = *grown[static_cast<std::size_t>(culture_cursor_)];
        float y = 196.0F;
        const std::vector<std::string> name = canvas_->wrap(26.0F, game.name, wide);
        for (std::size_t index = 0; index < std::min<std::size_t>(name.size(), 3); ++index) {
            canvas_->text(right, y, 26.0F, name[index], ink, Align::left, true);
            y += 36.0F;
        }
        y += 12.0F;
        const std::string number = grouped(game.grown);
        canvas_->text(right, y, fit(number, 52.0F, 30.0F, wide), number, made, Align::left, true);
        y += 72.0F;
        canvas_->text_in(right, y, 18.0F, wide, tr("frames grown in this game"), soft);
        y += 46.0F;
        frames({right - 8.0F, y, wide + 8.0F, 30.0F}, 1.0F);
        canvas_->text_in(right, 560.0F, 17.0F, wide, format(tr("%s in all your games"), grouped(total).c_str()), faint);
        hints({{"A", tr("Its settings")}, {"B", tr("Back")}});
        if (open) {
            open_game(game.id);
            return;
        }
    }
    if (in_.b) {
        go(Page::home);
    }
}

} // namespace leaven::app
