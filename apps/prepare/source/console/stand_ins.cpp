// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The preview runs the plugin's own generator (runtime/plugin/source/
// framegen). Inside a game it reads the card through SaltyNX; an app has the
// card to itself.

#include "../../../../runtime/plugin/source/preload.hpp"
#include "../../../../runtime/plugin/source/sd_card.hpp"

#include <dirent.h>

#include <cstdint>
#include <cstring>

extern "C" void lsfg_plugin_mark(std::uint32_t step);
extern "C" void lsfg_plugin_mark(std::uint32_t) {}

namespace lsfg::plugin {

// Nothing was read before a game started: there is no game.
preload::Scope::Scope() noexcept = default;
preload::Scope::~Scope() = default;
std::vector<std::string> preload::directories(const char*) {
    return {};
}

sd_card::Scope::Scope() noexcept : ready_(true) {}
sd_card::Scope::~Scope() = default;
std::vector<std::string> sd_card::directories(const char* const path) {
    std::vector<std::string> names;
    DIR* const folder = opendir(path);
    if (folder == nullptr) {
        return names;
    }
    while (const dirent* const entry = readdir(folder)) {
        if (entry->d_type == DT_DIR && std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0) {
            names.emplace_back(entry->d_name);
        }
    }
    closedir(folder);
    return names;
}

} // namespace lsfg::plugin
