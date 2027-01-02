// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// leaven_nx.ovl: frame generation, Mako and the docked refresh unlock, on
// its own. It needs SaltyNX and leaven_nx's plugin, not FPSLocker, which
// can be installed beside it.

#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include "saltynx_client.hpp"

#include <lsfg/common/language.hpp>

#include <cstdint>
#include <cstring>
#include <string>

// The translations in texts/ (cmake/LsfgLanguage.cmake).
[[nodiscard]] const lsfg::language::Table& overlay_texts() noexcept;

// SaltyNX's shared memory, mapped once at start: the runtime's link block is
// in it. leaven_nx_menu.hpp reads it through this name.
inline SharedMemory _sharedmemory{};

#include "leaven_nx_menu.hpp"
#include "community.hpp"
#include "refresh_page.hpp"
#include "start_notice.hpp"
#include "status_panel.hpp"

namespace language = lsfg::language;
namespace protocol = lsfg::protocol;
using language::tr;

namespace {

bool g_salty = false;
bool g_mapped = false;
// What the pages were made from: the open game's process and title, and
// whether its plugin answered.
bool g_game_running = false;
bool g_runtime = false;
std::uint64_t g_process = 0;
std::uint64_t g_title_id = 0;

bool map_shared_memory() {
    Handle handle = INVALID_HANDLE;
    if (R_FAILED(leaven_nx::saltynx::shared_memory(handle))) {
        return false;
    }
    shmemLoadRemote(&_sharedmemory, handle, 0x1000, Perm_Rw);
    return R_SUCCEEDED(shmemMap(&_sharedmemory));
}

// With sm at hand.
void find_game() {
    g_process = leaven_nx::game_process();
    g_game_running = g_process != 0;
    g_title_id = 0;
    if (g_game_running && R_SUCCEEDED(pminfoInitialize())) {
        static_cast<void>(pminfoGetProgramId(&g_title_id, g_process));
        pminfoExit();
    }
}

// What the console is set to, "es-419" for one; it changes with a restart.
std::string g_console_language;

// The language chosen in the app, or the console's.
std::size_t wanted_language() {
    return language::pick(language::read_choice(language::choice_file), g_console_language);
}

void speak(const std::size_t wanted) {
    language::use(wanted);
    // The library's own words for these.
    ult::ON = tr("On");
    ult::OFF = tr("Off");
    ult::BACK = tr("Back");
}

// With sm at hand.
void start_language() {
    std::uint64_t code = 0;
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&code))) {
            char text[sizeof(code) + 1]{};
            std::memcpy(text, &code, sizeof(code));
            g_console_language = text;
        }
        setExit();
    }
    language::start(overlay_texts());
    speak(wanted_language());
}

bool runtime_answers() {
    return g_mapped && leaven_nx::link() != nullptr;
}

} // namespace

inline void leaven_nx::add_console_items(tsl::elm::List* const list) {
    list->addItem(new tsl::elm::CategoryHeader(tr("Console")));
    list->addItem(leaven_nx::page_item<leaven_nx::refresh::RefreshGui>(tr("Docked refresh (up to 120 Hz)"), g_game_running));
    list->addItem(leaven_nx::page_item<leaven_nx::ReservesGui>(tr("Memory set aside per game")));
}

namespace {

// "Advanced" with no game to set: what needs none.
class ConsoleGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Advanced"));
        auto* const list = new tsl::elm::List();
        leaven_nx::add_console_items(list);
        frame->setContent(list);
        return frame;
    }
};

// The main page: what the open game shows and what the plugin costs it,
// Frame Generation on or off, the upscaler, and all the rest in "Advanced".
class HomeGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", APP_VERSION);
        auto* const list = new tsl::elm::List();

        leaven_nx::g_unsaved = false;  // another game's, until this one's is looked at
        g_runtime = runtime_answers();
        settable_ = g_salty && g_game_running && g_runtime;
        if (!g_salty) {
            list->addItem(new tsl::elm::ListItem(tr("SaltyNX is not running")));
        } else if (!g_game_running) {
            // After a crash: the plugin's block stays in SaltyNX's shared
            // memory until the next game, and is what the crash left.
            if (g_runtime) {
                leaven_nx::write_dump(false, 0, "sdmc:/switch/leaven_nx/last-game-dump.txt");
            }
            list->addItem(new tsl::elm::ListItem(tr("Open a game first")));
        } else if (!g_runtime) {
            list->addItem(new tsl::elm::ListItem(tr("The plugin is not in this game")));
        } else {
            leaven_nx::load_control();
            leaven_nx::look_for_unsaved(g_title_id);
            leaven_nx::write_dump(true, g_title_id);
            kept_out_ = leaven_nx::kept_out(g_title_id);
            refresh_panel();
            list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32) {
                leaven_nx::status_panel::draw(panel_, renderer, x, y, w);
            }), leaven_nx::status_panel::height);
            auto* const generation
                = new tsl::elm::ToggleListItem(tr("Frame Generation"), leaven_nx::g_control.enabled != 0);
            generation->setStateChangedListener([this](const bool state) {
                save_failed_ = !leaven_nx::turn_generation(g_title_id, state);
                refresh_panel();
            });
            list->addItem(generation);
            list->addItem(leaven_nx::page_item<leaven_nx::UpscaleGui>(tr("Upscaler"), g_title_id));
            if (leaven_nx::community::looks_alone()) {
                leaven_nx::community::look(g_title_id, 120);
            }
            community_ = leaven_nx::page_item<leaven_nx::community::CommunityGui>(tr("Community"), g_title_id);
            changes_ = leaven_nx::community::g_changes;
            show_community();
            list->addItem(community_);
            add_warnings(list);
        }
        list->addItem(settable_ ? leaven_nx::page_item<leaven_nx::AdvancedGui>(tr("Advanced"), g_title_id)
                                : leaven_nx::page_item<ConsoleGui>(tr("Advanced")));

        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (!settable_) {
            return;
        }
        ++tick_;
        // Changed or saved in "Advanced", and back from it: this page again,
        // with or without what it says of it.
        if (leaven_nx::g_unsaved != shown_unsaved_ || leaven_nx::community::g_changes != changes_) {
            tsl::swapTo<HomeGui>();
            return;
        }
        if (leaven_nx::community::g_version != community_version_) {
            // It can be the answer of the game before this one.
            if (leaven_nx::community::looks_alone()) {
                leaven_nx::community::look(g_title_id);
            }
            show_community();
        }
        leaven_nx::clocks::sample();
        // Not once the game is gone: the last dump is what tells why.
        if (tick_ % 15 == 0 && refresh_panel() && tick_ % 120 == 0) {
            leaven_nx::write_dump(true, g_title_id);
        }
    }

private:
    // What has to be known in this game, and what to do with it: nothing when
    // all is in order.
    void add_warnings(tsl::elm::List* const list) {
        using lsfg::start_guard::Kept;
        if (kept_out_ != Kept::no) {
            list->addItem(new tsl::elm::CategoryHeader(kept_out_ == Kept::crashed
                    ? tr("This game closed as it opened with leaven_nx")
                    : tr("This game showed no picture with leaven_nx")));
            auto* const again = new tsl::elm::ListItem(tr("Try again at its next start"));
            again->setClickListener([again](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                again->setValue(leaven_nx::let_in(g_title_id) ? tr("Restart the game") : tr("Failed"));
                return true;
            });
            list->addItem(again);
        }
        shown_unsaved_ = leaven_nx::g_unsaved;
        if (!shown_unsaved_) {
            return;
        }
        list->addItem(new tsl::elm::CategoryHeader(tr("Changes not saved: lost when the game closes")));
        const auto item = [list](const char* const text, bool (*const act)(std::uint64_t)) {
            auto* const one = new tsl::elm::ListItem(text);
            one->setClickListener([one, act](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                if (!act(g_title_id)) {
                    one->setValue(tr("Failed"));
                }
                return true;  // done, the page is made again without these
            });
            list->addItem(one);
        };
        item(tr("Save to this game's profile"), &leaven_nx::save_profile);
        item(tr("Go back to what was saved"), &leaven_nx::back_to_saved);
    }

    // What others measured in this game, as soon as it is known.
    void show_community() {
        community_version_ = leaven_nx::community::g_version;
        const leaven_nx::community::Short now = leaven_nx::community::in_short(g_title_id);
        community_->setValue(now.text);
        community_->setValueColor(now.tone);
    }

    // False when the game's plugin does not answer: the panel stays as it was.
    bool refresh_panel() {
        protocol::StatusBlock status;
        const protocol::LinkBlock* const plugin = leaven_nx::link();
        if (plugin == nullptr || !leaven_nx::read_status(status)) {
            return false;
        }
        const bool on = leaven_nx::g_control.enabled != 0;
        const char* const notice = save_failed_                         ? tr("Applied, but it could not be saved")
            : kept_out_ != lsfg::start_guard::Kept::no                  ? tr("leaven_nx stays out of this game: see below")
            : on && (status.flags & protocol::status_off_at_start) != 0 ? tr("Restart the game to start generating")
            : (status.flags & protocol::status_antialiasing_off_at_start) != 0
            ? tr("Restart the game for the antialiasing")
            : (status.flags & protocol::status_upscale_off_at_start) != 0 ? tr("Restart the game for the upscaler")
            : on && status.reserve_needed_mb != 0 && status.active_mode == protocol::GenerationMode::off
            ? tr("Not enough memory: Advanced, Memory")
            : nullptr;
        const protocol::ControlBlock& control = leaven_nx::g_control;
        const bool docked = (status.flags & protocol::status_docked) != 0;
        const bool upscales = (docked ? control.upscale_docked : control.upscale_handheld).mode != protocol::UpscaleMode::off;
        const std::string left_out = tr("Off") + std::string(leaven_nx::upscale_left_out(status.flags));
        // On, and the game's picture is already as large as its window.
        const bool nothing = upscales && leaven_nx::upscale_left_out(status.flags)[0] == '\0'
            && status.render_width >= status.swapchain_width && status.render_height >= status.swapchain_height;
        leaven_nx::status_panel::describe(
            panel_, status, plugin->diag, on, notice, nothing ? tr("Nothing to upscale") : left_out.c_str());
        return true;
    }

    bool settable_{};
    bool save_failed_{};
    bool shown_unsaved_{};
    lsfg::start_guard::Kept kept_out_{};
    std::uint32_t tick_{};
    tsl::elm::ListItem* community_{};
    std::uint32_t community_version_{};
    std::uint32_t changes_{};
    leaven_nx::status_panel::Panel panel_;
};

class LeavenNxOverlay : public tsl::Overlay {
public:
    void initServices() override {
        // Ultrahand's frosted glass reads the game's pictures, at times as its
        // debugger: over the game whose frames and costs are shown here, no.
        ult::useFrostedGlass = false;
        start_language();
        g_salty = leaven_nx::saltynx::available();
        if (g_salty) {
            g_mapped = map_shared_memory();
        }
        find_game();
        leaven_nx::clocks::open();
        if (g_mapped) {
            leaven_nx::start_notice::start();
        }
    }

    void exitServices() override {
        leaven_nx::community::stop();
        leaven_nx::start_notice::stop();
        leaven_nx::clocks::close();
        leaven_nx::refresh::abort_test();
        if (g_mapped) {
            shmemClose(&_sharedmemory);
        }
    }

    // Out of sight while the game was closed and opened again, the overlay
    // kept that one's pages and settings, and the first one touched put all
    // of them over the new one's profile: Splatoon 2 lost "Scale generated
    // frame once", and with it the memory to generate. Every page made
    // again, from the game that is open now.
    void onShow() override {
        // Another language chosen in the app since: the pages are made again
        // too. The notice's thread asks for texts, so it waits.
        const std::size_t wanted = wanted_language();
        const bool other_language = wanted != language::current();
        if (other_language) {
            leaven_nx::start_notice::stop();
            speak(wanted);
            if (g_mapped) {
                leaven_nx::start_notice::start();
            }
        }
        if (!other_language && leaven_nx::game_process() == g_process && runtime_answers() == g_runtime) {
            return;
        }
        tsl::hlp::doWithSmSession([] { find_game(); });
        constexpr std::uint32_t every_page = 0xFFFF;
        tsl::swapTo<HomeGui>(SwapDepth(every_page));
    }

    // A refresh under test goes back as soon as the overlay is out of sight.
    void onHide() override {
        leaven_nx::push_waiting();
        leaven_nx::refresh::abort_test();
        // Once for each start of a game: who is trying things knows by then.
        if (leaven_nx::g_unsaved && told_ != leaven_nx::g_control_process && leaven_nx::game_process() == leaven_nx::g_control_process
            && tsl::notification != nullptr) {
            told_ = leaven_nx::g_control_process;
            tsl::notification->show(tr("Changes not saved: lost when the game closes"), 24, 20, "", "leaven_nx", 4000);
        }
    }

private:
    std::uint64_t told_{};

public:

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return initially<HomeGui>();
    }
};

} // namespace

int main(int argc, char** argv) {
    return tsl::loop<LeavenNxOverlay>(argc, argv);
}
