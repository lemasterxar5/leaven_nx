// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The games on the console, and whether everything leaven_nx needs is on the
// card, looked for in a thread.

#include "worker.hpp"

#include "../app/host.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace leaven::console {

struct FoundGame {
    app::Game game;
    std::vector<std::uint8_t> icon;  // Library::icon_side pixels a side
};

class Library {
public:
    explicit Library(std::string root) : root_(std::move(root)) {}

    // Looks at everything again. What was found before stays until then.
    void look(bool games);
    [[nodiscard]] bool looking() const noexcept {
        return worker_.busy();
    }
    void stop() noexcept {
        stop_ = true;
        worker_.wait();
    }

    // What the thread found since the last call.
    [[nodiscard]] std::optional<app::Health> health();
    [[nodiscard]] std::optional<FoundGame> game();

    std::uint32_t icon_side{256};
    // Homebrew among the installed titles, which the list leaves out.
    [[nodiscard]] unsigned homebrew() const noexcept {
        return homebrew_;
    }

    // Shader configurations on the card.
    [[nodiscard]] static unsigned prepared();

private:
    [[nodiscard]] app::Health look_at_health() const;
    void look_for_games();

    std::string root_;
    Worker worker_{512U << 10U};
    std::atomic<bool> stop_{};
    std::atomic<unsigned> homebrew_{};
    std::mutex mutex_;
    std::optional<app::Health> health_;
    std::vector<FoundGame> found_;
};

} // namespace leaven::console
