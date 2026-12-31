// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The docked refresh, without a lock: any refresh of SaltyNX's list, with any
// cable or display, once the display has shown it. A refresh not yet allowed
// for this display is tried for 10 seconds and kept only if confirmed in that
// time (ZL + ZR, which a black screen does not invite); otherwise the
// display goes back to what it had. Allowed refreshes are kept, per display,
// in the file SaltyNX reads when it starts
// (sdmc:/SaltySD/plugins/FPSLocker/ExtDisplays/<EDID crc>.ini, the same file
// FPSLocker writes, so both agree when both are installed). The approach is
// FPSLocker's overclock wizard (masagrator, used with permission).

#include "saltynx_client.hpp"

#include <lsfg/common/language.hpp>

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace leaven_nx::refresh {

using lsfg::language::format;
using lsfg::language::tr;

inline constexpr std::uint64_t test_seconds = 10;
inline constexpr const char* test_flag = "sdmc:/SaltySD/test.flag";

// ---- omm: the default resolution of the output (720p or 1080p) ----------

inline Result default_resolution(s32& width, s32& height) {
    Service omm{};
    Result result = 0;
    tsl::hlp::doWithSmSession([&] { result = smGetService(&omm, "omm"); });
    if (R_FAILED(result)) {
        return result;
    }
    struct {
        s32 width;
        s32 height;
    } out{};
    result = serviceDispatchOut(&omm, 11, out);
    serviceClose(&omm);
    if (R_SUCCEEDED(result)) {
        width = out.width;
        height = out.height;
    }
    return result;
}

[[nodiscard]] inline bool docked() {
    return appletGetOperationMode() == AppletOperationMode_Console;
}

// ---- the display's settings file ------------------------------------------

inline std::string settings_path(const std::uint32_t crc) {
    char path[96];
    std::snprintf(path, sizeof(path), "sdmc:/SaltySD/plugins/FPSLocker/ExtDisplays/%08X.ini", static_cast<unsigned>(crc));
    return path;
}

[[nodiscard]] inline bool display_crc(std::uint32_t& crc) {
    SetSysEdid edid{};
    if (R_FAILED(setsysGetEdid(&edid))) {
        return false;
    }
    crc = crc32Calculate(&edid, sizeof(edid));
    return true;
}

[[nodiscard]] inline std::string read_text(const std::string& path) {
    std::string text;
    FILE* const file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return text;
    }
    char buffer[512];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) != 0) {
        text.append(buffer, read);
    }
    std::fclose(file);
    return text;
}

inline const char* mask_key(const bool is720p) {
    return is720p ? "refreshRateAllowed720p" : "refreshRateAllowed";
}

// The mask of one key ("{50,60,120}"), or SaltyNX's default without it.
[[nodiscard]] inline saltynx::RefreshMask parse_mask(const std::string& text, const bool is720p) {
    const std::string key = std::string(mask_key(is720p)) + "={";
    std::size_t at = std::string::npos;
    for (std::size_t from = 0; (from = text.find(key, from)) != std::string::npos; ++from) {
        // refreshRateAllowed= must not match refreshRateAllowed720p=.
        if (from == 0 || text[from - 1] == '\n' || text[from - 1] == '\r' || text[from - 1] == ' ') {
            at = from;
            break;
        }
    }
    if (at == std::string::npos) {
        return saltynx::default_mask;
    }
    saltynx::RefreshMask mask = 0;
    std::size_t index = at + key.size();
    while (index < text.size() && text[index] != '}') {
        std::uint32_t value = 0;
        while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
            value = value * 10U + static_cast<std::uint32_t>(text[index] - '0');
            ++index;
        }
        mask |= saltynx::refresh_bit(value);
        while (index < text.size() && text[index] != '}' && (text[index] < '0' || text[index] > '9')) {
            ++index;
        }
    }
    return mask != 0 ? mask : saltynx::default_mask;
}

inline std::string mask_text(const saltynx::RefreshMask mask) {
    std::string text = "{";
    for (std::size_t index = 0; index < saltynx::refresh_values.size(); ++index) {
        if ((mask & (1U << index)) != 0) {
            if (text.size() > 1) {
                text += ',';
            }
            text += std::to_string(saltynx::refresh_values[index]);
        }
    }
    return text + "}";
}

// Rewrites one key of the file and keeps every other line as it was.
[[nodiscard]] inline bool write_mask(const std::uint32_t crc, const bool is720p, const saltynx::RefreshMask mask) {
    const std::string path = settings_path(crc);
    std::string text = read_text(path);
    if (text.rfind("[Common]", 0) != 0) {
        text = "[Common]\ntvName=Unknown\nrefreshRateAllowed={50,60}\nallowPatchesToForce60InDocked=True\n"
               "matchLowestRefreshRate=False\nbringDefaultRefreshRateWhenOutOfFocus=False\nrefreshRateAllowed720p={50,60}\n";
    }
    const std::string line = std::string(mask_key(is720p)) + "=" + mask_text(mask);
    const std::string key = std::string(mask_key(is720p)) + "=";
    std::string out;
    bool replaced = false;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string current = text.substr(start, end - start);
        if (current.rfind(key, 0) == 0) {
            const bool crlf = !current.empty() && current.back() == '\r';
            current = line + (crlf ? "\r" : "");
            replaced = true;
        }
        out += current;
        out += '\n';
        start = end + 1;
    }
    if (!replaced) {
        out += line + "\n";
    }
    mkdir("sdmc:/SaltySD/plugins", 0777);
    mkdir("sdmc:/SaltySD/plugins/FPSLocker", 0777);
    mkdir("sdmc:/SaltySD/plugins/FPSLocker/ExtDisplays", 0777);
    FILE* const file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = std::fwrite(out.data(), 1, out.size(), file) == out.size();
    std::fclose(file);
    return written;
}

// ---- what the page works on -----------------------------------------------

struct State {
    bool salty{};
    bool docked{};
    bool display_known{};
    std::uint32_t crc{};
    s32 height{};
    bool is720p{};
    saltynx::RefreshMask allowed{saltynx::default_mask};
    std::uint32_t current_hz{60};
    std::uint32_t edid_hz{60};
    std::uint32_t link_rate{};
    std::uint32_t lanes{};

    [[nodiscard]] bool usable() const {
        return salty && docked && (height == 720 || height == 1080);
    }
};

inline State read_state() {
    State state;
    state.salty = saltynx::available();
    state.docked = docked();
    s32 width = 0;
    if (R_SUCCEEDED(default_resolution(width, state.height))) {
        state.is720p = state.height == 720;
    }
    state.display_known = display_crc(state.crc);
    if (state.display_known) {
        state.allowed = parse_mask(read_text(settings_path(state.crc)), state.is720p);
    }
    if (state.salty) {
        std::uint32_t hz = 0;
        if (R_SUCCEEDED(saltynx::get_refresh(hz)) && hz != 0) {
            state.current_hz = hz;
        }
        std::uint32_t edid = 0;
        if (R_SUCCEEDED(saltynx::docked_highest(edid, state.link_rate, state.lanes)) && edid >= 60) {
            state.edid_hz = edid;
        }
    }
    return state;
}

inline const char* link_name(const std::uint32_t rate) {
    switch (rate) {
    case 0x14:
        return "HBR2";
    case 0x0A:
        return "HBR";
    case 0x06:
        return "RBR";
    default:
        return tr("unknown");
    }
}

// ---- the test of one refresh ------------------------------------------------

class TestGui;
inline TestGui* g_test = nullptr;

class TestGui : public tsl::Gui {
public:
    TestGui(const State& state, const std::uint32_t target) : state_(state), target_(target) {
        g_test = this;
        const saltynx::RefreshMask trial = state_.allowed | saltynx::refresh_bit(target_);
        // While the flag is there SaltyNX keeps the allowed list it was given.
        if (FILE* const flag = std::fopen(test_flag, "wb"); flag != nullptr) {
            std::fclose(flag);
        }
        if (R_FAILED(saltynx::set_allowed(trial, state_.is720p)) || R_FAILED(saltynx::set_refresh(target_))) {
            finish(false);
            tell(format(tr("%u Hz was refused by SaltyNX.\nBack at %u Hz."), static_cast<unsigned>(target_),
                static_cast<unsigned>(state_.current_hz)));
            return;
        }
        start_ = armGetSystemTick();
        testing_ = true;
    }

    ~TestGui() override {
        if (g_test == this) {
            g_test = nullptr;
        }
        if (testing_) {
            finish(false);
        }
    }

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Docked refresh test"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            renderer->drawString(text_, false, x, y + 24, 20, renderer->a(0xFFFF));
        }), 220);
        frame->setContent(list);
        return frame;
    }

    void update() override {
        if (!testing_) {
            return;
        }
        const std::uint64_t elapsed = armTicksToNs(armGetSystemTick() - start_) / 1'000'000'000ULL;
        if (elapsed >= test_seconds) {
            finish(false);
            tell(format(tr("Not confirmed: back at %u Hz.\n\n%u Hz stays locked for this display."),
                static_cast<unsigned>(state_.current_hz), static_cast<unsigned>(target_)));
            return;
        }
        tell(format(tr("The display is at %u Hz.\n\nIf the picture is fine, press ZL + ZR together to keep it.\n\n"
                       "Going back in %u s. B goes back now."),
            static_cast<unsigned>(target_), static_cast<unsigned>(test_seconds - elapsed)));
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState& touch, HidAnalogStickState left,
        HidAnalogStickState right) override;

    // The overlay closed or hid with the test running: back to what was there.
    void abort() {
        if (testing_) {
            finish(false);
        }
    }

private:
    // As many lines as the page's width needs.
    void tell(const std::string& text) {
        text_.clear();
        for (const std::string& line : lsfg::language::wrap(text, 34.0F,
                 [](const std::string_view letter) { return static_cast<float>(lsfg::language::columns(letter)); })) {
            text_.append(line).append("\n");
        }
    }

    void finish(const bool keep) {
        testing_ = false;
        if (keep) {
            const saltynx::RefreshMask kept = state_.allowed | saltynx::refresh_bit(target_);
            static_cast<void>(saltynx::set_allowed(kept, state_.is720p));
            if (state_.display_known) {
                static_cast<void>(write_mask(state_.crc, state_.is720p, kept));
            }
        } else {
            static_cast<void>(saltynx::set_allowed(state_.allowed, state_.is720p));
            static_cast<void>(saltynx::set_refresh(state_.current_hz));
        }
        std::remove(test_flag);
    }

    State state_;
    std::uint32_t target_;
    std::uint64_t start_{};
    bool testing_{};
    std::string text_;
};

inline void abort_test() {
    if (g_test != nullptr) {
        g_test->abort();
    }
}

// ---- the page ---------------------------------------------------------------

inline bool sys_dock_installed() {
    DIR* const contents = opendir("sdmc:/atmosphere/contents");
    if (contents == nullptr) {
        return false;
    }
    bool found = false;
    while (const dirent* const entry = readdir(contents)) {
        char path[320];
        std::snprintf(path, sizeof(path), "sdmc:/atmosphere/contents/%s/toolbox.json", entry->d_name);
        const std::string text = read_text(path);
        if (text.find("sys-dock") != std::string::npos) {
            found = true;
            break;
        }
    }
    closedir(contents);
    return found;
}

[[nodiscard]] inline bool is_oled() {
    SetSysProductModel model = SetSysProductModel_Invalid;
    return R_SUCCEEDED(setsysGetProductModel(&model)) && model == SetSysProductModel_Aula;
}

class RefreshGui : public tsl::Gui {
public:
    explicit RefreshGui(const bool game_running) : game_running_(game_running), state_(read_state()) {
        if (is_oled()) {
            sys_dock_ = sys_dock_installed() ? tr("sys-dock: installed") : tr("sys-dock: not installed (needed on OLED)");
        }
    }

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Docked refresh"));
        auto* const list = new tsl::elm::List();

        header_ = lsfg::language::wrap(format(tr("Now %u Hz at %dp. Display reports %u Hz, %s."), static_cast<unsigned>(state_.current_hz),
            static_cast<int>(state_.height), static_cast<unsigned>(state_.edid_hz), link_name(state_.link_rate)), 40.0F,
            [](const std::string_view letter) { return static_cast<float>(lsfg::language::columns(letter)); });
        if (!sys_dock_.empty()) {
            header_.push_back(sys_dock_);
        }
        list->addItem(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32, s32) {
            s32 at = y + 20;
            for (const std::string& line : header_) {
                renderer->drawString(line, false, x, at, 16, renderer->a(0xFFFF));
                at += 21;
            }
        }), static_cast<u16>(18U + 21U * header_.size()));

        if (!state_.salty) {
            list->addItem(new tsl::elm::ListItem(tr("SaltyNX is not running")));
            frame->setContent(list);
            return frame;
        }
        if (!state_.docked) {
            list->addItem(new tsl::elm::ListItem(tr("Only in the dock")));
            frame->setContent(list);
            return frame;
        }
        if (state_.height != 720 && state_.height != 1080) {
            list->addItem(new tsl::elm::ListItem(tr("Only at 720p or 1080p")));
            frame->setContent(list);
            return frame;
        }

        list->addItem(new tsl::elm::CategoryHeader(tr("Unlocked: set now")));
        for (const std::uint8_t hz : saltynx::refresh_values) {
            if (hz < 50 || (state_.allowed & saltynx::refresh_bit(hz)) == 0) {
                continue;
            }
            auto* const item = new tsl::elm::ListItem(format(tr("%u Hz"), static_cast<unsigned>(hz)), hz == state_.current_hz ? tr("now") : "");
            item->setClickListener([this, hz, item](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                const bool done = R_SUCCEEDED(saltynx::set_refresh(hz));
                if (done) {
                    state_.current_hz = hz;
                }
                item->setValue(done ? tr("set") : tr("refused"));
                return true;
            });
            list->addItem(item);
        }

        list->addItem(new tsl::elm::CategoryHeader(tr("Unlock: 10 s to confirm")));
        if (game_running_) {
            list->addItem(new tsl::elm::ListItem(tr("Close the game to unlock more")));
        } else {
            for (const std::uint8_t hz : saltynx::refresh_values) {
                if (hz <= 60 || (state_.allowed & saltynx::refresh_bit(hz)) != 0) {
                    continue;
                }
                auto* const item = new tsl::elm::ListItem(format(tr("Try %u Hz"), static_cast<unsigned>(hz)));
                item->setClickListener([this, hz](const u64 keys) {
                    if ((keys & HidNpadButton_A) == 0) {
                        return false;
                    }
                    tsl::changeTo<TestGui>(state_, hz);
                    return true;
                });
                list->addItem(item);
            }
        }

        list->addItem(new tsl::elm::CategoryHeader(tr("Reset")));
        auto* const reset = new tsl::elm::ListItem(tr("Lock this display to 50 and 60 Hz"));
        reset->setClickListener([this, reset](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            const bool done = R_SUCCEEDED(saltynx::set_refresh(60))
                && R_SUCCEEDED(saltynx::set_allowed(saltynx::default_mask, state_.is720p))
                && (!state_.display_known || write_mask(state_.crc, state_.is720p, saltynx::default_mask));
            reset->setValue(done ? tr("done") : tr("failed"));
            return true;
        });
        list->addItem(reset);

        frame->setContent(list);
        return frame;
    }

private:
    bool game_running_;
    State state_;
    std::string sys_dock_;
    std::vector<std::string> header_;
};

// After RefreshGui: back to a page that reads the display's settings again.
inline bool TestGui::handleInput(const u64 keysDown, const u64 keysHeld, const HidTouchState&, HidAnalogStickState,
    HidAnalogStickState) {
    if (testing_ && (keysHeld & HidNpadButton_ZL) != 0 && (keysHeld & HidNpadButton_ZR) != 0) {
        finish(true);
        tell(format(tr("%u Hz kept and allowed for this display.\n\nB goes back."), static_cast<unsigned>(target_)));
        return true;
    }
    if ((keysDown & HidNpadButton_B) != 0) {
        if (testing_) {
            finish(false);
        }
        tsl::goBack(2);
        tsl::changeTo<RefreshGui>(false);
        return true;
    }
    return testing_;  // nothing else moves the page while the test runs
}

} // namespace leaven_nx::refresh
