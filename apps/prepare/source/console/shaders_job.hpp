// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Makes the shader cache from the player's own Lossless.dll, for every
// network and flow a game can choose.

#include "worker.hpp"

#include "../app/host.hpp"

#include <atomic>
#include <mutex>

namespace leaven::console {

// The player's own copy of Lossless Scaling's DLL; leaven_nx never ships it.
inline constexpr const char* dll_path = "sdmc:/switch/leaven_nx/Lossless.dll";

// How many of the configurations are on the card.
[[nodiscard]] unsigned prepared_configurations();

class ShadersJob {
public:
    // again: also the ones that are there already.
    void start(bool again);
    // What games read when they start, every configuration in one file
    // (lsfg/common/cache_pack.hpp): made again if it is not what the card has.
    // A game would make it too, but it would wait for it.
    void pack();
    [[nodiscard]] const char* packed() const noexcept {
        return packed_;
    }
    // After the configuration it is on.
    void stop() noexcept {
        stop_ = true;
    }
    [[nodiscard]] bool busy() const noexcept {
        return worker_.busy();
    }
    void wait() noexcept {
        worker_.wait();
    }
    [[nodiscard]] app::ShaderWork work();

private:
    void run(bool again);
    template <typename Change>
    void change(const Change& how) {
        const std::lock_guard lock(mutex_);
        how(work_);
    }

    // uam is a whole GLSL compiler.
    Worker worker_{8U << 20U};
    std::atomic<bool> stop_{};
    std::mutex mutex_;
    app::ShaderWork work_;
    std::atomic<const char*> packed_{"not looked at"};
};

} // namespace leaven::console
