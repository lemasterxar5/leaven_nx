// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "library.hpp"

#include "../app/install.hpp"
#include "../app/packed.hpp"
#include "profiles.hpp"
#include "shaders_job.hpp"

#include <switch.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>

namespace leaven::console {
namespace {

// The game behind this app, when it was opened over one.
[[nodiscard]] std::uint64_t open_game() {
    const AppletType type = appletGetAppletType();
    if (type == AppletType_Application || type == AppletType_SystemApplication) {
        return 0;
    }
    std::uint64_t process = 0;
    std::uint64_t id = 0;
    if (R_FAILED(pmdmntInitialize())) {
        return 0;
    }
    if (R_SUCCEEDED(pmdmntGetApplicationProcessId(&process)) && R_SUCCEEDED(pminfoInitialize())) {
        if (R_FAILED(pminfoGetProgramId(&id, process))) {
            id = 0;
        }
        pminfoExit();
    }
    pmdmntExit();
    return id;
}

// The file's version, as Windows shows it (VS_FIXEDFILEINFO).
[[nodiscard]] std::string version_of(const std::string& path) {
    const std::vector<std::uint8_t> bytes = app::read_file(path);
    constexpr std::array<std::uint8_t, 4> mark{0xBD, 0x04, 0xEF, 0xFE};
    const auto found = std::search(bytes.begin(), bytes.end(), mark.begin(), mark.end());
    if (bytes.end() - found < 16) {
        return {};
    }
    std::array<std::uint16_t, 4> parts{};
    std::memcpy(parts.data(), &*found + 8, sizeof(parts));
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%u.%u.%u", static_cast<unsigned>(parts[1]), static_cast<unsigned>(parts[0]),
        static_cast<unsigned>(parts[3]));
    return text.data();
}

template <std::size_t N>
[[nodiscard]] std::string text_of(const char (&text)[N]) {
    return {text, std::find(text, text + N, '\0')};
}

// SaltyNX's own rule (saltysd_proc/source/hijack.c): it loads no plugin in a
// title with one of these numbers, so nothing here would change it. A
// homebrew's shortcut has one on every console.
[[nodiscard]] constexpr bool is_homebrew(const std::uint64_t id) noexcept {
    return id <= 0x010000000000FFFFULL || id > 0x01FFFFFFFFFFFFFFULL || (id & 0x1F00U) != 0;
}
static_assert(is_homebrew(0x0525E6AC48A2A000ULL) && is_homebrew(0x010000000000100DULL) && is_homebrew(0x0100F2C0115B7001ULL));
static_assert(!is_homebrew(0x0100000000010000ULL) && !is_homebrew(0x0100F2C0115B6000ULL) && !is_homebrew(0x01003F00163CE000ULL));

// The same for a shortcut with a game's kind of number: a published game
// always says whose its saves, its add-ons and its friends' status are.
[[nodiscard]] bool made_at_home(const NacpStruct& about) noexcept {
    return about.presence_group_id == 0 && about.add_on_content_base_id == 0 && about.save_data_owner_id == 0;
}

// The first of a game's names that is one, in the console's language if it
// has it. Newer firmware can hand them over compressed.
[[nodiscard]] std::string name_of(NacpStruct& about) {
    constexpr std::size_t compressed_at = 0x3215;
    constexpr std::size_t titles_size = 32U * sizeof(NacpLanguageEntry);
    const auto* const raw = reinterpret_cast<const std::uint8_t*>(&about);
    std::vector<std::uint8_t> titles;
    if (raw[compressed_at] == 1U) {
        const std::size_t size = std::size_t{raw[0]} | std::size_t{raw[1]} << 8U;
        if (size + 2U > sizeof(about.lang) || !app::inflate({raw + 2, size}, titles_size, titles)) {
            return {};
        }
        titles.resize(titles_size);
        // The console's own choice looks at the first sixteen.
        std::memcpy(about.lang, titles.data(), sizeof(about.lang));
    }
    NacpLanguageEntry* entry = nullptr;
    if (R_SUCCEEDED(nacpGetLanguageEntry(&about, &entry)) && entry != nullptr && entry->name[0] != '\0') {
        return text_of(entry->name);
    }
    for (const NacpLanguageEntry& each : about.lang) {
        if (each.name[0] != '\0') {
            return text_of(each.name);
        }
    }
    return {};
}

} // namespace

unsigned Library::prepared() {
    return prepared_configurations();
}

app::Health Library::look_at_health() const {
    app::Health out;
    out.saltynx = app::file_exists(root_ + app::places::saltynx);
    Handle port = INVALID_HANDLE;
    // It takes one connection at a time: refused because another is there, it
    // runs too. Only a port that does not exist says that it does not.
    const Result connected = svcConnectToNamedPort(&port, "InjectServ");
    if (R_SUCCEEDED(connected)) {
        svcCloseHandle(port);
    }
    out.saltynx_running = connected != KERNELRESULT(NotFound);
    out.plugin_on = app::file_exists(root_ + app::places::plugin);
    out.plugin = out.plugin_on || app::file_exists(root_ + app::places::plugin_off);
    out.overlay = app::file_exists(root_ + app::places::overlay);
    out.log = app::file_exists(root_ + app::places::log_flag);
    out.safe_start = !app::file_exists(root_ + app::places::no_safe_start);
    out.update_check = !app::file_exists(root_ + app::places::no_update_check);
    out.dll = app::file_exists(dll_path);
    if (out.dll) {
        out.dll_version = version_of(dll_path);
    }
    out.prepared = prepared();
    const AppletType type = appletGetAppletType();
    out.full_memory = type == AppletType_Application || type == AppletType_SystemApplication;
    return out;
}

void Library::look_for_games() {
    if (R_FAILED(nsInitialize())) {
        return;
    }
    std::vector<NsApplicationRecord> records;
    for (;;) {
        std::array<NsApplicationRecord, 64> some{};
        s32 count = 0;
        if (R_FAILED(nsListApplicationRecord(some.data(), static_cast<s32>(some.size()), static_cast<s32>(records.size()), &count))
            || count <= 0) {
            break;
        }
        records.insert(records.end(), some.begin(), some.begin() + count);
    }
    const std::uint64_t open = open_game();
    const auto control = std::make_unique<NsApplicationControlData>();
    for (const NsApplicationRecord& record : records) {
        if (stop_) {
            break;
        }
        if (is_homebrew(record.application_id)) {
            ++homebrew_;
            continue;
        }
        FoundGame found;
        found.game.id = record.application_id;
        found.game.open = record.application_id == open;
        std::uint64_t size = 0;
        Result read = MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
        if (hosversionAtLeast(19, 0, 0)) {
            std::uint32_t unknown = 0;
            read = nsGetApplicationControlData2(NsApplicationControlSource_Storage, record.application_id, control.get(),
                sizeof(NsApplicationControlData), 0xFF, 0, &size, &unknown);
        }
        if (R_FAILED(read)) {
            read = nsGetApplicationControlData(NsApplicationControlSource_Storage, record.application_id, control.get(),
                sizeof(NsApplicationControlData), &size);
        }
        if (R_SUCCEEDED(read) && size > sizeof(NacpStruct)) {
            if (made_at_home(control->nacp)) {
                ++homebrew_;
                continue;
            }
            found.game.name = name_of(control->nacp);
            found.icon = app::read_icon({control->icon, std::min<std::size_t>(size - sizeof(NacpStruct), sizeof(control->icon))},
                static_cast<int>(icon_side));
        }
        const profiles::Loaded profile = profiles::load(root_, record.application_id);
        found.game.generating = profile.values.control.enabled != 0;
        found.game.upscaling = profile.values.control.upscale_docked.mode != app::protocol::UpscaleMode::off;
        found.game.smoothing = profile.values.control.antialiasing != app::protocol::Antialiasing::off;
        if (found.game.name.empty()) {
            found.game.name = profile.name;
        }
        if (profile.there) {
            const profiles::Kept kept = profiles::kept(root_, record.application_id);
            found.game.kept = kept.out;
            found.game.grown = kept.grown;
        }
        if (found.game.name.empty()) {
            std::array<char, 17> id{};
            std::snprintf(id.data(), id.size(), "%016" PRIX64, record.application_id);
            found.game.name = id.data();
        }
        const std::lock_guard lock(mutex_);
        found_.push_back(std::move(found));
    }
    nsExit();
}

void Library::look(const bool games) {
    if (worker_.busy()) {
        return;
    }
    static_cast<void>(worker_.start([this, games] {
        app::Health seen = look_at_health();
        {
            const std::lock_guard lock(mutex_);
            health_ = std::move(seen);
        }
        if (games) {
            look_for_games();
        }
    }));
}

std::optional<app::Health> Library::health() {
    const std::lock_guard lock(mutex_);
    std::optional<app::Health> out = std::move(health_);
    health_.reset();
    return out;
}

std::optional<FoundGame> Library::game() {
    const std::lock_guard lock(mutex_);
    if (found_.empty()) {
        return std::nullopt;
    }
    FoundGame out = std::move(found_.front());
    found_.erase(found_.begin());
    return out;
}

} // namespace leaven::console
