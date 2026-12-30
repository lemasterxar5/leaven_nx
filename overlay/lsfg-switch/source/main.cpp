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

namespace protocol = lsfg::protocol;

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

} // namespace

inline void lsfg_switch::add_console_items(tsl::elm::List* const list) {
    list->addItem(new tsl::elm::CategoryHeader("Any game"));
    auto* const refresh = new tsl::elm::ListItem("Docked refresh (up to 120 Hz)");
    refresh->setClickListener([](const u64 keys) {
        if ((keys & HidNpadButton_A) == 0) {
            return false;
        }
        tsl::changeTo<lsfg_switch::refresh::RefreshGui>(g_game_running);
        return true;
    });
    list->addItem(refresh);
    auto* const reserves = new tsl::elm::ListItem("Memory set aside per game");
    reserves->setClickListener([](const u64 keys) {
        if ((keys & HidNpadButton_A) == 0) {
            return false;
        }
        tsl::changeTo<lsfg_switch::ReservesGui>();
        return true;
    });
    list->addItem(reserves);
}

namespace {

// "Avanzado" with no game to set: what needs none.
class ConsoleGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", "Avanzado");
        auto* const list = new tsl::elm::List();
        lsfg_switch::add_console_items(list);
        frame->setContent(list);
        return frame;
    }
};

// The main page: LSFG on or off in the open game, the upscaler, and all the
// rest in "Avanzado".
class HomeGui : public tsl::Gui {
public:
    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("lsfg switch", APP_VERSION);
        auto* const list = new tsl::elm::List();

        g_runtime = runtime_answers();
        settable_ = g_salty && g_game_running && g_runtime;
        if (!g_salty) {
            list->addItem(new tsl::elm::ListItem("SaltyNX no está en marcha"));
        } else if (!g_game_running) {
            // After a crash: the plugin's block stays in SaltyNX's shared
            // memory until the next game, and is what the crash left.
            if (g_runtime) {
                lsfg_switch::write_dump(false, 0, "sdmc:/switch/lsfg-switch/last-game-dump.txt");
            }
            list->addItem(new tsl::elm::ListItem("Abre un juego primero"));
        } else if (!g_runtime) {
            list->addItem(new tsl::elm::ListItem("El plugin no está en este juego"));
        } else {
            lsfg_switch::load_control();
            lsfg_switch::write_dump(true, g_title_id);
            auto* const lsfg = new tsl::elm::ToggleListItem("LSFG", lsfg_switch::g_control.enabled != 0);
            lsfg->setStateChangedListener([this](const bool state) {
                unsaved_ = !lsfg_switch::turn_generation(g_title_id, state);
            });
            list->addItem(lsfg);
            // Empty while there is nothing to do about it.
            list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
                renderer->drawString(notice_, false, x, y + 22, 16, renderer->a(0xF88F));
            }), 34);
            auto* const upscaler = new tsl::elm::ListItem("Escalador");
            upscaler->setClickListener([](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                tsl::changeTo<lsfg_switch::UpscaleGui>(g_title_id);
                return true;
            });
            list->addItem(upscaler);
        }

        auto* const advanced = new tsl::elm::ListItem("Avanzado");
        advanced->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            if (settable_) {
                tsl::changeTo<lsfg_switch::MainGui>(g_title_id);
            } else {
                tsl::changeTo<ConsoleGui>();
            }
            return true;
        });
        list->addItem(advanced);

        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (!settable_) {
            return;
        }
        ++tick_;
        lsfg_switch::clocks::sample();
        if (tick_ % 15 != 0) {
            return;
        }
        protocol::StatusBlock status;
        // Not once the game is gone: the last dump is what tells why.
        if (!lsfg_switch::read_status(status)) {
            return;
        }
        if (tick_ % 120 == 0) {
            lsfg_switch::write_dump(true, g_title_id);
        }
        const bool on = lsfg_switch::g_control.enabled != 0;
        notice_ = unsaved_                                                      ? "Aplicado, pero no se pudo guardar"
            : on && (status.flags & protocol::status_off_at_start) != 0         ? "Reinicia el juego para que empiece"
            : on && status.reserve_needed_mb != 0 && status.active_mode == protocol::GenerationMode::off
            ? "Falta memoria: Avanzado, \"Plugin asks for\""
                                                                                : "";
    }

private:
    bool settable_{};
    bool unsaved_{};
    std::uint32_t tick_{};
    const char* notice_{""};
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
