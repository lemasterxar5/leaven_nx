// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// lsfg switch.ovl: frame generation, Mako and the docked refresh unlock, on
// its own. It needs SaltyNX and lsfg switch's plugin, not FPSLocker, which
// can be installed beside it.

#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include "saltynx_client.hpp"

#include <cstdint>

// SaltyNX's shared memory, mapped once at start: the runtime's link block is
// in it. lsfg_switch_menu.hpp reads it through this name.
inline SharedMemory _sharedmemory{};

#include "lsfg_switch_menu.hpp"
#include "refresh_page.hpp"
#include "start_notice.hpp"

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
    if (R_FAILED(lsfg_switch::saltynx::shared_memory(handle))) {
        return false;
    }
    shmemLoadRemote(&_sharedmemory, handle, 0x1000, Perm_Rw);
    return R_SUCCEEDED(shmemMap(&_sharedmemory));
}

// With sm at hand.
void find_game() {
    g_process = lsfg_switch::game_process();
    g_game_running = g_process != 0;
    g_title_id = 0;
    if (g_game_running && R_SUCCEEDED(pminfoInitialize())) {
        static_cast<void>(pminfoGetProgramId(&g_title_id, g_process));
        pminfoExit();
    }
}

bool runtime_answers() {
    return g_mapped && lsfg_switch::link() != nullptr;
}

class HomeGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", APP_VERSION);
        auto* const list = new tsl::elm::List();

        list->addItem(new tsl::elm::CategoryHeader("Frame generation and Mako"));
        g_runtime = runtime_answers();
        if (!g_salty) {
            list->addItem(new tsl::elm::ListItem("SaltyNX is not running"));
        } else if (!g_game_running) {
            // After a crash: the plugin's block stays in SaltyNX's shared
            // memory until the next game, and is what the crash left.
            if (g_runtime) {
                lsfg_switch::write_dump(false, 0, "sdmc:/switch/lsfg-switch/last-game-dump.txt");
                list->addItem(new tsl::elm::ListItem("Open a game first (last game's state saved)"));
            } else {
                list->addItem(new tsl::elm::ListItem("Open a game first"));
            }
        } else if (!g_runtime) {
            list->addItem(new tsl::elm::ListItem("Plugin not loaded in this game"));
        } else {
            lsfg_switch::write_dump(true, g_title_id);
            auto* const item = new tsl::elm::ListItem("Frame generation and Mako");
            item->setClickListener([](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                tsl::changeTo<lsfg_switch::MainGui>(g_title_id);
                return true;
            });
            list->addItem(item);
        }

        list->addItem(new tsl::elm::CategoryHeader("Display"));
        auto* const refresh = new tsl::elm::ListItem("Docked refresh (up to 120 Hz)");
        refresh->setClickListener([](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            tsl::changeTo<lsfg_switch::refresh::RefreshGui>(g_game_running);
            return true;
        });
        list->addItem(refresh);

        list->addItem(new tsl::elm::CategoryHeader("Memory"));
        auto* const reserves = new tsl::elm::ListItem("Memory set aside per game");
        reserves->setClickListener([](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            tsl::changeTo<lsfg_switch::ReservesGui>();
            return true;
        });
        list->addItem(reserves);

        frame->setContent(list);
        return frame;
    }
};

class LsfgSwitchOverlay : public tsl::Overlay {
public:
    void initServices() override {
        g_salty = lsfg_switch::saltynx::available();
        if (g_salty) {
            g_mapped = map_shared_memory();
        }
        find_game();
        lsfg_switch::clocks::open();
        if (g_mapped) {
            lsfg_switch::start_notice::start();
        }
    }

    void exitServices() override {
        lsfg_switch::start_notice::stop();
        lsfg_switch::clocks::close();
        lsfg_switch::refresh::abort_test();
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
        if (lsfg_switch::game_process() == g_process && runtime_answers() == g_runtime) {
            return;
        }
        tsl::hlp::doWithSmSession([] { find_game(); });
        constexpr std::uint32_t every_page = 0xFFFF;
        tsl::swapTo<HomeGui>(SwapDepth(every_page));
    }

    // A refresh under test goes back as soon as the overlay is out of sight.
    void onHide() override {
        lsfg_switch::push_waiting();
        lsfg_switch::refresh::abort_test();
    }

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return initially<HomeGui>();
    }
};

} // namespace

int main(int argc, char** argv) {
    return tsl::loop<LsfgSwitchOverlay>(argc, argv);
}
