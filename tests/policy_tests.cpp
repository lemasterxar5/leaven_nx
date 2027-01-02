// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/block_linear.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/common/protocol.hpp>
#include <lsfg/common/start_guard.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using lsfg::protocol::GenerationMode;
namespace policy = lsfg::policy;

int g_failures = 0;

void require(const bool condition, const std::string_view what) {
    if (!condition) {
        std::printf("FAIL: %.*s\n", static_cast<int>(what.size()), what.data());
        ++g_failures;
    }
}

constexpr std::uint64_t ms = 1'000'000ULL;

void test_refresh() {
    // The acceptance targets: x2, x3, x4 at a 30 base give 60, 90, 120 Hz;
    // x2 at a 60 base gives 120 Hz.
    require(policy::output_refresh(GenerationMode::x2_base30) == 60, "x2 @30 outputs 60 Hz");
    require(policy::output_refresh(GenerationMode::x3_base30) == 90, "x3 @30 outputs 90 Hz");
    require(policy::output_refresh(GenerationMode::x4_base30) == 120, "x4 @30 outputs 120 Hz");
    require(policy::output_refresh(GenerationMode::x2_base60) == 120, "x2 @60 outputs 120 Hz");
    require(policy::output_refresh(GenerationMode::off) == 60, "off restores 60 Hz");
    require(policy::generated_frames(GenerationMode::x3_base30) == 2, "x3 generates two frames");
    require(policy::generated_frames(GenerationMode::x4_base30) == 3, "x4 generates three frames");
    require(policy::info(GenerationMode::x2_base60).base_fps == 60, "x2 @60 holds a 60 base");
}

void test_availability() {
    for (const auto mode : {GenerationMode::x3_base30, GenerationMode::x4_base30, GenerationMode::x2_base60}) {
        require(!policy::available(mode, false, 120), "handheld offers x2 @30 only");
    }
    require(policy::available(GenerationMode::x2_base30, false, 60), "handheld offers x2 @30");
    require(policy::available(GenerationMode::x4_base30, true, 120), "docked 120 Hz offers x4");
    require(!policy::available(GenerationMode::x4_base30, true, 90), "docked 90 Hz has no x4");
    require(policy::available(GenerationMode::x3_base30, true, 90), "docked 90 Hz offers x3");

    // Undocking drops any docked mode to x2 @30 on its own.
    for (const auto mode : {GenerationMode::x3_base30, GenerationMode::x4_base30, GenerationMode::x2_base60}) {
        require(policy::fit(mode, false, 120) == GenerationMode::x2_base30, "undocking drops to x2 @30");
    }
    require(policy::fit(GenerationMode::x4_base30, true, 90) == GenerationMode::x3_base30,
        "a lower refresh drops x4 to x3");
    require(policy::fit(GenerationMode::x3_base30, true, 60) == GenerationMode::x2_base30,
        "a 60 Hz dock drops x3 to x2");

    // The plugin's own mode: x2 at every refresh a display can be set to. A
    // display at 110 Hz gave x3, which the plugin cannot build, and ended
    // generation (Tears of the Kingdom).
    for (std::uint32_t hz = 0; hz <= 255; ++hz) {
        for (const bool docked : {false, true}) {
            const GenerationMode mode = policy::x2_for(docked, hz);
            require(policy::generated_frames(mode) == 1, "x2 at every refresh");
            require((mode == GenerationMode::x2_base60) == (docked && hz >= 120), "base 60 where 120 is shown");
        }
    }
}

// Feeds frames of a given rate of game work for a duration.
void run(policy::AutoController& controller, std::uint64_t& now, const double fps,
    const std::uint64_t duration, const bool docked, const std::uint32_t refresh,
    std::uint32_t& changes) {
    const auto work = static_cast<std::uint64_t>(1e9 / fps);
    const std::uint64_t end = now + duration;
    while (now < end) {
        // While LSFG holds the base the interval is longer than the work.
        now += std::max<std::uint64_t>(work, 33 * ms);
        controller.on_frame(now, work);
        bool changed = false;
        static_cast<void>(controller.decide(now, docked, refresh, changed));
        changes += changed ? 1U : 0U;
    }
}

void test_auto() {
    policy::AutoController controller;
    std::uint64_t now = 1000 * ms;
    std::uint32_t changes = 0;

    run(controller, now, 60.0, 3000 * ms, true, 120, changes);
    require(controller.current() == GenerationMode::x2_base60, "docked at 60 FPS Auto picks x2 @60");
    require(controller.fps_milli() > 55'000, "the work-based rate sees through the hold");

    // 52 FPS stays inside x2 @60's hysteresis.
    changes = 0;
    run(controller, now, 52.0, 3000 * ms, true, 120, changes);
    require(controller.current() == GenerationMode::x2_base60 && changes == 0,
        "52 FPS keeps x2 @60 (hysteresis)");

    // 40 FPS: one step down to the 30 base, x4 at 120 Hz.
    run(controller, now, 40.0, 3000 * ms, true, 120, changes);
    require(controller.current() == GenerationMode::x4_base30, "40 FPS steps down to x4 @30 at 120 Hz");

    // 26 FPS keeps the 30 base; 20 turns LSFG off.
    changes = 0;
    run(controller, now, 26.0, 3000 * ms, true, 120, changes);
    require(controller.current() == GenerationMode::x4_base30 && changes == 0, "26 FPS keeps the 30 base");
    run(controller, now, 20.0, 3000 * ms, true, 120, changes);
    require(controller.current() == GenerationMode::off, "20 FPS turns LSFG off");

    // From off, a rate flickering around 28 FPS switches on at most once.
    changes = 0;
    for (int round = 0; round < 10; ++round) {
        run(controller, now, 29.0, 300 * ms, true, 90, changes);
        run(controller, now, 27.0, 300 * ms, true, 90, changes);
    }
    require(changes <= 1, "no oscillation around 28 FPS from off");

    // At 90 Hz the 30 base is x3, and once on, the same flicker changes nothing.
    run(controller, now, 35.0, 3000 * ms, true, 90, changes);
    require(controller.current() == GenerationMode::x3_base30, "at 90 Hz the 30 base is x3");
    changes = 0;
    for (int round = 0; round < 10; ++round) {
        run(controller, now, 29.0, 300 * ms, true, 90, changes);
        run(controller, now, 27.0, 300 * ms, true, 90, changes);
    }
    require(changes == 0, "no oscillation around 28 FPS once on");

    // Undocking takes effect at once and drops to x2 @30.
    bool changed = false;
    require(controller.decide(now, false, 90, changed) == GenerationMode::x2_base30 && changed,
        "undocking moves Auto to x2 @30 at once");

    // Handheld, a game that reaches 60 is left alone.
    run(controller, now, 60.0, 3000 * ms, false, 60, changes);
    require(controller.current() == GenerationMode::off, "handheld at 60 FPS stays off");
}

void test_generator() {
    require(policy::generator_max_height(true, 0, 0, 720) == 512 && policy::generator_max_height(false, 0, 0, 720) == 360,
        "512 lines docked and 360 handheld when none were chosen");
    require(policy::generator_max_height(true, 0, 720, 720) == 512 && policy::generator_max_height(false, 720, 0, 720) == 360,
        "the other mode's height changes nothing");
    require(policy::generator_max_height(true, 0, 0, 480) == 480 && policy::generator_max_height(true, 0, 0, 1080) == 512,
        "max_height only lowers the default");
    require(policy::generator_max_height(false, 0, 540, 720) == 540, "handheld height applies");
    require(policy::generator_max_height(true, 200, 0, 720) == 512, "out-of-range height is ignored");
    require(policy::generator_max_height(true, 1080, 0, 720) == 1080, "docked 1080 applies");
    require(policy::generator_max_height(true, 480, 0, 720) == 480 && policy::generator_max_height(true, 360, 0, 720) == 360,
        "down to 360 lines at any flow");
    // The flow scale asked for wherever the chain runs at it; under 125
    // texels a side, the least of whole percents that leaves 128.
    using policy::flow_fraction;
    using policy::FlowFraction;
    require(flow_fraction({1280, 720}, 4) == FlowFraction{1, 4} && flow_fraction({1280, 720}, 3) == FlowFraction{1, 4}
            && flow_fraction({910, 512}, 4) == FlowFraction{1, 4} && flow_fraction({640, 360}, 2) == FlowFraction{1, 2}
            && flow_fraction({640, 360}, 1) == FlowFraction{1, 1},
        "as asked where it ran");
    require(flow_fraction({640, 360}, 4) == FlowFraction{9, 25} && flow_fraction({852, 480}, 4) == FlowFraction{27, 100},
        "more of it under 500 lines at a quarter");
    require(flow_fraction({200, 100}, 4) == FlowFraction{1, 1} && flow_fraction({0, 0}, 4) == FlowFraction{1, 1},
        "all of it for what no scale does");

    const policy::Extent docked = policy::generator_extent({1920, 1080}, 720);
    require(docked == policy::Extent{1280, 720}, "docked 1080p generates at 1280x720");
    const policy::Extent handheld = policy::generator_extent({1280, 720}, 720);
    require(handheld == policy::Extent{1280, 720}, "handheld generates at the output");
    const policy::Extent odd = policy::generator_extent({1920, 1080}, 541);
    require(odd.height == 541 && odd.width % 2 == 0, "the width stays even");
}

void test_pacing() {
    policy::Pacing pacing;
    std::uint64_t now = 1000 * ms;
    require(!pacing.on_real(now), "the first frame restarts nothing");
    for (int frame = 0; frame < 120; ++frame) {
        now += 33 * ms;
        require(!pacing.on_real(now), "steady frames restart nothing");
    }
    require(pacing.average_ns() > 32e6 && pacing.average_ns() < 34e6, "average follows the interval");
    require(pacing.step_ns(1) > 16e6 && pacing.step_ns(1) < 17e6, "x2 shows each image half the interval");
    require(pacing.step_ns(3) > 8e6 && pacing.step_ns(3) < 8.5e6, "x4 a quarter");
    require(policy::Pacing::interval_for(pacing.step_ns(3), 120) == 1, "x4 at 120 Hz presents every refresh");
    require(policy::Pacing::interval_for(pacing.step_ns(1), 60) == 1, "x2 at 60 Hz presents every refresh");
    now += 300 * ms;
    require(pacing.on_real(now), "a 300 ms gap restarts history");
    require(pacing.average_ns() <= 34e6 + 0.15 * 100e6, "a gap counts at most 100 ms");
}

void test_steady_pace() {
    using Steady = policy::SteadyPace;
    using Kind = Steady::Kind;
    constexpr std::uint64_t ms = 1'000'000ULL;
    constexpr std::uint64_t refresh = 8'333'333ULL;  // 120 Hz
    Steady steady;
    require(!steady.anchored(), "steady: no grid before a present");
    require(steady.start(100 * ms, refresh) == 100 * ms + Steady::latch_ns + refresh / 2U,
        "steady: the first present half a refresh after it can show");
    // A pair: the generated frame for 2 refreshes, the real one behind it.
    const std::uint64_t generated = steady.presented(100 * ms, 2, refresh, 80 * ms, Kind::generated);
    require(steady.boundary() == generated + 2U * refresh, "steady: the generated frame's least end");
    const std::uint64_t real = steady.presented(100 * ms + 300'000, 3, refresh, 100 * ms, Kind::real_after);
    require(real == generated + 2U * refresh, "steady: the real frame right after its generated one");
    require(steady.real_start() == real, "steady: the real frame's start kept");
    require(steady.boundary() == real + 3U * refresh, "steady: the real frame's least end");
    // In time for the boundary: shown there; late: the grid's next refresh.
    require(steady.start(real + refresh, refresh) == real + 3U * refresh, "steady: an early pair waits");
    const std::uint64_t late_at = real + 3U * refresh + 2 * ms;
    require(steady.start(late_at, refresh) == real + 4U * refresh, "steady: a late pair at the grid's next refresh");
    require(steady.start(real + 3U * refresh + Steady::pause_ns + 5 * ms, refresh)
            == real + 3U * refresh + Steady::pause_ns + 5 * ms + Steady::latch_ns + refresh / 2U,
        "steady: after a pause the grid starts again");
    const Steady::Steps steps = steady.take_steps();
    require(steps.early == 0 && steps.late == 0, "steady: the first pair is neither early nor late");
    require(steady.take_steps().count == 0, "steady: taken steps start again");
    steady.lost();
    require(!steady.anchored(), "steady: a present it cannot follow drops the grid");

    // The real frame's interval: rounded up to the next pair's due time.
    require(Steady::real_interval(0, 20 * ms, refresh, 1) == 3, "steady: 20 ms at 120 Hz is 3 refreshes");
    require(Steady::real_interval(0, 2 * refresh, refresh, 1) == 2, "steady: exactly 2 refreshes is 2");
    require(Steady::real_interval(0, 1 * ms, refresh, 2) == 2, "steady: never under the pace's least");
    require(Steady::real_interval(10 * ms, 5 * ms, refresh, 1) == 1, "steady: due already passed, the least");
    require(Steady::real_interval(0, 100 * ms, refresh, 1) == 4, "steady: at most 4 refreshes");
    require(Steady::real_interval(0, 20 * ms, 0, 1) == 1, "steady: no refresh, the least");
    // Room: 25 real at 120 Hz (2 + 1) has it, 60 real (1 + 1) does not.
    require(Steady::has_room(40 * ms, 2, 1, refresh), "steady: 25 real at 120 Hz has room");
    require(!Steady::has_room(16'667'000ULL, 1, 1, refresh), "steady: 60 real at 120 Hz has none");
    require(!Steady::has_room(33'333'000ULL, 2, 2, refresh), "steady: a lock of 30 at 120 Hz has none");
    require(Steady::has_room(40 * ms, 1, 1, 16'666'667ULL), "steady: 25 real at 60 Hz has room");
    require(!Steady::has_room(33'333'000ULL, 1, 1, 16'666'667ULL), "steady: 30 real at 60 Hz has none");
    // The timestamp: 0.5 when the real frames around stay as long.
    require(Steady::timestamp(3U * refresh, 2, 3, refresh) == 0.5F, "steady: even real frames, 0.5");
    require(Steady::timestamp(0, 2, 3, refresh) == 0.5F, "steady: nothing before, 0.5");
    const float longer_before = Steady::timestamp(4U * refresh, 2, 2, refresh);
    require(longer_before > 0.5F && longer_before < 0.75F, "steady: a longer real frame before, later");
    const float longer_after = Steady::timestamp(2U * refresh, 2, 4, refresh);
    require(longer_after < 0.5F && longer_after > 0.25F, "steady: a longer real frame after, sooner");
    require(Steady::timestamp(100U * refresh, 1, 1, refresh) == 0.75F, "steady: kept to 0.75");

    // Delays: what nine in ten stayed under.
    Steady delays;
    require(delays.delay_quantile() == 0, "steady: no delay yet");
    for (std::uint64_t value = 1; value <= 64; ++value) {
        delays.note_delay(value * ms);
    }
    require(delays.delay_quantile() == 58 * ms, "steady: the 58th of 64");
    for (std::uint32_t again = 0; again < 64; ++again) {
        delays.note_delay(5 * ms);
    }
    require(delays.delay_quantile() == 5 * ms, "steady: only the last 64 count");

    // A steady run: pairs in time, each step on screen what the game's was.
    Steady run;
    std::uint64_t game = 0;
    for (std::uint32_t frame = 0; frame < 20; ++frame) {
        game += 40 * ms;
        const std::uint64_t at = game + 4 * ms;
        const std::uint64_t start = run.start(at, refresh);
        run.presented(at, 2, refresh, game - 20 * ms, Kind::generated);
        const std::uint64_t due = game + 40 * ms + 4 * ms + Steady::latch_ns;
        const std::uint32_t real = Steady::real_interval(start + 2U * refresh, due, refresh, 1);
        run.presented(at + 300'000, real, refresh, game, Kind::real_after);
    }
    const Steady::Steps taken = run.take_steps();
    require(taken.early + taken.late == 19, "steady: every pair after the first counted");
    require(taken.late <= 1, "steady: pairs in time for the refresh their real frame held");
    require(taken.count > 30, "steady: steps measured");
}

void test_steady_release() {
    using Release = policy::SteadyRelease;
    constexpr std::uint64_t refresh = 16'666'667ULL;  // 60 Hz
    constexpr std::uint64_t pair = 3U * refresh;      // a 20 fps lock: 1 + 2
    // Holding from run_to_hold pairs presented lead before their start.
    const auto held = [](Release& release, std::uint64_t& start, const std::uint64_t lead) {
        for (std::uint32_t frame = 0; frame < Release::run_to_hold; ++frame) {
            start += pair;
            release.presented(start - lead, start, refresh);
        }
    };
    Release release;
    require(!release.holding() && release.release_at(0) == 0, "release: nothing held at first");
    // Pairs presented 80 ms before their refresh: the window's queue full.
    std::uint64_t start = 1'000 * ms;
    for (std::uint32_t frame = 1; frame < Release::run_to_hold; ++frame) {
        start += pair;
        release.presented(start - 80 * ms, start, refresh);
    }
    require(!release.holding(), "release: not before a run of early pairs");
    start += pair;
    release.presented(start - 80 * ms, start, refresh);
    require(release.holding(), "release: held after the run");
    require(release.lead() == 80 * ms && release.period() == pair, "release: the lead and the pair's period");
    require(release.release_at(start - 30 * ms) == start, "release: back at the pair's start");
    require(release.release_at(start - 120 * ms) == start - 120 * ms + 2U * pair, "release: at most two pairs from now");
    release.released(start - 70 * ms);
    require(release.release_at(start - 60 * ms) == start - 70 * ms + pair + pair / 8U,
        "release: an eighth of a pair past a pair after the last time at most");
    require(release.release_at(start + 1U) == 0, "release: a start gone by, now");
    // A short pair alone keeps the hold; two in the last four end it.
    start += pair;
    release.presented(start - 2 * ms, start, refresh);
    require(release.holding(), "release: one short pair kept");
    start += pair;
    release.presented(start - 29 * ms, start, refresh);
    start += pair;
    release.presented(start - 3 * ms, start, refresh);
    require(!release.holding() && release.release_at(0) == 0, "release: two short pairs in four end it");

    // A game short of time (its pairs within a refresh of theirs) is never held.
    Release busy;
    std::uint64_t at = 0;
    for (std::uint32_t frame = 0; frame < 100; ++frame) {
        at += 41 * ms;
        busy.presented(at, at + 15 * ms, refresh);
    }
    require(!busy.holding(), "release: a busy game is not held");
    Release none;
    none.presented(10 * ms, 90 * ms, 0);
    require(!none.holding() && none.release_at(0) == 0, "release: no refresh, nothing held");
    // A pause (pairs eight refreshes apart and more) ends the hold.
    Release paused;
    start = 1'000 * ms;
    held(paused, start, 80 * ms);
    require(paused.holding(), "release: held before the pause");
    start += 9U * refresh;
    paused.presented(start - 80 * ms, start, refresh);
    require(!paused.holding() && paused.period() == 0, "release: a pause ends the hold");

    // The copies of the pair before, queued ahead of the capture: not done
    // by the pair's start, or done less than half a refresh before it.
    Release late;
    start = 1'000 * ms;
    held(late, start, 30 * ms);
    late.released(start);
    start += pair;
    late.presented(start - 30 * ms, start, refresh);
    late.note_capture(0, start - 5 * ms, 6 * ms);
    require(late.holding() && late.finish_lead() == 0, "release: a capture not done before its pair is due tells nothing");
    late.released(start - 5 * ms);
    start += pair;
    late.presented(start - 30 * ms, start, refresh);
    late.note_capture(0, start, 6 * ms);
    require(late.holding() && late.finish_lead() == -static_cast<std::int64_t>(pair), "release: one late pair kept");
    late.released(start);
    start += pair;
    late.presented(start - 30 * ms, start, refresh);
    late.note_capture(start - 5 * ms, start - 5 * ms, 6 * ms);
    require(!late.holding(), "release: two late copies in four end the hold");

    // Finishing frames in their own present.
    Release finish;
    start = 1'000 * ms;
    held(finish, start, 30 * ms);
    require(finish.holding() && !finish.finishing(), "finish: held, frames in flight");
    std::uint64_t back = start;
    finish.released(back);
    // The capture behind each pair done 30 ms after the present came back,
    // 6 ms generating: 50 - 30 - 6 - 1 leaves 13 ms, three quarters of a
    // refresh and more.
    const auto step = [&](Release& release, const std::uint64_t to_done) {
        start += pair;
        release.presented(start - 30 * ms, start, refresh);
        release.note_capture(back + to_done, back + to_done, 6 * ms);
    };
    for (std::uint32_t frame = 1; frame < Release::run_to_finish; ++frame) {
        step(finish, 30 * ms);
        back = start;
        finish.released(back);
    }
    require(!finish.finishing(), "finish: not before a run");
    require(finish.finish_lead() == static_cast<std::int64_t>(pair) - static_cast<std::int64_t>(37 * ms),
        "finish: the lead it would leave");
    step(finish, 30 * ms);
    require(finish.finishing(), "finish: after the run");
    back = start;
    finish.released(back);
    // The next present shows the frame left in flight, then finishes its own:
    // its pair starts a pair later, and the game's present comes back an
    // eighth of a pair later each time until it does at that start.
    start += pair;
    finish.presented(start - 30 * ms, start, refresh);
    start += pair;
    finish.presented(start - 55 * ms, start, refresh);
    std::uint64_t release_back = finish.release_at(start - 55 * ms);
    require(release_back == back + pair + pair / 8U, "finish: eased in, an eighth of a pair");
    finish.released(release_back);
    for (std::uint32_t frame = 2; frame <= 10 && release_back != start; ++frame) {
        start += pair;
        finish.presented(start - 40 * ms, start, refresh);
        const std::uint64_t expected = std::min(start, release_back + pair + pair / 8U);
        release_back = finish.release_at(start - 40 * ms);
        require(release_back == expected, "finish: an eighth of a pair further each time");
        finish.released(release_back);
    }
    require(release_back == start, "finish: eased to the pair's own start");
    // Two short pairs: the frames go back in flight at once, and stay so a while.
    start += pair;
    finish.presented(start - 3 * ms, start, refresh);
    start += pair;
    finish.presented(start - 4 * ms, start, refresh);
    require(finish.holding() && !finish.finishing(), "finish: two short pairs, frames in flight again");
    back = start;
    finish.released(back);
    for (std::uint32_t frame = 0; frame < 2U * Release::run_to_finish; ++frame) {
        step(finish, 30 * ms);
        back = start;
        finish.released(back);
    }
    require(finish.holding() && !finish.finishing(), "finish: not tried again for a while");
    // A capture too late for three quarters of a refresh: in flight still.
    Release tight;
    start = 1'000 * ms;
    held(tight, start, 30 * ms);
    back = start;
    tight.released(back);
    for (std::uint32_t frame = 0; frame < 4U * Release::run_to_finish; ++frame) {
        step(tight, 33 * ms);
        back = start;
        tight.released(back);
    }
    require(tight.holding() && !tight.finishing(), "finish: 10 ms left is too little");
    finish.reset();
    require(!finish.holding() && !finish.finishing() && finish.release_at(0) == 0, "finish: reset");
}

void test_x2_pace() {
    using Pace = policy::X2Pace;
    constexpr std::uint64_t us = 1'000ULL;
    // 60 Hz: 30 real fill the display, one refresh each.
    require(policy::x2_pace(33'333 * us, 60, 0) == Pace{1, 1}, "x2 at 60 Hz: 1 + 1 at 30 real");
    require(policy::x2_pace(16'667 * us, 60, 0) == Pace{1, 1}, "a faster game is held at 1 + 1");
    require(policy::x2_pace(0, 60, 0) == Pace{1, 1}, "no period yet: 1 + 1");
    // 24 real (Sparking Zero docked): 2.5 refreshes, nothing better fits.
    require(policy::x2_pace(41'400 * us, 60, 0) == Pace{1, 1}, "24 real at 60 Hz: 1 + 1");
    // 20 real: 3 refreshes; 2 + 1 would hold the game at exactly 20.
    require(policy::x2_pace(50'000 * us, 60, 0) == Pace{1, 1}, "20 real at 60 Hz: the real frame keeps two");
    require(policy::x2_pace(55'000 * us, 60, 0) == Pace{2, 1}, "18 real at 60 Hz: 2 + 1");
    // 10 real (0100A3D008C5C000's dump): the generated frame 50 ms, not 16.
    require(policy::x2_pace(98'300 * us, 60, 0) == Pace{3, 1}, "10 real at 60 Hz: 3 + 1");
    // 120 Hz.
    require(policy::x2_pace(16'667 * us, 120, 0) == Pace{1, 1}, "60 real at 120 Hz: 1 + 1");
    require(policy::x2_pace(25'000 * us, 120, 0) == Pace{1, 1}, "40 real at 120 Hz: 1 + 1");
    require(policy::x2_pace(28'600 * us, 120, 0) == Pace{2, 1}, "35 real at 120 Hz: 16 ms generated, not 8");
    require(policy::x2_pace(33'333 * us, 120, 0) == Pace{2, 1}, "30 real at 120 Hz: 2 + 1, no 30 cap");
    require(policy::x2_pace(100'000 * us, 120, 0) == Pace{4, 1}, "at most 4 refreshes");
    // FPSLocker's lock caps the real frames.
    require(policy::x2_pace(16'667 * us, 120, 30) == Pace{2, 2}, "lock 30 at 120 Hz: 2 + 2");
    require(policy::x2_pace(50'000 * us, 120, 30) == Pace{3, 1}, "lock 30, 20 real: 3 + 1");
    require(policy::x2_pace(16'667 * us, 120, 60) == Pace{1, 1}, "lock 60 at 120 Hz: 1 + 1");
    require(policy::x2_pace(33'333 * us, 60, 30) == Pace{1, 1}, "lock 30 at 60 Hz: 1 + 1");
    require(policy::x2_pace(33'333 * us, 60, 20) == Pace{1, 2}, "lock 20 at 60 Hz: 1 + 2");
    require(policy::x2_pace(16'667 * us, 60, 60) == Pace{1, 1}, "a lock at the refresh is no cap");
    require(policy::x2_pace(16'667 * us, 0, 0) == Pace{1, 1}, "no refresh: 1 + 1");
    // Never slower than the game: the pair fits in the period with 3 % spare,
    // or is the least x2 and the lock need.
    for (std::uint32_t refresh : {60U, 90U, 120U}) {
        for (std::uint64_t period = 8'000; period <= 100'000; period += 250) {
            for (std::uint32_t lock : {0U, 20U, 30U, 40U, 60U}) {
                const Pace pace = policy::x2_pace(period * us, refresh, lock);
                const std::uint64_t refreshes = period * us * refresh / 1'000'000ULL;
                std::uint32_t least = 2;
                if (lock != 0 && lock < refresh) {
                    least = std::max(least, (refresh + lock - 1U) / lock);
                }
                const std::uint32_t pair = pace.generated + pace.real;
                require(pace.generated >= 1 && pace.generated <= 4 && pace.real >= 1 && pace.real <= 4,
                    "intervals within 1-4");
                require(pair >= std::min(least, 8U), "the pair keeps the lock");
                require(pair == least || std::uint64_t{pair} * 1030ULL <= refreshes, "the pair never slows the game");
            }
        }
    }
}

// A game that could do 30 again, held at 50 ms a frame by a pair of 2 + 1,
// with a late frame now and then: the display's hold is not its own time.
void test_pace_after_a_slow_moment() {
    policy::Pacing whole;
    policy::Pacing own;
    std::uint64_t at = 1'000'000ULL;
    for (int frame = 0; frame < 120; ++frame) {
        const std::uint64_t held = 24'000'000ULL;
        at += frame % 8 == 7 ? 66'667'000ULL : 50'000'000ULL;
        static_cast<void>(whole.on_real(at));
        static_cast<void>(own.on_real(at, held));
    }
    require(policy::x2_pace(static_cast<std::uint64_t>(whole.average_ns()), 60, 0) == policy::X2Pace{2, 1},
        "the whole period keeps the pace that made it");
    require(policy::x2_pace(static_cast<std::uint64_t>(own.average_ns()), 60, 0) == policy::X2Pace{1, 1},
        "the game's own time gives the pace back");
    policy::Pacing none;
    static_cast<void>(none.on_real(1'000'000ULL));
    static_cast<void>(none.on_real(2'000'000ULL, 5'000'000ULL));
    require(none.average_ns() == 0.0, "held longer than the gap: nothing left, not a huge time");
}

void test_start_hold() {
    using lsfg::policy::StartHold;
    constexpr std::uint64_t ms = 1'000'000ULL;
    // x2 at 120 Hz: a pair stays 16.67 ms. At 60 Hz, 33.3.
    constexpr std::uint64_t fast = 16'666'667ULL;
    constexpr std::uint64_t slow = 33'333'333ULL;
    const auto run = [](StartHold& hold, const std::uint64_t needed, const std::uint64_t room, const std::uint32_t frames) {
        for (std::uint32_t index = 0; index < frames; ++index) {
            hold.frame(needed, room);
        }
    };
    StartHold hold;
    require(!hold.holding(), "a game starts at once until its frames showed the time to spare");
    run(hold, 12U * ms, fast, StartHold::run_to_hold - 1U);
    require(!hold.holding(), "not held before the whole run");
    hold.frame(12U * ms, fast);
    require(hold.holding(), "held after a run with time to spare");
    run(hold, 13U * ms + ms / 2U, fast, 1000);
    require(hold.holding(), "held on while the pair is still in time");
    hold.frame(14U * ms, fast);
    require(!hold.holding(), "let go at the first frame short of time");
    // One frame too long in a run starts it again.
    run(hold, 12U * ms, fast, StartHold::run_to_hold - 1U);
    hold.frame(13U * ms, fast);
    run(hold, 12U * ms, fast, StartHold::run_to_hold - 1U);
    require(!hold.holding(), "the run is of frames in a row");
    hold.frame(12U * ms, fast);
    require(hold.holding(), "and holds at its end");
    // Splatoon 2's heavy scene: never.
    hold.reset();
    require(!hold.holding(), "reset lets go");
    run(hold, 18U * ms, fast, 10'000);
    require(!hold.holding(), "a frame longer than its pair is never held");
    // The same scene at 60 Hz has 15 ms to spare: held, as with a window of
    // the game's own.
    run(hold, 18U * ms, slow, StartHold::run_to_hold);
    require(hold.holding(), "held at 60 Hz");
    hold.frame(40U * ms, slow);
    require(!hold.holding(), "a stall lets go");
    hold.frame(1U, 0);
    require(!hold.holding(), "no room is no time to spare");
    // Behind (opt_early_start), by the frames' average.
    hold.reset();
    require(!hold.behind(), "not behind before a frame says so");
    run(hold, 14U * ms + ms / 2U, fast, 1000);
    require(!hold.behind() && !hold.holding(), "a frame that just fits is neither behind nor held");
    hold.frame(19U * ms, fast);
    require(!hold.behind(), "one long frame is not behind");
    // Super Mario Odyssey docked: 4.5 ms of its own, 11.7 of its GPU's, 3.5 of the generator's.
    run(hold, 19U * ms + 7U * ms / 10U, fast, 8);
    require(hold.behind(), "behind once its frames do not fit");
    run(hold, 14U * ms, fast, 1000);
    require(hold.behind(), "and still while they fit with little to spare");
    run(hold, 13U * ms + ms / 2U, fast, 60);
    require(!hold.behind(), "not behind once they fit as a held start asks");
    run(hold, 12U * ms, fast, StartHold::run_to_hold);
    require(hold.holding() && !hold.behind(), "held after a run with time to spare, behind no more");
    run(hold, 19U * ms, fast, 8);
    require(!hold.holding() && hold.behind(), "a heavier scene: let go, and behind");
    run(hold, 19U * ms, slow, 60);
    require(!hold.behind(), "the same frames at 60 Hz fit");
    hold.frame(19U * ms, fast);
    hold.reset();
    require(!hold.behind(), "reset is not behind");
}

void test_cache_directories() {
    const auto dirs = policy::cache_directories(true);
    require(dirs[0] == "sdmc:/config/lsfg/Cache/Deko3D/Performance", "the shared cache comes first");
    require(dirs[1] == "sdmc:/switch/leaven_nx/Cache/Performance", "then leaven_nx's own");
    require(policy::cache_directories(false)[0].ends_with("/Quality"), "quality has its own folder");
}

void test_protocol_v3() {
    lsfg::protocol::ControlBlock control{};
    lsfg::protocol::initialize(control);
    {
        // A block-linear image: every byte in a place of its own, inside it.
        namespace bl = lsfg::block_linear;
        for (const std::uint32_t gobs : {1U, 2U, 4U, 8U, 16U}) {
            constexpr std::uint32_t row_bytes = 200;
            constexpr std::uint32_t rows = 150;
            std::vector<bool> taken(bl::size(row_bytes, rows, gobs));
            bool apart = true;
            for (std::uint32_t y = 0; y < rows; ++y) {
                for (std::uint32_t x = 0; x < row_bytes; ++x) {
                    const std::size_t at = bl::offset(x, y, row_bytes, gobs);
                    apart = apart && at < taken.size() && !taken[at];
                    if (at < taken.size()) {
                        taken[at] = true;
                    }
                }
            }
            require(apart, "block-linear bytes do not overlap");
        }
        // The blocks under an image: deko3d's own rule, and the ones that
        // waste the fewest rows, never more than those.
        require(bl::usual_gobs(8) == 1 && bl::usual_gobs(23) == 4 && bl::usual_gobs(80) == 8 && bl::usual_gobs(540) == 16,
            "the usual blocks");
        require(bl::tightest_gobs(540) == 4 && bl::tightest_gobs(720) == 4 && bl::tightest_gobs(1080) == 8
                && bl::tightest_gobs(512) == 16 && bl::tightest_gobs(640) == 16,
            "the tightest blocks");
        bool tight = true;
        for (std::uint32_t rows = 1; rows <= 1200; ++rows) {
            const std::uint32_t gobs = bl::tightest_gobs(rows);
            tight = tight && gobs <= bl::usual_gobs(rows) && bl::size(256, rows, gobs) <= bl::size(256, rows, bl::usual_gobs(rows));
        }
        require(tight, "never more memory than the usual ones");
        require(bl::offset(16, 0, 256, 16) == 32 && bl::offset(0, 1, 256, 16) == 16 && bl::offset(0, 2, 256, 16) == 64
                && bl::offset(32, 0, 256, 16) == 256 && bl::offset(0, 8, 256, 16) == 512
                && bl::offset(64, 0, 256, 16) == 8192 && bl::offset(0, 128, 256, 16) == 32768,
            "block-linear places as the Tegra X1 has them");
        require(bl::size(960 * 4, 540, 16) == 2457600, "a 960x540 image with blocks of 16 GOBs");
    }
    require(lsfg::protocol::abi_version == 10, "protocol bumped to 10");
    const auto second = lsfg::protocol::unpack_second(lsfg::protocol::pack_second({30, 29, 2, 50, 68}));
    require(second.reals == 30 && second.generated == 29 && second.late == 2 && second.longest_ms == 50
            && second.delay_ms == 68, "a second's word gives back what went in");
    const auto most = lsfg::protocol::unpack_second(lsfg::protocol::pack_second({900, 900, 900, 900, 900}));
    require(most.reals == 63 && most.generated == 63 && most.late == 31 && most.longest_ms == 254
            && most.delay_ms == 255, "a value too large stays in its own bits");
    require(lsfg::succeeded(lsfg::protocol::validate(control)), "defaults are valid");
    require(control.optimizations == lsfg::protocol::default_optimizations, "renut's optimisations on by default");
    require((control.optimizations & lsfg::protocol::opt_skip_unshown) == 0, "643-648 off until measured");
    require((control.optimizations & lsfg::protocol::opt_one_frame) == 0, "one frame at a time is off by default");
    require((control.optimizations & lsfg::protocol::opt_scale_once) != 0, "the frame scaled once is on by default");
    require((control.optimizations & lsfg::protocol::opt_few_copies) != 0, "fewer copies are on by default");
    require((control.optimizations & lsfg::protocol::opt_two_frames) == 0, "room for two frames is off by default");
    require((control.optimizations & lsfg::protocol::opt_early_start) == 0, "the next frame early is off by default");
    require((control.optimizations & lsfg::protocol::opt_start_at_once) == 0, "generate at once is off by default");
    require((control.optimizations & lsfg::protocol::opt_light) != 0, "the light form is on by default");
    require((control.optimizations & lsfg::protocol::opt_recorded) != 0, "recorded lists are on by default");
    require(control.upscale_docked.mode == lsfg::protocol::UpscaleMode::off
            && control.upscale_handheld.mode == lsfg::protocol::UpscaleMode::off,
        "the upscaler is off by default, docked and handheld");
    require(control.upscale_docked.smooth_edges == 0 && control.upscale_handheld.smooth_edges == 0,
        "smooth edges are off by default");
    require(control.antialiasing == lsfg::protocol::Antialiasing::off, "antialiasing is off by default");
    require(control.flow_denominator == 4 && control.height_docked == 0 && control.height_handheld == 0
            && control.max_height == 720,
        "renut's flow 1/4, and the default heights");

    control.mode = GenerationMode::automatic;
    require(lsfg::succeeded(lsfg::protocol::validate(control)), "Auto is valid");
    control.mode = static_cast<GenerationMode>(6);
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "an unknown mode is refused");

    lsfg::protocol::initialize(control);
    control.antialiasing = lsfg::protocol::Antialiasing::smaa;
    require(lsfg::succeeded(lsfg::protocol::validate(control)), "SMAA is valid");
    control.antialiasing = static_cast<lsfg::protocol::Antialiasing>(3);
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "an unknown antialiasing is refused");
    lsfg::protocol::initialize(control);
    control.flow_denominator = 3;
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "flow 1/3 is refused");
    lsfg::protocol::initialize(control);
    control.height_docked = 100;
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "a 100-line generator is refused");
    lsfg::protocol::initialize(control);
    control.optimizations |= 1U << 30U;
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "an unknown optimisation bit is refused");
    lsfg::protocol::initialize(control);
    control.upscale_docked.sharpness_milli = 1001;
    require(!lsfg::succeeded(lsfg::protocol::validate(control)), "sharpness above 1 is refused");

    require(lsfg::protocol::mode_name(GenerationMode::x4_base30) == "x4 @30", "mode names");
}

// The memory taken while the game runs (reserve_when = running).
void test_mapped_chunk() {
    constexpr std::size_t mib = 1U << 20U;
    constexpr std::size_t kib = 1U << 10U;
    using lsfg::policy::mapped_chunk;
    require(mapped_chunk(19 * mib + 400 * kib, 32 * mib, 0, 1080 * mib, 16 * mib) == 20 * mib, "whole large pages");
    require(mapped_chunk(100, 32 * mib, 0, 1080 * mib, 16 * mib) == 2 * mib, "never less than one of them");
    require(mapped_chunk(4 * mib, 32 * mib, 0, 1080 * mib, 16 * mib) == 4 * mib, "no more than whole ones");
    require(mapped_chunk(0, 32 * mib, 0, 1080 * mib, 16 * mib) == 0, "nothing asked, nothing taken");
    require(mapped_chunk(3 * mib, 0, 0, 1080 * mib, 16 * mib) == 0, "nothing without the profile's word");
    // The profile's amount.
    require(mapped_chunk(12 * mib, 32 * mib, 20 * mib, 1080 * mib, 16 * mib) == 12 * mib, "up to the amount");
    require(mapped_chunk(12 * mib + 1, 32 * mib, 20 * mib, 1080 * mib, 16 * mib) == 0, "not a byte over it");
    require(mapped_chunk(11 * mib + 1, 31 * mib + 128 * kib, 20 * mib, 1080 * mib, 16 * mib) == 11 * mib + 64 * kib,
        "exactly what is needed when whole pages go over it");
    require(mapped_chunk(2 * mib, 32 * mib, 34 * mib, 1080 * mib, 16 * mib) == 0, "nothing past it");
    // What the game keeps.
    require(mapped_chunk(4 * mib, 32 * mib, 0, 20 * mib, 16 * mib) == 4 * mib, "down to what the game keeps");
    require(mapped_chunk(4 * mib + 1, 32 * mib, 0, 20 * mib, 16 * mib) == 0, "none of it");
    require(mapped_chunk(3 * mib, 32 * mib, 0, 19 * mib + 64 * kib, 16 * mib) == 3 * mib, "exactly, near it");
    require(mapped_chunk(2 * mib, 32 * mib, 0, 10 * mib, 16 * mib) == 0, "a game with less than that gives nothing");
    // Every size: enough, within both limits, and a multiple of a region's 64 KiB.
    for (std::size_t needed = 1; needed < 40 * mib; needed += 777'777) {
        for (const std::size_t left : {0 * mib, 17 * mib, 30 * mib, 47 * mib + 5000, 1080 * mib}) {
            for (const std::size_t taken : {0 * mib, 5 * mib + 64 * kib, 31 * mib}) {
                const std::size_t got = mapped_chunk(needed, 32 * mib, taken, left, 16 * mib);
                require(got == 0
                        || (got >= needed && got % (64 * kib) == 0 && taken + got <= 32 * mib && got + 16 * mib <= left),
                    "enough and within the limits");
                const std::size_t exact = (needed + 64 * kib - 1) / (64 * kib) * (64 * kib);
                require(got != 0 || taken + exact > 32 * mib || exact + 16 * mib > left, "refused only for want of room");
            }
        }
    }
}

// A game that started with generation off: only its window is watched.
void test_hooked_when_off() {
    using lsfg::policy::hooked_when_off;
    for (const char* const watched : {"nvnDeviceInitialize", "nvnTextureInitialize", "nvnWindowBuilderSetTextures",
             "nvnWindowInitialize", "nvnWindowSetCrop", "nvnQueuePresentTexture"}) {
        require(hooked_when_off(watched), "the overlay is still told about the window");
    }
    // Everything a game waits in, or that shares the queue's lock with it.
    for (const char* const own : {"nvnQueueFinish", "nvnQueueSubmitCommands", "nvnQueueFenceSync", "nvnQueueFlush",
             "nvnSyncWait", "nvnWindowAcquireTexture", "nvnWindowFinalize", "nvnWindowSetPresentInterval",
             "nvnWindowSetNumActiveTextures"}) {
        require(!hooked_when_off(own), "the game's own waits stay its own");
    }
    require(!hooked_when_off("") && !hooked_when_off("nvnQueuePresentTextur")
            && !hooked_when_off("nvnQueuePresentTexture2"), "whole names only");
}

// The heights the memory bar goes down through.
void test_lower_height() {
    using policy::lower_height;
    std::uint32_t lines = 1080;
    std::uint32_t steps = 0;
    while (const std::uint32_t next = lower_height(lines)) {
        require(next < lines && next >= 360, "each one lower, none under 360");
        lines = next;
        ++steps;
    }
    require(lines == 360 && steps == 11, "down to 360");
    require(lower_height(720) == 648 && lower_height(700) == 648, "from any height, the next one down");
    require(lower_height(648) == 640 && lower_height(600) == 540, "640 lines, whole tiles, among them");
    require(lower_height(512) == 480 && lower_height(432) == 360 && lower_height(360) == 0, "never under 360");
}

// How long a game that waits for its texture is kept with the light form.
void test_light_hold() {
    using policy::light_hold_ns;
    require(light_hold_ns(0.0F) == 0 && light_hold_ns(-1.0F) == 0, "none without a measure");
    require(light_hold_ns(1500.0F) == 1'875'000, "what the form saves and a little more");
    require(light_hold_ns(9000.0F) == 4'000'000, "never over 4 ms");
}

// The overlay's notice that the generator starts.
void test_start_notice() {
    policy::StartNotice notice;
    require(!notice.look(false, 1), "nothing while it does not generate");
    require(notice.look(true, 1), "told when it starts");
    for (int i = 0; i < 100; ++i) {
        require(!notice.look(true, 1), "told once");
    }
    require(!notice.look(false, 1) && !notice.look(true, 1), "a moment without is no new start");
    require(notice.look(true, 2), "told again with something else");
    for (std::uint32_t i = 0; i < policy::StartNotice::stopped_looks; ++i) {
        require(!notice.look(false, 2), "stopped");
    }
    require(notice.look(true, 2) && !notice.look(true, 2), "told again after a stop");
}

void test_sends_first() {
    using lsfg::policy::SendsFirst;
    SendsFirst game;
    const auto frame = [&game](const std::uint32_t before, const std::uint32_t after) {
        for (std::uint32_t i = 0; i < before; ++i) {
            game.sent(false);
        }
        for (std::uint32_t i = 0; i < after; ++i) {
            game.sent(true);
        }
        game.presented();
    };
    // Sonic Frontiers: 22 lists, its acquire, the last one.
    for (std::uint32_t i = 0; i + 1U < SendsFirst::run_to_take; ++i) {
        frame(22, 1);
        require(!game.taken(), "not from a few frames");
    }
    frame(22, 1);
    require(game.taken(), "after a run of them");
    frame(0, 0);
    require(!game.taken(), "not a frame that sent nothing");
    for (std::uint32_t i = 0; i < 4U * SendsFirst::run_to_take; ++i) {
        frame(22, 1);
    }
    frame(3, 3);
    require(!game.taken(), "let go at the first that is not one");
    // The others: the texture first, a stray list ahead of it now and then.
    for (std::uint32_t i = 0; i < 100U; ++i) {
        frame(i % 9U == 0U ? 1U : 0U, 5);
        require(!game.taken(), "never a game that acquires first");
    }
    for (std::uint32_t i = 0; i < SendsFirst::run_to_take; ++i) {
        frame(2, 1);
    }
    require(game.taken(), "again");
    game.reset();
    require(!game.taken(), "reset");
}

// A game that closes as it opens with the plugin: its starts one after
// another, as the plugin, the game and the console write them.
void test_start_guard() {
    namespace guard = lsfg::start_guard;
    constexpr std::uint64_t title = 0x0100B9C0148D0000ULL;
    std::string file;
    std::uint64_t newest = 0;  // the card's crash reports
    unsigned looked = 0;
    // True when the game starts with the plugin. word: how far it gets.
    const auto start = [&](const std::uint32_t profile, const std::string_view words, const std::uint64_t crash = 0) {
        const guard::Record before = guard::parse(file);
        std::optional<std::uint64_t> seen;
        if (!guard::stays_out(before, profile) && guard::wants_reports(before, profile)) {
            seen = newest;
            ++looked;
        }
        const guard::Record now = guard::next(before, profile, seen);
        if (!guard::stays_out(before, profile)) {
            std::array<char, 128> line{};
            file.assign(line.data(), guard::write(now, line));
        }
        if (now.kept == guard::Kept::no) {
            file += words;
            newest = crash != 0 ? crash : newest;
        }
        return now.kept == guard::Kept::no;
    };
    const std::string well = std::string(guard::picture_word) + std::string(guard::lived_word);
    const auto left = [&] { return guard::parse(file).kept; };

    newest = 500;  // from before the plugin
    require(start(1, well), "the first start");
    require(looked == 1, "the reports are looked at once");
    require(start(1, well, 600), "it ran well");
    require(looked == 1, "and not looked at after a good start");
    // It crashed after an hour the last time, and now it is closed at once.
    require(start(1, ""), "a good one before");
    require(start(1, well), "the old report is not of this start");
    require(start(1, well), "on");

    // Another profile: it crashes as it opens.
    require(start(2, "", 700), "a new profile is tried");
    require(!start(2, well), "kept out after the crash");
    require(left() == guard::Kept::crashed, "says why");
    const unsigned before = looked;
    require(!start(2, well), "and until something changes");
    require(looked == before, "without looking at the reports again");
    require(start(3, well), "another profile is tried");
    file.clear();
    require(start(3, guard::picture_word, 800), "asked for again");
    require(!start(3, well), "a crash within the first minute");

    // A game that never shows a picture and has to be closed.
    file.clear();
    require(start(4, ""), "first");
    require(start(4, ""), "once can be the player");
    require(!start(4, ""), "twice is not");
    require(left() == guard::Kept::never_showed, "says why");
    file.clear();
    require(start(4, ""), "closed by the player");
    require(start(4, guard::picture_word), "it showed one");
    require(start(4, guard::picture_word), "closed soon");
    require(start(4, guard::picture_word), "again");
    require(start(4, ""), "and with no picture once");
    require(start(4, well), "once more");

    // What the console calls them, and what is not one.
    require(guard::report_of("01798346170_0100b9c0148d0000.log", title) == 1798346170ULL, "its report");
    require(guard::report_of("01798346170_010040e0116b8000.log", title) == 0, "another game's");
    require(guard::report_of("dumps", title) == 0 && guard::report_of("", title) == 0
            && guard::report_of("0179_", title) == 0 && guard::report_of("0179", title) == 0
            && guard::report_of("0179_0100b9c0148d00001.log", title) == 0, "not reports");

    // A file cut anywhere, or of something else, reads as what it has.
    guard::Record record{true, 0xFFFF'FFFFU, ~0ULL, true, 2, guard::Kept::never_showed, false, false};
    std::array<char, 128> line{};
    const std::size_t size = guard::write(record, line);
    require(size < line.size(), "the longest line fits");
    const std::string whole = std::string(line.data(), size) + well;
    const guard::Record read = guard::parse(whole);
    require(read.there && read.profile == record.profile && read.report == record.report && read.sure && read.unseen == 2
            && read.kept == record.kept && read.picture && read.lived, "reads what it wrote");
    for (std::size_t cut = 0; cut <= whole.size(); ++cut) {
        static_cast<void>(guard::parse(std::string_view{whole}.substr(0, cut)));
    }
    require(!guard::parse("").there && !guard::parse("\0\0=\xFF = profile").picture, "nonsense");
}

} // namespace

int main() {
    test_start_guard();
    test_lower_height();
    test_light_hold();
    test_start_notice();
    test_mapped_chunk();
    test_hooked_when_off();
    test_refresh();
    test_availability();
    test_auto();
    test_generator();
    test_pacing();
    test_x2_pace();
    test_pace_after_a_slow_moment();
    test_steady_pace();
    test_steady_release();
    test_start_hold();
    test_sends_first();
    test_cache_directories();
    test_protocol_v3();
    if (g_failures != 0) {
        std::printf("policy_tests: %d failures\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("policy_tests: OK\n");
    return EXIT_SUCCESS;
}
