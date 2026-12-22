// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Decisions the runtime takes every frame that need no GPU, so the host tests
// cover them: which generation modes the console's mode allows, what Auto
// picks, the output refresh, the generator's size and the presenter's pacing.

#include <lsfg/common/protocol.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace lsfg::policy {

using protocol::GenerationMode;

struct ModeInfo {
    std::uint32_t multiplier{1};
    std::uint32_t base_fps{};
    std::uint32_t output_hz{60};
};

[[nodiscard]] ModeInfo info(GenerationMode mode) noexcept;

// Generated frames per real frame.
[[nodiscard]] constexpr std::uint32_t generated_frames(const GenerationMode mode) noexcept {
    switch (mode) {
    case GenerationMode::x2_base30:
    case GenerationMode::x2_base60:
        return 1;
    case GenerationMode::x3_base30:
        return 2;
    case GenerationMode::x4_base30:
        return 3;
    case GenerationMode::off:
    case GenerationMode::automatic:
        return 0;
    }
    return 0;
}

// Handheld offers x2 @30 only. Docked, a mode needs the refresh it outputs.
// docked_refresh_hz is what the user set the dock to (60, 90, 100 or 120).
[[nodiscard]] bool available(
    GenerationMode mode, bool docked, std::uint32_t docked_refresh_hz) noexcept;

// What a mode becomes when the console's mode or the refresh no longer allows
// it: undocking drops to x2 @30, a lower refresh to the best mode that fits.
[[nodiscard]] GenerationMode fit(
    GenerationMode mode, bool docked, std::uint32_t docked_refresh_hz) noexcept;

// The 30 FPS base mode for a refresh: x4 at 120 Hz, x3 at 90 or 100, x2 below.
[[nodiscard]] GenerationMode base30_for(bool docked, std::uint32_t docked_refresh_hz) noexcept;

// The refresh FPSLocker's Display Sync sets for a mode: base times multiplier.
// Off gives the console mode's normal 60 Hz.
[[nodiscard]] std::uint32_t output_refresh(GenerationMode mode) noexcept;

struct AutoTuning {
    // The moving average covers this much time.
    std::uint64_t window_ns{1'500'000'000ULL};
    // A new choice must hold this long before it is taken.
    std::uint64_t dwell_ns{1'000'000'000ULL};
    // Up thresholds and the lower ones a running mode keeps until (hysteresis).
    std::uint32_t enter_base60_milli{55'000};
    std::uint32_t keep_base60_milli{50'000};
    std::uint32_t enter_base30_milli{28'000};
    std::uint32_t keep_base30_milli{25'000};
};

// Auto, dynamically. Each real frame reports how long the game needed for it
// with the limiter's hold taken out, so the rate it could reach is measured
// even while LSFG holds it at the base.
class AutoController {
public:
    explicit AutoController(const AutoTuning& tuning = {}) noexcept : tuning_(tuning) {}

    // A real frame ended at now_ns after work_ns of the game's own time.
    void on_frame(std::uint64_t now_ns, std::uint64_t work_ns) noexcept;

    // The measured frame rate, in thousandths, over the window.
    [[nodiscard]] std::uint32_t fps_milli() const noexcept;

    // The mode Auto runs now. A change returns true in changed so the runtime
    // drains and restarts history (no flicker).
    [[nodiscard]] GenerationMode decide(
        std::uint64_t now_ns, bool docked, std::uint32_t docked_refresh_hz, bool& changed) noexcept;

    [[nodiscard]] GenerationMode current() const noexcept {
        return current_;
    }

    void reset() noexcept;

private:
    [[nodiscard]] GenerationMode wanted(
        std::uint32_t fps, bool docked, std::uint32_t docked_refresh_hz) const noexcept;

    static constexpr std::size_t capacity = 256;
    struct Sample {
        std::uint64_t at{};
        std::uint64_t work{};
    };

    AutoTuning tuning_;
    std::array<Sample, capacity> samples_{};
    std::size_t head_{};
    std::size_t count_{};
    GenerationMode current_{GenerationMode::off};
    GenerationMode pending_{GenerationMode::off};
    std::uint64_t pending_since_{};
};

struct Extent {
    std::uint32_t width{};
    std::uint32_t height{};

    friend bool operator==(const Extent&, const Extent&) = default;
};

// renut's GeneratorMaxHeight: the console mode's own height when it holds one
// (360-1080), else max_height; always within 360-1080.
[[nodiscard]] std::uint32_t generator_max_height(
    bool docked,
    std::uint32_t height_docked,
    std::uint32_t height_handheld,
    std::uint32_t max_height) noexcept;

// The generator works at the output up to max_height lines; above, at that
// height with an even width in proportion (docked 1080p: 1280x720).
[[nodiscard]] Extent generator_extent(Extent output, std::uint32_t max_height) noexcept;

// renut's pacing: an average of the real interval, each at most 100 ms, and a
// gap of 250 ms or more restarts history.
class Pacing {
public:
    // Returns true when the gap since the last real frame restarts history.
    bool on_real(std::uint64_t now_ns) noexcept;

    // The time each image stays on screen: the real interval (or the base's
    // interval when the limiter holds it longer) over generated + 1.
    [[nodiscard]] double step_ns(std::uint32_t generated, double hold_ns = 0.0) const noexcept;

    // The swap interval a generated frame is presented with, rounded down;
    // the presenter waits out the rest.
    [[nodiscard]] static int interval_for(double step_ns, std::uint32_t refresh_hz) noexcept;

    [[nodiscard]] double average_ns() const noexcept {
        return average_ns_;
    }

    void reset() noexcept;

private:
    std::uint64_t last_ns_{};
    double average_ns_{};
};

// The window intervals of an x2 frame's two presents. They go out back to
// back, so the generated frame stays on screen exactly its own interval and
// the real one until the next generated frame: the generated one gets about
// half of the real frames' interval, the real one the least that still keeps
// the user's FPS lock.
struct X2Pace {
    std::uint32_t generated{1};
    std::uint32_t real{1};

    friend bool operator==(const X2Pace&, const X2Pace&) = default;
};

// period_ns: the real frames' interval as the game lives it, the runtime's
// own waits in it. lock_fps: FPSLocker's lock for the console's mode, 0 for
// none; it caps the real frames, as it does without generation. No pair
// asks for more refreshes than the period holds (3 % to spare), unless x2
// itself or the lock needs them, so the game is never slowed by its pace.
[[nodiscard]] X2Pace x2_pace(std::uint64_t period_ns, std::uint32_t refresh_hz, std::uint32_t lock_fps) noexcept;

// Where the shader cache is read from, in order: the folder every port and
// emulator shares (renut_lsfg_folder), then lsfg switch's own.
inline constexpr std::string_view shared_cache_root = "sdmc:/config/lsfg/Cache/Deko3D";
inline constexpr std::string_view own_cache_root = "sdmc:/switch/lsfg-switch/Cache";

[[nodiscard]] std::array<std::string, 2> cache_directories(bool performance);

} // namespace lsfg::policy
