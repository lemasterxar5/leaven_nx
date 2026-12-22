// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/policy.hpp>

#include <algorithm>

namespace lsfg::policy {

ModeInfo info(const GenerationMode mode) noexcept {
    switch (mode) {
    case GenerationMode::x2_base30:
        return {2, 30, 60};
    case GenerationMode::x3_base30:
        return {3, 30, 90};
    case GenerationMode::x4_base30:
        return {4, 30, 120};
    case GenerationMode::x2_base60:
        return {2, 60, 120};
    case GenerationMode::off:
    case GenerationMode::automatic:
        return {1, 0, 60};
    }
    return {1, 0, 60};
}

bool available(
    const GenerationMode mode, const bool docked, const std::uint32_t docked_refresh_hz) noexcept {
    switch (mode) {
    case GenerationMode::off:
    case GenerationMode::automatic:
    case GenerationMode::x2_base30:
        return true;
    case GenerationMode::x3_base30:
        return docked && docked_refresh_hz >= 90;
    case GenerationMode::x4_base30:
    case GenerationMode::x2_base60:
        return docked && docked_refresh_hz >= 120;
    }
    return false;
}

GenerationMode base30_for(const bool docked, const std::uint32_t docked_refresh_hz) noexcept {
    if (!docked) {
        return GenerationMode::x2_base30;
    }
    if (docked_refresh_hz >= 120) {
        return GenerationMode::x4_base30;
    }
    if (docked_refresh_hz >= 90) {
        return GenerationMode::x3_base30;
    }
    return GenerationMode::x2_base30;
}

GenerationMode fit(
    const GenerationMode mode, const bool docked, const std::uint32_t docked_refresh_hz) noexcept {
    if (available(mode, docked, docked_refresh_hz)) {
        return mode;
    }
    if (!docked) {
        return GenerationMode::x2_base30;
    }
    if (mode == GenerationMode::x3_base30) {
        return GenerationMode::x2_base30;
    }
    return base30_for(docked, docked_refresh_hz);
}

std::uint32_t output_refresh(const GenerationMode mode) noexcept {
    const ModeInfo mode_info = info(mode);
    return mode_info.base_fps == 0 ? 60U : mode_info.base_fps * mode_info.multiplier;
}

void AutoController::on_frame(const std::uint64_t now_ns, const std::uint64_t work_ns) noexcept {
    samples_[head_] = Sample{now_ns, work_ns};
    head_ = (head_ + 1) % capacity;
    count_ = std::min(count_ + 1, capacity);
}

std::uint32_t AutoController::fps_milli() const noexcept {
    if (count_ == 0) {
        return 0;
    }
    const std::size_t newest = (head_ + capacity - 1) % capacity;
    const std::uint64_t now = samples_[newest].at;
    std::uint64_t work = 0;
    std::uint64_t frames = 0;
    for (std::size_t index = 0; index < count_; ++index) {
        const Sample& sample = samples_[(newest + capacity - index) % capacity];
        if (now - sample.at > tuning_.window_ns) {
            break;
        }
        work += sample.work;
        ++frames;
    }
    if (work == 0 || frames < 2) {
        return 0;
    }
    const double fps = 1e9 * static_cast<double>(frames) / static_cast<double>(work);
    return static_cast<std::uint32_t>(std::min(fps, 1000.0) * 1000.0);
}

GenerationMode AutoController::wanted(
    const std::uint32_t fps, const bool docked, const std::uint32_t docked_refresh_hz) const noexcept {
    const bool on_base60 = current_ == GenerationMode::x2_base60;
    const bool on_base30 = current_ == GenerationMode::x2_base30
        || current_ == GenerationMode::x3_base30 || current_ == GenerationMode::x4_base30;

    if (!docked) {
        // Handheld only has x2 @30; a game that reaches the panel's 60 on its
        // own is better left alone.
        if (fps >= tuning_.enter_base60_milli) {
            return GenerationMode::off;
        }
        if (fps >= tuning_.enter_base30_milli || (on_base30 && fps >= tuning_.keep_base30_milli)) {
            return GenerationMode::x2_base30;
        }
        return GenerationMode::off;
    }

    if (available(GenerationMode::x2_base60, docked, docked_refresh_hz)
        && (fps >= tuning_.enter_base60_milli || (on_base60 && fps >= tuning_.keep_base60_milli))) {
        return GenerationMode::x2_base60;
    }
    // Below the 60 base the next step down is the 30 base, which keeps its
    // own hysteresis whether it is entered from above or below.
    if (fps >= tuning_.enter_base30_milli
        || ((on_base30 || on_base60) && fps >= tuning_.keep_base30_milli)) {
        return base30_for(docked, docked_refresh_hz);
    }
    return GenerationMode::off;
}

GenerationMode AutoController::decide(
    const std::uint64_t now_ns,
    const bool docked,
    const std::uint32_t docked_refresh_hz,
    bool& changed) noexcept {
    changed = false;

    // A console mode change takes effect at once: the old mode may not exist.
    const GenerationMode fitted = current_ == GenerationMode::off
        ? GenerationMode::off
        : fit(current_, docked, docked_refresh_hz);
    if (fitted != current_) {
        current_ = fitted;
        pending_ = fitted;
        pending_since_ = now_ns;
        changed = true;
        return current_;
    }

    const GenerationMode next = wanted(fps_milli(), docked, docked_refresh_hz);
    if (next == current_) {
        pending_ = current_;
        return current_;
    }
    if (next != pending_) {
        pending_ = next;
        pending_since_ = now_ns;
        return current_;
    }
    if (now_ns - pending_since_ >= tuning_.dwell_ns) {
        current_ = next;
        changed = true;
    }
    return current_;
}

void AutoController::reset() noexcept {
    head_ = 0;
    count_ = 0;
    current_ = GenerationMode::off;
    pending_ = GenerationMode::off;
    pending_since_ = 0;
}

std::uint32_t generator_max_height(
    const bool docked,
    const std::uint32_t height_docked,
    const std::uint32_t height_handheld,
    const std::uint32_t max_height) noexcept {
    std::uint32_t lines = docked ? height_docked : height_handheld;
    if (lines < 360 || lines > 1080) {
        lines = max_height;
    }
    return std::clamp(lines, 360U, 1080U);
}

Extent generator_extent(const Extent output, const std::uint32_t max_height) noexcept {
    if (output.height <= max_height || output.height == 0) {
        return output;
    }
    const auto width = static_cast<std::uint32_t>(
        (std::uint64_t{output.width} * max_height / output.height) & ~std::uint64_t{1});
    return {width, max_height};
}

bool Pacing::on_real(const std::uint64_t now_ns) noexcept {
    bool restart = false;
    if (last_ns_ != 0) {
        const std::uint64_t gap = now_ns - last_ns_;
        // renut compared the capped interval with 250 ms, which it can never
        // reach; the gap itself is what restarts history.
        restart = gap >= 250'000'000ULL;
        const double interval = std::min(100e6, static_cast<double>(gap));
        average_ns_ = average_ns_ > 0.0 ? (average_ns_ * 0.85) + (interval * 0.15) : interval;
    }
    last_ns_ = now_ns;
    return restart;
}

double Pacing::step_ns(const std::uint32_t generated, const double hold_ns) const noexcept {
    return std::max(average_ns_, hold_ns) / static_cast<double>(generated + 1U);
}

int Pacing::interval_for(const double step_ns, const std::uint32_t refresh_hz) noexcept {
    if (refresh_hz == 0) {
        return 1;
    }
    const double refresh_ns = 1e9 / static_cast<double>(refresh_hz);
    return std::clamp(static_cast<int>(step_ns / refresh_ns), 1, 4);
}

void Pacing::reset() noexcept {
    last_ns_ = 0;
    average_ns_ = 0.0;
}

X2Pace x2_pace(const std::uint64_t period_ns, const std::uint32_t refresh_hz, const std::uint32_t lock_fps) noexcept {
    if (refresh_hz == 0) {
        return X2Pace{};
    }
    // NVN's window intervals as NX-FPS uses them: 1 to 4 refreshes.
    static constexpr std::uint32_t most = 4;
    // The refreshes a real frame takes at the least: one per present, and
    // under a lock as many as its rate leaves (30 on 120 Hz: 4).
    std::uint32_t least = 2;
    if (lock_fps != 0 && lock_fps < refresh_hz) {
        least = std::max(least, (refresh_hz + lock_fps - 1U) / lock_fps);
    }
    least = std::min(least, 2U * most);
    // Refreshes per real frame, in thousandths; never under the least, which
    // is what the display holds a faster game to.
    const std::uint64_t measured = period_ns * refresh_hz / 1'000'000ULL;
    const std::uint64_t refreshes = std::max<std::uint64_t>(measured, std::uint64_t{least} * 1000ULL);
    const auto real_for = [least](const std::uint32_t generated) noexcept {
        return std::clamp(least > generated ? least - generated : 1U, 1U, most);
    };
    // Half the period, a half rounded down: the real frame keeps the longer
    // share when the refreshes are odd.
    auto generated = static_cast<std::uint32_t>(std::clamp<std::uint64_t>((refreshes + 999ULL) / 2000ULL, 1ULL, most));
    std::uint32_t real = real_for(generated);
    while (generated > 1U && generated + real > least
        && std::uint64_t{generated + real} * 1030ULL > refreshes) {
        --generated;
        real = real_for(generated);
    }
    return X2Pace{generated, real};
}

std::array<std::string, 2> cache_directories(const bool performance) {
    const std::string_view mode = performance ? "/Performance" : "/Quality";
    return {std::string{shared_cache_root}.append(mode), std::string{own_cache_root}.append(mode)};
}

} // namespace lsfg::policy
