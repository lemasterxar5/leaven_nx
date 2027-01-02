// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The community's profiles for the open game: what others use in it, each
// with how far it is to be trusted and what it measured, put in with one
// button; and the player's own sent the same way, with what is measured here.
// The network is used from a thread of its own, and only the open game's
// title ID is asked for. Nothing of the player is sent.

#include "leaven_nx_menu.hpp"

#include <lsfg/common/community.hpp>
#include <lsfg/common/network.hpp>

#include <curl/curl.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace leaven_nx::community {

namespace shared = lsfg::community;
using lsfg::language::english;
using shared::Shared;
using shared::Trust;

// ---- the network's thread ---------------------------------------------------

enum class Look : std::uint8_t { none, looking, ready, offline, failed };
enum class Send : std::uint8_t { none, sending, sent, offline, closed, later, refused };

struct Found {
    std::uint64_t game{};
    Look look{};
    std::shared_ptr<const shared::List> list;
    std::string name;  // the game's, in English when it has one
};

inline std::mutex g_mutex;
inline Found g_found;
inline std::atomic<Send> g_send{Send::none};
inline std::atomic<std::uint32_t> g_version{};  // another when g_found changes
inline std::atomic<std::uint64_t> g_looked{};   // when, in the system's ticks
inline std::atomic<bool> g_stop{};
inline std::atomic<bool> g_busy{};
inline std::atomic<std::uint32_t> g_name_lookup{};  // the name server's, to cancel it
inline Thread g_thread{};
inline bool g_started = false;
alignas(0x1000) inline std::uint8_t g_stack[0x10000];

inline Found found() {
    const std::scoped_lock lock(g_mutex);
    return g_found;
}

inline void tell(const std::uint64_t game, const Look look, std::shared_ptr<const shared::List> list, std::string name = {}) {
    {
        const std::scoped_lock lock(g_mutex);
        if (g_found.game != game) {
            g_found = Found{};
        }
        g_looked = armGetSystemTick();
        // Looked at again, with a list in sight: only another one changes it.
        if (g_found.look == Look::ready && g_found.list != nullptr && name.empty()
            && (list == nullptr || (look == Look::ready && shared::same_list(*list, *g_found.list)))) {
            return;
        }
        g_found.game = game;
        g_found.look = look;
        if (list != nullptr) {
            g_found.list = std::move(list);
        }
        if (!name.empty()) {
            g_found.name = std::move(name);
        }
    }
    ++g_version;
}

// The open game's name, in American English, or in the first it has: the same
// whatever the console's language. With sm at hand.
inline std::string game_name(const std::uint64_t id) {
    std::string out;
    if (R_FAILED(nsInitialize())) {
        return out;
    }
    if (const auto control = std::unique_ptr<NsApplicationControlData>(new (std::nothrow) NsApplicationControlData{}); control != nullptr) {
        std::uint64_t size = 0;
        Result read = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        if (hosversionAtLeast(19, 0, 0)) {
            std::uint32_t unknown = 0;
            read = nsGetApplicationControlData2(
                NsApplicationControlSource_Storage, id, control.get(), sizeof(*control), 0xFF, 0, &size, &unknown);
        }
        if (R_FAILED(read)) {
            read = nsGetApplicationControlData(NsApplicationControlSource_Storage, id, control.get(), sizeof(*control), &size);
        }
        if (R_SUCCEEDED(read) && size >= sizeof(NacpStruct)) {
            // Since firmware 21 they can be packed (apps/prepare, library.cpp).
            constexpr std::size_t packed_at = 0x3215;
            constexpr std::size_t count = 32;
            const auto* const raw = reinterpret_cast<const std::uint8_t*>(&control->nacp);
            std::vector<NacpLanguageEntry> titles(control->nacp.lang, control->nacp.lang + std::size(control->nacp.lang));
            if (raw[packed_at] == 1U) {
                titles.assign(count, NacpLanguageEntry{});
                const std::size_t packed = std::size_t{raw[0]} | std::size_t{raw[1]} << 8U;
                z_stream stream{};
                if (packed + 2U <= sizeof(control->nacp.lang) && inflateInit2(&stream, -MAX_WBITS) == Z_OK) {
                    stream.next_in = const_cast<std::uint8_t*>(raw) + 2;
                    stream.avail_in = static_cast<uInt>(packed);
                    stream.next_out = reinterpret_cast<std::uint8_t*>(titles.data());
                    stream.avail_out = static_cast<uInt>(titles.size() * sizeof(NacpLanguageEntry));
                    static_cast<void>(inflate(&stream, Z_FINISH));
                    inflateEnd(&stream);
                }
            }
            for (const NacpLanguageEntry& title : titles) {
                if (title.name[0] != '\0') {
                    out.assign(title.name, std::find(title.name, title.name + sizeof(title.name), '\0'));
                    break;
                }
            }
        }
    }
    nsExit();
    return out;
}

// As the library's, of which one connection at a time is enough here.
inline constexpr SocketInitConfig sockets{
    .tcp_tx_buf_size = 0x4000,
    .tcp_rx_buf_size = 0x8000,
    .tcp_tx_buf_max_size = 0x8000,
    .tcp_rx_buf_max_size = 0x10000,
    .udp_tx_buf_size = 0x200,
    .udp_rx_buf_size = 0x200,
    .sb_efficiency = 1,
    .num_bsd_sessions = 1,
    .bsd_service_type = BsdServiceType_Auto,
};

inline lsfg::network::Answer fetch(const std::string& url, std::string& out, const std::string* const body = nullptr) {
    g_name_lookup = resolverGetCancelHandle();
    return lsfg::network::fetch(url, out, 256U << 10U, g_stop, {}, body);
}

// The list of now, known when there was an answer.
inline shared::List ask_list(const std::uint64_t game) {
    shared::List list;
    for (const shared::Source source : shared::sources) {
        std::string text;
        const long status = fetch(shared::game_address(source, game), text).status;
        list = shared::read_answer(source, status, text);
        if (list.known || g_stop) {
            break;
        }
    }
    return list;
}

// With the sockets open. own: what to share, nothing to look.
inline void ask(const std::uint64_t game, const Shared* const own) {
    if (own == nullptr) {
        shared::List list = ask_list(game);
        const bool read = list.known;
        tell(game, read ? Look::ready : Look::failed, read ? std::make_shared<const shared::List>(std::move(list)) : nullptr);
        return;
    }
    std::string text;
    const std::string body = shared::share_text(*own);
    const lsfg::network::Answer where = fetch(shared::service_address, text);
    const std::string service = where.problem.empty() ? shared::read_service(text) : std::string{};
    if (service.empty()) {
        g_send = where.status == 404 || where.problem.empty() ? Send::closed : Send::later;
        return;
    }
    text.clear();
    const shared::Sent sent = shared::read_sent(fetch(service, text, &body).status);
    if (sent == shared::Sent::done) {
        // It is there from now on, for everyone: and in this list, whatever
        // the answer.
        shared::List list = ask_list(game);
        if (const Found before = found(); !list.known && before.game == game && before.list != nullptr) {
            list = *before.list;
        }
        shared::add_sent(list, *own, text);
        tell(game, Look::ready, std::make_shared<const shared::List>(std::move(list)));
    }
    g_send = sent == shared::Sent::done ? Send::sent : sent == shared::Sent::refused ? Send::refused : Send::later;
}

struct Job {
    std::uint64_t game{};
    bool send{};
    Shared own;
};
inline Job g_job;

inline void work(void*) {
    const std::uint64_t game = g_job.game;
    const auto offline = [&] {
        if (g_job.send) {
            g_send = Send::offline;
        } else {
            tell(game, Look::offline, nullptr);
        }
    };
    if (R_FAILED(smInitialize())) {
        offline();
        g_busy = false;
        return;
    }
    if (!g_job.send && found().name.empty()) {
        tell(game, Look::looking, nullptr, game_name(game));
    }
    if (!lsfg::network::connected() || R_FAILED(socketInitialize(&sockets))) {
        offline();
    } else {
        ask(game, g_job.send ? &g_job.own : nullptr);
        curl_global_cleanup();
        socketExit();
    }
    smExit();
    g_busy = false;
}

inline void finish() {
    if (g_started) {
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_started = false;
    }
}

// False while something else is being asked, or when it could not be.
inline bool start(Job job) {
    if (g_busy) {
        return false;
    }
    finish();
    g_job = std::move(job);
    g_stop = false;
    g_busy = true;
    // Where start_notice.hpp has its own, with nothing of the game's.
    if (R_SUCCEEDED(threadCreate(&g_thread, &work, nullptr, g_stack, sizeof(g_stack), 0x3B, 3))) {
        if (R_SUCCEEDED(threadStart(&g_thread))) {
            g_started = true;
            return true;
        }
        threadClose(&g_thread);
    }
    g_busy = false;
    return false;
}

// Before the overlay goes: what is under way is left halfway.
inline void stop() {
    g_stop = true;
    if (g_busy && g_name_lookup != 0 && R_SUCCEEDED(smInitialize())) {
        static_cast<void>(resolverCancel(g_name_lookup));
        smExit();
    }
    finish();
}

// ---- what is kept on the card -----------------------------------------------

inline constexpr const char* alone_flag = "sdmc:/switch/leaven_nx/community.off";
inline bool looks_alone() {
    struct stat about{};
    return stat(alone_flag, &about) != 0;
}
inline void look_alone(const bool on) {
    if (on) {
        std::remove(alone_flag);
    } else {
        mkdir("sdmc:/switch/leaven_nx", 0777);
        static_cast<void>(write_file(alone_flag, "", 0));
    }
}

inline std::string folder(const std::uint64_t game) {
    std::array<char, 160> out{};
    std::snprintf(out.data(), out.size(), "%s/%016" PRIX64, profiles_root, game);
    return out.data();
}

inline std::string profile_text(const std::uint64_t game) {
    char path[160];
    profile_path(game, path, false);
    std::size_t size = 0;
    return read_profile(path, size) ? std::string(g_profile_text, size) : std::string{};
}

// What was sent last from this console for the game, not to send it twice.
inline std::string last_sent(const std::uint64_t game) {
    std::array<char, 2048> text{};
    std::size_t size = 0;
    if (FILE* const file = std::fopen((folder(game) + "/shared.txt").c_str(), "rb"); file != nullptr) {
        size = std::fread(text.data(), 1, text.size(), file);
        std::fclose(file);
    }
    return {text.data(), size};
}
inline std::string as_sent(const Shared& one) {
    return (one.docked ? "docked " : "handheld ") + one.settings;
}

// Another when a profile of the community goes in or out, and the pages that
// show the settings are made again.
inline std::uint32_t g_changes = 0;

inline bool put_in(const std::uint64_t game, const Shared& one) {
    char path[160];
    profile_path(game, path, true);  // and its folder
    if (!shared::use(folder(game), one)) {
        return false;
    }
    ++g_changes;
    return back_to_saved(game);
}

inline bool take_out(const std::uint64_t game) {
    if (!shared::bring_back(folder(game))) {
        return false;
    }
    ++g_changes;
    return back_to_saved(game);
}

// When it was not looked at for this game yet, or not in the last seconds: the
// list in sight stays until another one comes.
inline void look(const std::uint64_t game, const std::uint32_t seconds = 0xFFFFFFFFU) {
    const Found now = found();
    if (game == 0 || g_busy
        || (now.game == game && now.look != Look::none && armTicksToNs(armGetSystemTick() - g_looked) / 1'000'000'000U < seconds)) {
        return;
    }
    tell(game, Look::looking, nullptr);
    if (!start({game, false, {}})) {
        tell(game, Look::failed, nullptr);
    }
}

inline bool docked_now() {
    protocol::StatusBlock status;
    return read_status(status) && (status.flags & protocol::status_docked) != 0;
}

// This console mode's first, each part as the list has it.
inline std::vector<const Shared*> in_order(const shared::List& list, const bool docked) {
    std::vector<const Shared*> out;
    for (const Shared& one : list.profiles) {
        out.push_back(&one);
    }
    std::stable_partition(out.begin(), out.end(), [docked](const Shared* const one) { return one->docked == docked; });
    return out;
}

inline tsl::Color tone_of(const Trust trust) {
    return trust == Trust::verified ? tsl::healthyRamTextColor
        : trust == Trust::very_old  ? tsl::warningTextColor
                                    : tsl::sectionTextColor;
}

// The main page's value, and its colour.
struct Short {
    std::string text;
    tsl::Color tone{tsl::sectionTextColor};
};
inline Short in_short(const std::uint64_t game) {
    const Found now = found();
    if (shared::in_use(profile_text(game))) {
        return {tr("In use"), tsl::healthyRamTextColor};
    }
    if (now.game != game || now.look == Look::none) {
        return {ult::DROPDOWN_SYMBOL};
    }
    if (now.look == Look::looking) {
        return {tr("Looking")};
    }
    if (now.look != Look::ready || now.list == nullptr) {
        return {now.look == Look::offline ? tr("No internet") : tr("No answer")};
    }
    const std::vector<const Shared*> all = in_order(*now.list, docked_now());
    if (all.empty()) {
        return {tr("None yet")};
    }
    const Trust trust = shared::trust_of(*all.front(), now.list->old_before);
    const std::string rate = shared::rate_text(*all.front());
    return {rate.empty() ? std::string(tr(shared::trust_name(trust))) : rate + ", " + tr(shared::trust_name(trust)), tone_of(trust)};
}

// ---- pages ------------------------------------------------------------------

struct Line {
    std::string label;  // with no value, the whole line
    std::string value;
    tsl::Color tone{tsl::infoTextColor};
};

// Lines of text under a list's items.
inline void add_lines(tsl::elm::List* const list, std::vector<Line> lines) {
    const auto height = static_cast<u16>(lines.size() * 24U + 16U);
    list->addItem(new tsl::elm::CustomDrawer([lines = std::move(lines)](tsl::gfx::Renderer* const renderer, const s32 x, const s32 y,
                                                 const s32 w, s32) {
        s32 at = y + 24;
        for (const Line& line : lines) {
            renderer->drawString(line.label, false, x + 14, at, 16, renderer->a(line.value.empty() ? line.tone : tsl::sectionTextColor));
            if (!line.value.empty()) {
                renderer->drawString(line.value, false, x + w - 7 - renderer->getTextDimensions(line.value, false, 16).first, at, 16,
                    renderer->a(line.tone));
            }
            at += 24;
        }
    }), height);
}

inline void add_text(std::vector<Line>& lines, const std::string& text, const tsl::Color tone) {
    for (const std::string& line : lsfg::language::wrap(text, 40.0F,
             [](const std::string_view letter) { return static_cast<float>(lsfg::language::columns(letter)); })) {
        lines.push_back({line, {}, tone});
    }
}

// One profile: what it measured and has, and putting it in.
class DetailGui : public SettingsGui {
public:
    DetailGui(const std::uint64_t title_id, std::shared_ptr<const shared::List> list, const Shared* const one)
        : SettingsGui(title_id), list_(std::move(list)), one_(one) {}

    tsl::elm::Element* createUI() override {
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("A profile of the community"));
        auto* const list = new tsl::elm::List();
        const Trust trust = shared::trust_of(*one_, list_->old_before);
        std::vector<Line> lines;
        add_text(lines, tr(shared::trust_text(trust)), tone_of(trust));

        auto* const item = new tsl::elm::ListItem(tr("Use this profile"), tr(shared::trust_name(trust)));
        item->setValueColor(tone_of(trust));
        item->setClickListener([this, item](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            const ProfileReserve before = profile_reserve(title_id_);
            const bool done = put_in(title_id_, *one_);
            const ProfileReserve after = profile_reserve(title_id_);
            // The memory is set aside when a game starts, and a plugin with
            // nothing to do in it was not made ready; the rest works now.
            const bool restart
                = before.mb != after.mb || before.running != after.running || (after.enabled && !before.enabled);
            item->setValue(!done ? tr("Failed") : restart ? tr("Restart the game") : tr("In use"));
            item->setValueColor(done ? tsl::healthyRamTextColor : tsl::warningTextColor);
            return true;
        });
        list->addItem(new tsl::elm::CategoryHeader(tr("Your own profile is kept: you can go back")));
        list->addItem(item);
        add_settings(lines);
        add_lines(list, std::move(lines));
        frame->setContent(list);
        return frame;
    }

private:
    void add_settings(std::vector<Line>& lines) const {
        const auto parsed = std::make_unique<lsfg::profile::Profile>();
        const std::string text = shared::unpack_profile(one_->settings, title_id_, {}, 60);
        if (!lsfg::succeeded(lsfg::profile::parse(text, *parsed))) {
            return;
        }
        const protocol::ControlBlock& settings = parsed->settings;
        const protocol::UpscaleSettings& upscale = one_->docked ? settings.upscale_docked : settings.upscale_handheld;
        const std::uint32_t reserve = parsed->presentation.reserve_mb;
        lines.push_back({});
        if (const std::string rate = shared::rate_text(*one_); !rate.empty()) {
            lines.push_back({tr("Frame rate"), rate});
        }
        lines.push_back({tr("Played"), one_->docked ? tr("Docked") : tr("Handheld")});
        lines.push_back({tr("Frame Generation"), settings.enabled == 0 ? std::string(tr("Off"))
                : format(tr("%u lines"), static_cast<unsigned>(lsfg::policy::generator_max_height(
                      one_->docked, settings.height_docked, settings.height_handheld, settings.max_height)))});
        lines.push_back({tr("Upscaler"), upscale.mode == protocol::UpscaleMode::off ? std::string(tr("Off"))
                : said(protocol::filter_name(upscale.filter))});
        lines.push_back({tr("Antialiasing"), settings.antialiasing == protocol::Antialiasing::off ? std::string(tr("Off"))
                : std::string(protocol::antialiasing_name(settings.antialiasing))});
        lines.push_back({tr("Set aside for this game"), reserve_text(reserve, parsed->presentation.reserve_running)});
        if (one_->cost_us != 0) {
            lines.push_back({tr("Plugin GPU time"), format(tr("%u.%02u ms a frame"), static_cast<unsigned>(one_->cost_us / 1000U),
                                                        static_cast<unsigned>(one_->cost_us % 1000U / 10U))});
        }
        if (one_->gpu_mhz != 0) {
            lines.push_back({tr("Console GPU"), std::to_string(one_->gpu_mhz) + " MHz"});
        }
        lines.push_back({tr("Shared"), one_->date + ", leaven_nx " + one_->version});
    }

    std::shared_ptr<const shared::List> list_;  // keeps one_
    const Shared* one_;
};

inline bool g_thanks = false;  // just shared, and not said yet

class CommunityGui : public SettingsGui {
public:
    explicit CommunityGui(const std::uint64_t title_id) : SettingsGui(title_id) {}

    tsl::elm::Element* createUI() override {
        look(title_id_, 20);
        version_ = g_version;
        changes_ = g_changes;
        auto* const frame = new tsl::elm::OverlayFrame("leaven_nx", tr("Community"));
        auto* const list = new tsl::elm::List();
        list->addItem(new tsl::elm::CategoryHeader(tr("Profiles for this game")));
        add_profiles(list);

        list->addItem(new tsl::elm::CategoryHeader(tr("Yours")));
        share_ = new tsl::elm::ListItem(tr("Share my settings"), "\uE0E0");
        // The page is made again with the list it is in.
        if (std::exchange(g_thanks, false)) {
            say(tr("Shared, thanks"), tsl::healthyRamTextColor);
        }
        share_->setClickListener([this](const u64 keys) {
            if ((keys & HidNpadButton_A) == 0) {
                return false;
            }
            begin_sharing();
            return true;
        });
        list->addItem(share_);
        if (shared::kept_aside(folder(title_id_))) {
            auto* const back = new tsl::elm::ListItem(tr("Go back to my own profile"), "\uE0E0");
            back->setClickListener([this, back](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                if (!take_out(title_id_)) {
                    back->setValue(tr("Failed"));
                }
                return true;  // done, the page is made again without it
            });
            list->addItem(back);
        }
        auto* const alone = new tsl::elm::ToggleListItem(tr("Look by itself"), looks_alone());
        alone->setStateChangedListener([](const bool on) { look_alone(on); });
        list->addItem(alone);
        std::vector<Line> lines;
        add_text(lines, tr("Sharing measures 10 seconds of the game and sends its name, these settings, the frame rate, the plugin's time and "
                           "the GPU's clock. Nothing about you or your console. It is public from then on."),
            tsl::sectionTextColor);
        add_lines(list, std::move(lines));
        frame->setContent(list);
        return frame;
    }

    void update() override {
        SettingsGui::update();
        if (measuring_ == 0 && !sending_ && (g_version != version_ || g_changes != changes_)) {
            tsl::swapTo<CommunityGui>(title_id_);
            return;
        }
        if (measuring_ != 0) {
            measure();
        } else if (sending_) {
            follow();
        }
    }

private:
    static constexpr std::uint32_t seconds = 10;

    void add_profiles(tsl::elm::List* const list) {
        const Found now = found();
        const auto only = [&](const char* const text, const bool again) {
            auto* const item = new tsl::elm::ListItem(text, again ? "\uE0E0" : "");
            item->setClickListener([this, again](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0 || !again) {
                    return false;
                }
                look(title_id_, 0);
                return true;
            });
            list->addItem(item);
        };
        if (now.game != title_id_ || now.look == Look::looking || now.look == Look::none) {
            only(tr("Looking"), false);
            return;
        }
        if (now.look != Look::ready || now.list == nullptr) {
            only(now.look == Look::offline ? tr("No internet: look again") : tr("GitHub does not answer: look again"), true);
            return;
        }
        if (now.list->profiles.empty()) {
            only(tr("None yet: yours can be the first"), false);
            return;
        }
        const std::optional<std::uint32_t> used = shared::in_use(profile_text(title_id_));
        for (const Shared* const one : in_order(*now.list, docked_now())) {
            const Trust trust = shared::trust_of(*one, now.list->old_before);
            const std::string rate = shared::rate_text(*one);
            const std::string where = one->docked ? tr("Docked") : tr("Handheld");
            auto* const item = new tsl::elm::ListItem(rate.empty() ? where : rate + ", " + where,
                used == one->number ? tr("In use") : tr(shared::trust_name(trust)));
            item->setValueColor(tone_of(used == one->number ? Trust::verified : trust));
            item->setClickListener([this, kept = now.list, one](const u64 keys) {
                if ((keys & HidNpadButton_A) == 0) {
                    return false;
                }
                tsl::changeTo<DetailGui>(title_id_, kept, one);
                return true;
            });
            list->addItem(item);
        }
    }

    // Why it cannot be shared now, null when it can.
    const char* cannot() {
        load_control();
        look_for_unsaved(title_id_);
        protocol::StatusBlock status;
        if (!read_status(status) || kept_out(title_id_) != lsfg::start_guard::Kept::no) {
            return tr("Plugin is off");
        }
        if (g_unsaved) {
            return tr("Save first");
        }
        const std::string text = profile_text(title_id_);
        own_ = Shared{};
        own_.game = title_id_;
        own_.settings = shared::pack_profile(text);
        own_.docked = (status.flags & protocol::status_docked) != 0;
        own_.version = APP_VERSION;
        if (own_.settings.empty()
            || (g_control.enabled == 0 && g_control.antialiasing == protocol::Antialiasing::off && !upscales(g_control))) {
            return tr("Nothing is on yet");
        }
        const Found now = found();
        own_.game_name = now.game == title_id_ ? now.name : std::string{};
        bool there = last_sent(title_id_) == as_sent(own_);
        if (now.game == title_id_ && now.list != nullptr) {
            there = there || std::any_of(now.list->profiles.begin(), now.list->profiles.end(),
                [this](const Shared& one) { return as_sent(one) == as_sent(own_); });
        }
        if (there) {
            return tr("Already shared");
        }
        // Chosen and not running yet: it would measure something else.
        const bool waits = (g_control.enabled != 0 && status.active_mode == protocol::GenerationMode::off)
            || (status.flags & (protocol::status_antialiasing_off_at_start | protocol::status_upscale_off_at_start)) != 0;
        return waits ? tr("Not generating") : nullptr;
    }

    void begin_sharing() {
        if (measuring_ != 0 || sending_) {
            return;
        }
        if (const char* const why = cannot(); why != nullptr) {
            say(why, tsl::warningTextColor);
            return;
        }
        measuring_ = 1;
        ticks_ = real_ = made_ = 0;
        say(format(tr("Measuring: %u s"), static_cast<unsigned>(seconds)), tsl::infoTextColor);
    }

    // Each half second, what the plugin says of the last one.
    void measure() {
        if (++ticks_ % 30U != 0) {
            return;
        }
        protocol::StatusBlock status;
        const protocol::LinkBlock* const plugin = link();
        // The dock in or out, or the game gone: it is not one thing any more.
        if (plugin == nullptr || !read_status(status) || ((status.flags & protocol::status_docked) != 0) != own_.docked) {
            measuring_ = 0;
            say(tr("Try again"), tsl::warningTextColor);
            return;
        }
        real_ += status.real_fps_millis;
        made_ += status.active_mode != protocol::GenerationMode::off ? status.generated_fps_millis : 0U;
        constexpr std::uint32_t times = seconds * 2U;
        if (measuring_++ < times) {
            say(format(tr("Measuring: %u s"), static_cast<unsigned>((times - measuring_ + 2U) / 2U)), tsl::infoTextColor);
            return;
        }
        measuring_ = 0;
        const auto tenths = [](const std::uint32_t millis) { return (millis / times + 50U) / 100U; };
        own_.real = tenths(real_);
        own_.made = tenths(made_);
        const std::uint32_t listed = plugin->diag.counters[protocol::diag_gpu_list_avg_us];
        own_.cost_us = listed != 0 ? listed : status.generation_time_avg_us;
        own_.gpu_mhz = clocks::mhz(1);
        if (own_.real < 50U) {
            say(tr("Game is stopped"), tsl::warningTextColor);
            return;
        }
        sending_ = true;
        sent_ = false;
        say(tr("Sending"), tsl::infoTextColor);
    }

    void follow() {
        if (!sent_) {
            // The list may still be on its way: after it.
            if (g_busy) {
                return;
            }
            g_send = Send::sending;
            sent_ = start({title_id_, true, own_});
            if (!sent_) {
                g_send = Send::later;
                sent_ = true;
            }
        }
        const Send now = g_send;
        if (now == Send::sending) {
            return;
        }
        sending_ = false;
        if (now != Send::sent) {
            version_ = g_version;  // the answer stays in sight
        } else {
            g_thanks = g_version != version_;
            const std::string text = as_sent(own_);
            static_cast<void>(write_file((folder(title_id_) + "/shared.txt").c_str(), text.data(), text.size()));
        }
        say(now == Send::sent    ? tr("Shared, thanks")
                : now == Send::offline ? tr("No internet")
                : now == Send::closed  ? tr("Not open yet")
                : now == Send::refused ? tr("Not accepted")
                                       : tr("Try again later"),
            now == Send::sent ? tsl::healthyRamTextColor : tsl::warningTextColor);
    }

    void say(const std::string& text, const tsl::Color tone) {
        share_->setValue(text);
        share_->setValueColor(tone);
    }

    tsl::elm::ListItem* share_{};
    std::uint32_t version_{};
    std::uint32_t changes_{};
    Shared own_;
    std::uint32_t measuring_{};  // half seconds, from 1; 0 when it does not
    std::uint32_t ticks_{};
    std::uint32_t real_{};  // millis, added up
    std::uint32_t made_{};
    bool sending_{};
    bool sent_{};
};

} // namespace leaven_nx::community
