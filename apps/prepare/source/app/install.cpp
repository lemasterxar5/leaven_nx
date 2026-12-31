// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "install.hpp"

#include "packed.hpp"
#include "release.hpp"

#include <lsfg/common/language.hpp>

#include <algorithm>
#include <cstdio>
#include <optional>

#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif

namespace leaven::app {
namespace {

using lsfg::language::english;
using lsfg::language::format;

struct Step {
    std::string target;
    std::vector<std::uint8_t> bytes;
    bool was_there{};
    bool saltynx{};
};

[[nodiscard]] Installed fail(std::string why) {
    Installed out;
    out.problem = std::move(why);
    return out;
}

void make_folder(const std::string& path) {
#if defined(_WIN32)
    static_cast<void>(_mkdir(path.c_str()));
#else
    static_cast<void>(mkdir(path.c_str(), 0777));
#endif
}

} // namespace

bool file_exists(const std::string& path) {
    struct stat about{};
    return stat(path.c_str(), &about) == 0 && !S_ISDIR(about.st_mode);
}

std::vector<std::uint8_t> read_file(const std::string& path, bool* const found) {
    std::vector<std::uint8_t> out;
    std::FILE* const file = std::fopen(path.c_str(), "rb");
    if (found != nullptr) {
        *found = file != nullptr;
    }
    if (file == nullptr) {
        return out;
    }
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size > 0) {
        out.resize(static_cast<std::size_t>(size));
        if (std::fread(out.data(), 1, out.size(), file) != out.size()) {
            out.clear();
        }
    }
    std::fclose(file);
    return out;
}

bool write_file(const std::string& path, const std::span<const std::uint8_t> bytes) {
    std::FILE* const file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }
    const bool written = bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    // The card can be full until the last byte goes out.
    return std::fclose(file) == 0 && written;
}

void make_folders(const std::string& root, const std::string& path) {
    for (std::size_t at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1U)) {
        make_folder(root + path.substr(0, at));
    }
}

Installed install(const std::span<const std::uint8_t> zip, const std::string& root, const bool saltynx_too) {
    const std::optional<std::vector<Packed>> files = read_zip(zip);
    if (!files) {
        return fail(english("The package is not whole."));
    }
    const auto has = [&files](const std::string& path) {
        return std::any_of(files->begin(), files->end(), [&path](const Packed& file) { return file.path == path; });
    };
    if (!has(places::plugin) || !has(places::overlay) || !has(places::app)) {
        return fail(english("This is not a leaven_nx package."));
    }

    Installed out;
    // The plugin stays off when it was off.
    const bool off = !file_exists(root + places::plugin) && file_exists(root + places::plugin_off);
    const bool had_saltynx = file_exists(root + places::saltynx);
    std::vector<Step> steps;
    for (const Packed& file : *files) {
        const Place place = place_of(file.path);
        if (place == Place::refuse) {
            return fail(english("The package has a file with a wrong path."));
        }
        if (place == Place::skip) {
            continue;
        }
        Step step;
        step.target = off && file.path == places::plugin ? places::plugin_off : file.path;
        step.was_there = file_exists(root + step.target);
        step.saltynx = place == Place::saltynx;
        if ((place == Place::if_missing && step.was_there) || (place == Place::first_time && (had_saltynx || step.was_there))) {
            continue;
        }
        if (!unpack(zip, file, step.bytes)) {
            return fail(format(english("The package is broken: %s"), file.path.c_str()));
        }
        if (step.saltynx && step.was_there) {
            if (read_file(root + step.target) == step.bytes) {
                continue;
            }
            if (!saltynx_too) {
                out.other_saltynx = true;
                continue;
            }
        }
        out.saltynx_changed = out.saltynx_changed || step.saltynx;
        steps.push_back(std::move(step));
    }

    // Beside their places, and read back.
    const auto fresh = [&root](const Step& step) { return root + step.target + ".new"; };
    const auto old = [&root](const Step& step) { return root + step.target + ".old"; };
    const auto clean = [&] {
        for (const Step& step : steps) {
            static_cast<void>(std::remove(fresh(step).c_str()));
        }
    };
    for (const Step& step : steps) {
        make_folders(root, step.target);
        if (!write_file(fresh(step), step.bytes) || read_file(fresh(step)) != step.bytes) {
            clean();
            return fail(english("The card is full or could not be written. Nothing was changed."));
        }
    }
    // Then each one takes its place; all go back if one cannot.
    std::size_t moved = 0;
    for (; moved < steps.size(); ++moved) {
        const Step& step = steps[moved];
        const std::string target = root + step.target;
        static_cast<void>(std::remove(old(step).c_str()));
        if (step.was_there && std::rename(target.c_str(), old(step).c_str()) != 0) {
            break;
        }
        if (std::rename(fresh(step).c_str(), target.c_str()) != 0) {
            if (step.was_there) {
                static_cast<void>(std::rename(old(step).c_str(), target.c_str()));
            }
            break;
        }
    }
    if (moved != steps.size()) {
        const std::string stuck = steps[moved].target;
        while (moved-- > 0) {
            const Step& step = steps[moved];
            const std::string target = root + step.target;
            static_cast<void>(std::remove(target.c_str()));
            if (step.was_there) {
                static_cast<void>(std::rename(old(step).c_str(), target.c_str()));
            }
        }
        clean();
        return fail(format(english("A file could not be replaced: %s. Everything was left as it was."), stuck.c_str()));
    }
    for (const Step& step : steps) {
        static_cast<void>(std::remove(old(step).c_str()));
    }
    out.done = true;
    out.written = static_cast<unsigned>(steps.size());
    return out;
}

} // namespace leaven::app
