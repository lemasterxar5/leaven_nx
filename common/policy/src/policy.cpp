// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/policy.hpp>

#include <algorithm>
#include <bit>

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
    const std::uint32_t max_height,
    const std::uint32_t flow_denominator) noexcept {
    std::uint32_t lines = docked ? height_docked : height_handheld;
    if (lines < 360 || lines > 1080) {
        lines = max_height;
    }
    const std::uint32_t least = flow_denominator >= 3U ? 512U : 360U;
    return std::clamp(lines, least, 1080U);
}

Extent generator_extent(const Extent output, const std::uint32_t max_height) noexcept {
    if (output.height <= max_height || output.height == 0) {
        return output;
    }
    const auto width = static_cast<std::uint32_t>(
        (std::uint64_t{output.width} * max_height / output.height) & ~std::uint64_t{1});
    return {width, max_height};
}

bool Pacing::on_real(const std::uint64_t now_ns, const std::uint64_t held_ns) noexcept {
    bool restart = false;
    if (last_ns_ != 0) {
        const std::uint64_t gap = now_ns - last_ns_;
        // renut compared the capped interval with 250 ms, which it can never
        // reach; the gap itself is what restarts history.
        restart = gap >= 250'000'000ULL;
        const double interval = std::min(100e6, static_cast<double>(gap - std::min(gap, held_ns)));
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

std::uint64_t SteadyPace::start(const std::uint64_t at_ns, const std::uint64_t refresh_ns) const noexcept {
    const std::uint64_t shown = at_ns + latch_ns;
    if (!anchored_ || refresh_ns == 0 || shown > boundary_ns_ + pause_ns) {
        return shown + refresh_ns / 2U;
    }
    if (shown <= boundary_ns_) {
        return boundary_ns_;
    }
    return boundary_ns_ + (shown - boundary_ns_ + refresh_ns - 1U) / refresh_ns * refresh_ns;
}

std::uint64_t SteadyPace::presented(const std::uint64_t at_ns, const std::uint32_t interval,
    const std::uint64_t refresh_ns, const std::uint64_t content_ns, const Kind kind) noexcept {
    const bool continued = anchored_ && refresh_ns != 0 && at_ns + latch_ns <= boundary_ns_ + pause_ns;
    const std::uint64_t begin = start(at_ns, refresh_ns);
    if (continued) {
        if (kind != Kind::real_after) {
            if (at_ns + latch_ns <= boundary_ns_) {
                ++steps_.early;
            } else {
                ++steps_.late;
            }
        }
        // The frame before stayed from its start to this one's: its middle
        // against what it showed.
        const std::int64_t middle = static_cast<std::int64_t>(last_start_ns_ + (begin - last_start_ns_) / 2U);
        const std::int64_t error = middle - static_cast<std::int64_t>(last_content_ns_);
        if (last_error_valid_) {
            const std::int64_t step = (error - last_error_ns_) / 1000;
            ++steps_.count;
            steps_.squares += static_cast<std::uint64_t>(step * step);
        }
        last_error_ns_ = error;
        last_error_valid_ = true;
    } else {
        last_error_valid_ = false;
    }
    anchored_ = refresh_ns != 0;
    boundary_ns_ = begin + std::uint64_t{std::max(interval, 1U)} * refresh_ns;
    last_start_ns_ = begin;
    last_content_ns_ = content_ns;
    if (kind != Kind::generated) {
        real_start_ns_ = begin;
    }
    return begin;
}

void SteadyPace::note_delay(const std::uint64_t delay_ns) noexcept {
    delays_us_[delay_next_] = static_cast<std::uint32_t>(std::min<std::uint64_t>(delay_ns / 1000U, 0xFFFF'FFFFULL));
    delay_next_ = (delay_next_ + 1U) % delay_samples;
    delay_count_ = std::min(delay_count_ + 1U, delay_samples);
}

std::uint64_t SteadyPace::delay_quantile() const noexcept {
    if (delay_count_ == 0) {
        return 0;
    }
    std::array<std::uint32_t, delay_samples> sorted{};
    std::copy_n(delays_us_.begin(), delay_count_, sorted.begin());
    const std::uint32_t at = std::min(delay_count_ * 9U / 10U, delay_count_ - 1U);
    std::nth_element(sorted.begin(), sorted.begin() + at, sorted.begin() + delay_count_);
    return std::uint64_t{sorted[at]} * 1000U;
}

std::uint32_t SteadyPace::real_interval(const std::uint64_t real_start_ns, const std::uint64_t due_ns,
    const std::uint64_t refresh_ns, const std::uint32_t least) noexcept {
    const std::uint32_t floor = std::clamp(least, 1U, most);
    if (refresh_ns == 0 || due_ns <= real_start_ns) {
        return floor;
    }
    const std::uint64_t refreshes = (due_ns - real_start_ns + refresh_ns - 1U) / refresh_ns;
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(refreshes, floor, most));
}

bool SteadyPace::has_room(const std::uint64_t period_ns, const std::uint32_t generated, const std::uint32_t least,
    const std::uint64_t refresh_ns) noexcept {
    return refresh_ns != 0 && period_ns * 4U >= (std::uint64_t{generated + least} * 4U + 1U) * refresh_ns;
}

float SteadyPace::timestamp(const std::uint64_t before_ns, const std::uint32_t generated, const std::uint32_t real,
    const std::uint64_t refresh_ns) noexcept {
    if (before_ns == 0 || refresh_ns == 0) {
        return 0.5F;
    }
    const double refresh = static_cast<double>(refresh_ns);
    const double before = static_cast<double>(before_ns) / 2.0;
    const double shown = static_cast<double>(generated) * refresh;
    const double after = static_cast<double>(real) * refresh / 2.0;
    return static_cast<float>(std::clamp((before + shown / 2.0) / (before + shown + after), 0.25, 0.75));
}

SteadyPace::Steps SteadyPace::take_steps() noexcept {
    const Steps taken = steps_;
    steps_ = Steps{};
    return taken;
}

void SteadyPace::reset() noexcept {
    *this = SteadyPace{};
}

void SteadyRelease::presented(const std::uint64_t at_ns, const std::uint64_t start_ns,
    const std::uint64_t refresh_ns) noexcept {
    if (refresh_ns == 0) {
        const std::uint64_t last = last_release_ns_;
        reset();
        last_release_ns_ = last;
        return;
    }
    refresh_ns_ = refresh_ns;
    const std::uint64_t period = start_ns_ != 0 && start_ns > start_ns_ ? start_ns - start_ns_ : 0;
    start_ns_ = start_ns;
    lead_ns_ = start_ns > at_ns ? start_ns - at_ns : 0;
    if (period > refresh_ns * most_pair_refreshes) {
        // A pause: the run starts again.
        holding_ = false;
        finishing_ = false;
        run_ = 0;
        finish_run_ = 0;
        short_bits_ = 0;
        period_ns_ = 0;
        return;
    }
    if (period != 0) {
        period_ns_ = period;
    }
    if (pause_ != 0) {
        --pause_;
    }
    if (!holding_) {
        run_ = lead_ns_ * 5U >= refresh_ns * 6U ? run_ + 1U : 0U;
        if (run_ >= run_to_hold && period_ns_ != 0) {
            holding_ = true;
            short_bits_ = 0;
            finish_run_ = 0;
        }
        return;
    }
    short_bits_ = ((short_bits_ << 1U) | (lead_ns_ * 2U < refresh_ns ? 1U : 0U)) & 0xFU;
    check_short();
}

void SteadyRelease::check_short() noexcept {
    if (std::popcount(short_bits_) < 2) {
        return;
    }
    short_bits_ = 0;
    finish_run_ = 0;
    if (finishing_) {
        finishing_ = false;
        pause_ = finish_pause_pairs;
        return;
    }
    holding_ = false;
    run_ = 0;
}

void SteadyRelease::note_capture(const std::uint64_t done_ns, const std::uint64_t seen_ns,
    const std::uint64_t generation_ns) noexcept {
    if (!holding_ || finishing_ || refresh_ns_ == 0 || period_ns_ == 0 || start_ns_ == 0) {
        finish_run_ = 0;
        return;
    }
    if (done_ns == 0 && seen_ns < start_ns_) {
        // Not done, the pair not due yet: nothing known.
        return;
    }
    const auto refresh = static_cast<std::int64_t>(refresh_ns_);
    const auto period = static_cast<std::int64_t>(period_ns_);
    // The pair's copies were done (at the latest) with the capture behind them.
    const std::int64_t margin = done_ns == 0 ? -1 : static_cast<std::int64_t>(start_ns_) - static_cast<std::int64_t>(done_ns);
    if (margin * 2 < refresh) {
        short_bits_ |= 1U;
        finish_lead_ns_ = -period;
        finish_run_ = 0;
        check_short();
        return;
    }
    if (last_release_ns_ == 0 || done_ns <= last_release_ns_) {
        finish_run_ = 0;
        return;
    }
    finish_lead_ns_ = period - static_cast<std::int64_t>(done_ns - last_release_ns_ + generation_ns + finish_spare_ns);
    finish_run_ = finish_lead_ns_ * 4 >= refresh * 3 ? finish_run_ + 1U : 0U;
    if (pause_ == 0 && finish_run_ >= run_to_finish) {
        finishing_ = true;
        short_bits_ = 0;
        finish_run_ = 0;
    }
}

std::uint64_t SteadyRelease::release_at(const std::uint64_t now_ns) const noexcept {
    if (!holding_ || start_ns_ == 0 || period_ns_ == 0) {
        return 0;
    }
    std::uint64_t target = start_ns_;
    if (last_release_ns_ != 0) {
        target = std::min(target, last_release_ns_ + period_ns_ + period_ns_ / 8U);
    }
    if (target <= now_ns) {
        return 0;
    }
    return std::min(target, now_ns + 2U * period_ns_);
}

void SteadyRelease::reset() noexcept {
    *this = SteadyRelease{};
}

void StartHold::frame(const std::uint64_t needed_ns, const std::uint64_t room_ns) noexcept {
    // An eighth of each new frame.
    average_ns_ = average_ns_ - average_ns_ / 8U + needed_ns / 8U;
    if (average_ns_ + behind_ns > room_ns) {
        behind_ = true;
    } else if (average_ns_ + leave_ns <= room_ns) {
        behind_ = false;
    }
    if (needed_ns + leave_ns > room_ns) {
        holding_ = false;
        run_ = 0;
        return;
    }
    if (holding_) {
        return;
    }
    run_ = needed_ns + enter_ns <= room_ns ? run_ + 1U : 0U;
    holding_ = run_ >= run_to_hold;
}

void StartHold::reset() noexcept {
    *this = StartHold{};
}

std::array<std::string, 2> cache_directories(const bool performance) {
    const std::string_view mode = performance ? "/Performance" : "/Quality";
    return {std::string{shared_cache_root}.append(mode), std::string{own_cache_root}.append(mode)};
}

} // namespace lsfg::policy
