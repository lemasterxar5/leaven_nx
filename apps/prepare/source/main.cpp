// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// leaven_nx's app: prepares the shaders, chooses each game's settings and
// updates leaven_nx, outside the games. The pages are in app/, the console
// in console/.

#include "app/install.hpp"
#include "app/ui.hpp"
#include "console/community_job.hpp"
#include "console/library.hpp"
#include "console/preview.hpp"
#include "console/profiles.hpp"
#include "console/screen.hpp"
#include "console/shaders_job.hpp"
#include "console/updater.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/version.hpp>

#include <switch.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The translations in texts/ (cmake/LsfgLanguage.cmake).
[[nodiscard]] const lsfg::language::Table& app_texts() noexcept;

namespace {

namespace language = lsfg::language;
using namespace leaven;
using namespace leaven::console;
using lsfg::plugin::framegen::Gpu;

constexpr const char* root = "sdmc:/";
constexpr const char* app_path = "sdmc:/switch/leaven_nx/prepare.nro";
constexpr const char* log_path = "sdmc:/switch/leaven_nx/app.log";

// What went well and what did not, for a report: this start's alone.
[[gnu::format(printf, 1, 2)]] void note(const char* const pattern, ...) {
    static bool first = true;
    std::FILE* const file = std::fopen(log_path, first ? "w" : "a");
    first = false;
    if (file == nullptr) {
        return;
    }
    std::va_list list;
    va_start(list, pattern);
    std::vfprintf(file, pattern, list);
    va_end(list);
    std::fputc('\n', file);
    std::fclose(file);
}

[[nodiscard]] bool on_tv() noexcept {
    return appletGetOperationMode() == AppletOperationMode_Console;
}

// The language the console is set to, "es-419" for one.
[[nodiscard]] std::string console_language() {
    std::uint64_t code = 0;
    if (R_FAILED(setInitialize())) {
        return {};
    }
    const bool known = R_SUCCEEDED(setGetSystemLanguage(&code));
    setExit();
    std::array<char, sizeof(code) + 1U> text{};
    std::memcpy(text.data(), &code, sizeof(code));
    return known ? std::string(text.data()) : std::string{};
}

class Console final : public app::Host {
public:
    Console(Preview& preview, Screen& screen, const bool full_memory)
        : preview_(preview), screen_(screen) {
        library_.icon_side = full_memory ? 256U : 128U;
        health_.full_memory = full_memory;
        library_.look(true);
        language::start(app_texts());
        language::use(language::pick(language_, console_language_));
        note("language: %s, the console in %s, chosen %s", language::all[language::current()].code.data(),
            console_language_.c_str(), language_.empty() ? "none" : language_.c_str());
    }
    ~Console() override {
        library_.stop();
        community_.stop();
        updater_.stop();
        shaders_.stop();
        shaders_.wait();
        appletSetAutoSleepDisabled(false);
        if (busy_) {
            appletUnlockExit();
        }
    }

    // Once a frame, between the screen's begin() and draw().
    void frame() {
        if (std::optional<app::Health> seen = library_.health()) {
            health_ = std::move(*seen);
            note("saltynx %d running %d log %d plugin %d on %d overlay %d dll %d (%s) shaders %u full memory %d",
                health_.saltynx, health_.saltynx_running, health_.log, health_.plugin, health_.plugin_on, health_.overlay,
                health_.dll, health_.dll_version.c_str(), health_.prepared, health_.full_memory);
            // Once, and never while anything of the card is being put right.
            if (!asked_ && health_.update_check && health_.plugin) {
                updater_.check(true);
            }
            asked_ = true;
            if (!packed_ && health_.prepared != 0) {
                packed_ = true;
                shaders_.pack();
            }
        }
        bool more = true;
        for (int index = 0; index < 2 && more; ++index) {
            std::optional<FoundGame> found = library_.game();
            if (!found) {
                more = false;
                break;
            }
            const auto place = static_cast<std::uint32_t>(games_.size());
            if (!found->icon.empty() && screen_.add_icon(place, found->icon, library_.icon_side)) {
                found->game.icon = app::textures::first_icon + static_cast<app::Texture>(place);
            }
            games_.push_back(std::move(found->game));
        }
        if (loading_ && !more && !library_.looking()) {
            loading_ = false;
            note("%zu games, %u homebrew left out", games_.size(), library_.homebrew());
        }
        if (look_ && !library_.looking()) {
            look_ = false;
            library_.look(false);
        }
        const bool busy = shaders_.busy() || updater_.busy();
        if (busy != busy_) {
            busy_ = busy;
            appletSetAutoSleepDisabled(busy);
            // Closed from the HOME menu, it still ends what it is writing.
            static_cast<void>(busy ? appletLockExit() : appletUnlockExit());
            if (!busy) {
                const app::ShaderWork made = shaders_.work();
                if (made.state != app::ShaderWork::State::idle) {
                    health_.prepared = made.prepared;
                    note("shaders: %u on the card %s", made.prepared, made.problem.c_str());
                    preview_.read_again();
                }
                note("one file for the games: %s", shaders_.packed());
                const app::UpdateWork update = updater_.work();
                if (update.state != app::UpdateWork::State::idle) {
                    note("update: state %d %s", static_cast<int>(update.state), update.problem.c_str());
                }
                if (update.state == app::UpdateWork::State::done) {
                    look_ = true;
                }
            }
        }
    }

    [[nodiscard]] const char* version() const override {
        return LSFG_APP_VERSION;
    }
    [[nodiscard]] bool docked() const override {
        return on_tv();
    }
    [[nodiscard]] std::string language() const override {
        return language_;
    }
    [[nodiscard]] bool speak(const std::string_view code) override {
        language_ = code;
        language::use(language::pick(language_, console_language_));
        return language::write_choice(language::choice_file, code);
    }
    [[nodiscard]] const app::Health& health() const override {
        return health_;
    }
    void look_again() override {
        look_ = true;
    }
    [[nodiscard]] bool turn_plugin(const bool on) override {
        const std::string from = std::string(root) + (on ? app::places::plugin_off : app::places::plugin);
        const std::string to = std::string(root) + (on ? app::places::plugin : app::places::plugin_off);
        if (app::file_exists(from)) {
            static_cast<void>(std::remove(to.c_str()));
            if (std::rename(from.c_str(), to.c_str()) != 0) {
                return false;
            }
        }
        health_.plugin_on = app::file_exists(std::string(root) + app::places::plugin);
        return health_.plugin_on == on;
    }
    [[nodiscard]] bool turn_log(const bool on) override {
        health_.log = turn_flag(app::places::log_flag, on);
        return health_.log == on;
    }
    [[nodiscard]] bool turn_safe_start(const bool on) override {
        health_.safe_start = !turn_flag(app::places::no_safe_start, !on);
        return health_.safe_start == on;
    }
    [[nodiscard]] bool turn_update_check(const bool on) override {
        health_.update_check = !turn_flag(app::places::no_update_check, !on);
        return health_.update_check == on;
    }

    [[nodiscard]] const std::vector<app::Game>& games() const override {
        return games_;
    }
    [[nodiscard]] bool games_loading() const override {
        return loading_;
    }
    [[nodiscard]] bool load(const std::uint64_t id, app::Values& out) override {
        profiles::Loaded loaded = profiles::load(root, id);
        out = loaded.values;
        return loaded.readable;
    }
    [[nodiscard]] bool save(const std::uint64_t id, const app::Values& values) override {
        const bool saved = profiles::save(root, id, values);
        if (saved) {
            mark(id, values);
        } else {
            note("the profile of %016lX was not saved", id);
        }
        return saved;
    }
    [[nodiscard]] bool forget(const std::uint64_t id) override {
        const bool gone = profiles::forget(root, id);
        if (gone) {
            mark(id, app::Values{});
        }
        return gone;
    }
    [[nodiscard]] bool try_again(const std::uint64_t id) override {
        const bool done = profiles::try_again(root, id);
        for (app::Game& game : games_) {
            if (game.id == id && done) {
                game.kept = app::Kept::no;
            }
        }
        return done;
    }

    void look_community() override {
        community_.look();
    }
    [[nodiscard]] app::CommunityWork community_work() override {
        return community_.work();
    }
    [[nodiscard]] std::string packed(const std::uint64_t id) override {
        return app::pack_profile(profiles::text(root, id));
    }
    [[nodiscard]] bool use(const std::uint64_t id, const app::SharedProfile& shared) override {
        const bool done = profiles::use(root, id, shared);
        note("the community's profile %u for %016lX %s", shared.number, id, done ? "in place" : "was not written");
        mark(id, profiles::load(root, id).values);
        return done;
    }
    [[nodiscard]] bool kept_aside(const std::uint64_t id) override {
        return profiles::kept_aside(root, id);
    }
    [[nodiscard]] bool bring_back(const std::uint64_t id) override {
        const bool done = profiles::bring_back(root, id);
        mark(id, profiles::load(root, id).values);
        return done;
    }

    void prepare_shaders() override {
        preview_.release();
        shaders_.start(health_.prepared >= app::Health::configurations);
    }
    void stop_shaders() override {
        shaders_.stop();
    }
    [[nodiscard]] app::ShaderWork shader_work() override {
        return shaders_.work();
    }

    void check_update() override {
        updater_.check();
    }
    void install_update(const bool saltynx_too) override {
        updater_.install(saltynx_too);
    }
    [[nodiscard]] app::UpdateWork update_work() override {
        return updater_.work();
    }
    [[nodiscard]] std::string new_version() override {
        return updater_.newer();
    }
    void restart() override {
        if (envHasNextLoad()) {
            envSetNextLoad(app_path, app_path);
        }
        restart_ = true;
    }
    [[nodiscard]] bool restarting() const noexcept {
        return restart_;
    }

    void preview(const app::PreviewAsk& ask) override {
        preview_.ask(ask);
    }
    [[nodiscard]] const app::PreviewState& preview_state() const override {
        return preview_.state();
    }

private:
    // A file that is there or not: what it says now.
    [[nodiscard]] static bool turn_flag(const char* const place, const bool there) {
        const std::string flag = std::string(root) + place;
        if (there) {
            app::make_folders(root, place);
            static_cast<void>(app::write_file(flag, {}));
        } else {
            static_cast<void>(std::remove(flag.c_str()));
        }
        return app::file_exists(flag);
    }

    void mark(const std::uint64_t id, const app::Values& values) noexcept {
        for (app::Game& game : games_) {
            if (game.id == id) {
                game.generating = values.control.enabled != 0;
                game.upscaling = values.control.upscale_docked.mode != app::protocol::UpscaleMode::off;
                game.smoothing = values.control.antialiasing != app::protocol::Antialiasing::off;
                // Another profile is tried at the game's next start.
                game.kept = profiles::kept(root, id).out;
            }
        }
    }

    Preview& preview_;
    Screen& screen_;
    Library library_{root};
    ShadersJob shaders_;
    Updater updater_{root, LSFG_APP_VERSION};
    CommunityJob community_;
    app::Health health_;
    std::string language_{language::read_choice(language::choice_file)};
    const std::string console_language_{console_language()};
    std::vector<app::Game> games_;
    bool loading_{true};
    bool look_{};
    bool busy_{};
    bool packed_{};  // the single file looked at, once
    bool asked_{};   // for a new version, by itself
    bool restart_{};
};

class Controls {
public:
    Controls() {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad_);
        // What is held from the homebrew menu is not for this app.
        padUpdate(&pad_);
        hidInitializeTouchScreen();
    }

    [[nodiscard]] app::Input read(const float seconds) {
        padUpdate(&pad_);
        const std::uint64_t down = padGetButtonsDown(&pad_);
        const std::uint64_t held = padGetButtons(&pad_);
        app::Input in;
        in.seconds = seconds;
        // Not the right stick's: it turns the model.
        const std::array<std::pair<std::uint64_t, bool app::Input::*>, 4> ways{{
            {HidNpadButton_Up | HidNpadButton_StickLUp, &app::Input::up},
            {HidNpadButton_Down | HidNpadButton_StickLDown, &app::Input::down},
            {HidNpadButton_Left | HidNpadButton_StickLLeft, &app::Input::left},
            {HidNpadButton_Right | HidNpadButton_StickLRight, &app::Input::right},
        }};
        for (std::size_t index = 0; index < ways.size(); ++index) {
            const auto& [mask, member] = ways[index];
            if ((down & mask) != 0) {
                in.*member = true;
                until_[index] = 0.38F;
            } else if ((held & mask) != 0) {
                until_[index] -= seconds;
                if (until_[index] <= 0.0F) {
                    in.*member = true;
                    until_[index] = 0.085F;
                }
            }
        }
        in.a = (down & HidNpadButton_A) != 0;
        in.b = (down & HidNpadButton_B) != 0;
        in.x = (down & HidNpadButton_X) != 0;
        in.y = (down & HidNpadButton_Y) != 0;
        in.l = (down & HidNpadButton_L) != 0;
        in.r = (down & HidNpadButton_R) != 0;
        in.zl = (down & HidNpadButton_ZL) != 0;
        in.zr = (down & HidNpadButton_ZR) != 0;
        in.plus = (down & HidNpadButton_Plus) != 0;
        in.minus = (down & HidNpadButton_Minus) != 0;
        const HidAnalogStickState stick = padGetStickPos(&pad_, 1);
        in.turn_x = static_cast<float>(stick.x) / static_cast<float>(JOYSTICK_MAX);
        in.turn_y = static_cast<float>(stick.y) / static_cast<float>(JOYSTICK_MAX);

        HidTouchScreenState touch{};
        const bool touching = hidGetTouchScreenStates(&touch, 1) != 0 && touch.count > 0;
        if (touching) {
            const auto x = static_cast<float>(touch.touches[0].x);
            const auto y = static_cast<float>(touch.touches[0].y);
            if (!touching_) {
                start_x_ = x;
                start_y_ = y;
                moved_ = false;
            } else {
                moved_ = moved_ || std::abs(x - start_x_) > 14.0F || std::abs(y - start_y_) > 14.0F;
                in.dragged = moved_ ? y - last_y_ : 0.0F;
            }
            last_y_ = y;
            in.touching = true;
        } else if (touching_ && !moved_) {
            in.tapped = true;
        }
        in.touch_x = start_x_;
        in.touch_y = start_y_;
        touching_ = touching;
        return in;
    }

private:
    PadState pad_{};
    std::array<float, 4> until_{};
    bool touching_{};
    bool moved_{};
    float start_x_{};
    float start_y_{};
    float last_y_{};
};

// Sixtieths of a second that went by, whatever the screen's rate: the TV's
// can be 120. Counted in whole refreshes, or the example would stumble.
class Pace {
public:
    [[nodiscard]] unsigned ticks(const double seconds) noexcept {
        if (seconds < 0.05) {
            usual_ += (seconds - usual_) * 0.06;
        }
        const double refresh = std::abs(usual_ - 1.0 / 60.0) < 0.0022 ? 1.0 / 60.0
            : std::abs(usual_ - 1.0 / 120.0) < 0.0015                 ? 1.0 / 120.0
                                                                      : usual_;
        const double refreshes = std::max(1.0, std::round(seconds / refresh));
        owed_ += std::min(refreshes * refresh * 60.0, 6.0);
        const double whole = std::floor(owed_ + 0.001);
        owed_ -= whole;
        return static_cast<unsigned>(whole);
    }

private:
    double usual_{1.0 / 60.0};
    double owed_{};
};

// Until the player leaves. False when the graphics could not start.
[[nodiscard]] bool run(Gpu& gpu) {
    Screen screen;
    if (!screen.create(gpu.device(), on_tv())) {
        note("the screen could not be made");
        return false;
    }
    auto preview = std::make_unique<Preview>(gpu, screen);
    if (!preview->create()) {
        note("the example's model could not be made");
        return false;
    }

    app::Font font;
    constexpr std::size_t simplified_face = 2;  // its place among these
    for (const PlSharedFontType type : {PlSharedFontType_Standard, PlSharedFontType_NintendoExt, PlSharedFontType_ChineseSimplified,
             PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional, PlSharedFontType_KO}) {
        PlFontData data{};
        if (R_SUCCEEDED(plGetSharedFontByType(&data, type))) {
            static_cast<void>(font.add(static_cast<const unsigned char*>(data.address)));
        }
    }
    font.scale(static_cast<float>(screen.height()) / app::screen_height);
    app::Canvas canvas(font);

    const AppletType type = appletGetAppletType();
    Console console(*preview, screen, type == AppletType_Application || type == AppletType_SystemApplication);
    app::App pages(console);
    Controls controls;
    Pace pace;
    bool docked = on_tv();
    note("started, %u lines", screen.height());

    std::string told;
    double shown_for = 0.0;
    unsigned shown_frames = 0;
    bool measured = false;
    std::uint64_t before = armGetSystemTick();
    while (appletMainLoop() && !pages.wants_exit() && !console.restarting()) {
        if (docked != on_tv()) {
            docked = on_tv();
            if (!screen.resize(docked)) {
                note("the screen could not change to %s", docked ? "the TV" : "handheld");
                break;
            }
            font.scale(static_cast<float>(screen.height()) / app::screen_height);
        }
        const std::uint64_t now = armGetSystemTick();
        const double seconds = static_cast<double>(armTicksToNs(now - before)) / 1e9;
        before = now;

        font.eastern(language::all[language::current()].code == "zh" ? simplified_face : 0U);

        screen.begin();
        console.frame();
        // What was asked for in the last frame, so that this one draws the
        // picture whose place it knows.
        preview->update(pace.ticks(seconds));
        pages.frame(controls.read(static_cast<float>(std::min(seconds, 0.1))), canvas);
        screen.draw(canvas);

        if (const app::PreviewState& state = preview->state(); state.problem != told) {
            told = state.problem;
            note("example: %s", told.empty() ? "working" : told.c_str());
        }
        // Once, after ten seconds of it: how it really goes here.
        if (preview->state().ready) {
            shown_for += seconds;
            ++shown_frames;
        }
        if (!measured && shown_for > 10.0) {
            measured = true;
            const app::PreviewState& state = preview->state();
            note("example: %u of %u frames generated at %ux%u in %.2f ms, the screen at %.1f fps", preview->generated(),
                preview->seen(), state.made_width, state.made_height, static_cast<double>(state.generate_ms),
                static_cast<double>(shown_frames) / shown_for);
        }
    }
    pages.leave();
    const app::PreviewState& last = preview->state();
    note("closed; example %ux%u from %ux%u, %.2f ms generating, %.2f ms upscaling", last.width, last.height, last.made_width,
        last.made_height, static_cast<double>(last.generate_ms), static_cast<double>(last.upscale_ms));
    return true;
}

} // namespace

extern "C" void userAppInit() {
    socketInitializeDefault();
    plInitialize(PlServiceType_User);
}

extern "C" void userAppExit() {
    plExit();
    socketExit();
}

int main() {
    bool started = false;
    {
        auto gpu = std::make_unique<Gpu>();
        const lsfg::ErrorCode made = gpu->create(256U << 10U);
        if (lsfg::succeeded(made)) {
            started = run(*gpu);
        } else {
            const std::string_view name = lsfg::error_name(made);
            note("the graphics could not start: %.*s", static_cast<int>(name.size()), name.data());
        }
        // The plugin's never ends with the game's process still there; an
        // app gives the device back to the homebrew menu's.
        const DkDevice device = gpu->device();
        gpu.reset();
        if (device != nullptr) {
            dkDeviceDestroy(device);
        }
    }
    if (started) {
        return 0;
    }
    consoleInit(nullptr);
    std::printf("leaven_nx could not start its graphics.\n\nClose any open game and try again.\n"
                "What happened is in /switch/leaven_nx/app.log\n\nPress + to exit.\n");
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if ((padGetButtonsDown(&pad) & HidNpadButton_Plus) != 0U) {
            break;
        }
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    return 0;
}
