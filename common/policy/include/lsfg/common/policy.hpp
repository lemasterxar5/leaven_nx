// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Decisions the runtime takes every frame that need no GPU, so the host tests
// cover them: which generation modes the console's mode allows, what Auto
// picks, the output refresh, the generator's size and the presenter's pacing.

#include <lsfg/common/protocol.hpp>

#include <array>
#include <cstddef>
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

// The plugin's one mode, x2, at whatever refresh the display is set to: base
// 60 where the display shows its 120, base 30 anywhere else. Never fit(),
// which between 90 and 119 Hz gives x3 (what it is for: the best mode of all):
// a display set to 110 asked for two generated frames nobody had chosen, more
// than the bridge has outputs, and generation ended (Tears of the Kingdom).
[[nodiscard]] constexpr GenerationMode x2_for(const bool docked, const std::uint32_t refresh_hz) noexcept {
    return docked && refresh_hz >= 120 ? GenerationMode::x2_base60 : GenerationMode::x2_base30;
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
// (360-1080), else max_height; always within 360-1080, and no less than the
// chain can run at: it halves the flow's image seven times, so below 128
// lines of flow (512 at 1/4) an image comes out empty.
[[nodiscard]] std::uint32_t generator_max_height(
    bool docked,
    std::uint32_t height_docked,
    std::uint32_t height_handheld,
    std::uint32_t max_height,
    std::uint32_t flow_denominator = 1) noexcept;

// The generator works at the output up to max_height lines; above, at that
// height with an even width in proportion (docked 1080p: 1280x720).
[[nodiscard]] Extent generator_extent(Extent output, std::uint32_t max_height) noexcept;

// renut's pacing: an average of the real interval, each at most 100 ms, and a
// gap of 250 ms or more restarts history.
class Pacing {
public:
    // Returns true when the gap since the last real frame restarts history.
    // held_ns: of that gap, what the display held the game (0: count it all).
    bool on_real(std::uint64_t now_ns, std::uint64_t held_ns = 0) noexcept;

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

// x2's steady pace (ControlBlock::pace_as_ready 0). A pair went out as soon
// as it was ready and its real frame stayed until the next pair: whatever
// the runtime's own delay did that frame (the capture behind the game's GPU
// work, the generation, the game's next NVN call that sees it done) changed
// how long the real frame stayed, a refresh or more. Here the real frame is
// given the interval that keeps it until the next pair is due: the game's
// present, its period, and the delay nine pairs in ten stayed under. A pair
// ready before that waits in the window for its refresh; a later one shows
// when ready, as before. The window holds a present at least its interval
// and shows the next one at the first refresh after that and after its
// present: the presenter knows when its presents went out and the refresh,
// not the display's phase, so the model keeps the refreshes on one grid
// from the first present. The generated frame's timestamp follows from the
// refreshes each frame is planned to stay (timestamp()).
class SteadyPace {
public:
    static constexpr std::uint32_t delay_samples = 64;
    // From the present call to the frame shown at the earliest: the copy into
    // the window's texture and the present, on the game's queue.
    static constexpr std::uint64_t latch_ns = 1'000'000ULL;
    // A present this long after the last one's least end starts the grid again.
    static constexpr std::uint64_t pause_ns = 250'000'000ULL;
    static constexpr std::uint32_t most = 4;

    // Where a present made at at_ns goes on screen by the model: the last
    // present's least end when it is in time for it, else the grid's next
    // refresh after it (half a refresh on, the first time).
    [[nodiscard]] std::uint64_t start(std::uint64_t at_ns, std::uint64_t refresh_ns) const noexcept;

    // What a present shows: the generated frame of a pair, the real frame
    // right behind it, or a real frame without one.
    enum class Kind : std::uint8_t { generated, real_after, alone };
    // A present made at at_ns, at least interval refreshes, showing what the
    // game had at content_ns: the model moves on; returns where it starts.
    std::uint64_t presented(std::uint64_t at_ns, std::uint32_t interval, std::uint64_t refresh_ns,
        std::uint64_t content_ns, Kind kind) noexcept;
    // A present the model cannot follow (an interval not the runtime's).
    void lost() noexcept {
        anchored_ = false;
    }

    // From the game's present to its pair's: the last delay_samples.
    void note_delay(std::uint64_t delay_ns) noexcept;
    // What nine delays in ten stayed under, 0 before any.
    [[nodiscard]] std::uint64_t delay_quantile() const noexcept;

    // The real frame's interval: refreshes from where it starts to due,
    // rounded up, at least least (the pace's), at most most.
    [[nodiscard]] static std::uint32_t real_interval(
        std::uint64_t real_start_ns, std::uint64_t due_ns, std::uint64_t refresh_ns, std::uint32_t least) noexcept;
    // Whether the period leaves a quarter of a refresh past the pace's own
    // refreshes: at 60 real on 120 Hz (1 + 1) there is nothing to hold.
    [[nodiscard]] static bool has_room(
        std::uint64_t period_ns, std::uint32_t generated, std::uint32_t least, std::uint64_t refresh_ns) noexcept;
    // The generated frame's timestamp: where its middle on screen falls
    // between the middles of the real frames around it, the one before on
    // screen before_ns, the generated one generated refreshes and the real
    // one after real. 0.5 when both real frames stay as long, and with
    // before_ns 0; kept to 0.25-0.75.
    [[nodiscard]] static float timestamp(
        std::uint64_t before_ns, std::uint32_t generated, std::uint32_t real, std::uint64_t refresh_ns) noexcept;

    [[nodiscard]] bool anchored() const noexcept {
        return anchored_;
    }
    [[nodiscard]] std::uint64_t boundary() const noexcept {
        return boundary_ns_;
    }
    // Where the last real frame went on screen.
    [[nodiscard]] std::uint64_t real_start() const noexcept {
        return real_start_ns_;
    }

    // The steps on screen against the game's (each frame's middle on screen
    // from the one before, less their contents' distance), by the model:
    // their count and squares (us squared), and the pairs (or real frames
    // alone) in time for their refresh and late for it, since the last take.
    struct Steps {
        std::uint32_t count{};
        std::uint64_t squares{};
        std::uint32_t early{};
        std::uint32_t late{};
    };
    [[nodiscard]] Steps take_steps() noexcept;

    void reset() noexcept;

private:
    bool anchored_{};
    std::uint64_t boundary_ns_{};
    std::uint64_t real_start_ns_{};
    std::uint64_t last_start_ns_{};
    std::uint64_t last_content_ns_{};
    bool last_error_valid_{};
    std::int64_t last_error_ns_{};
    std::array<std::uint32_t, delay_samples> delays_us_{};
    std::uint32_t delay_count_{};
    std::uint32_t delay_next_{};
    Steps steps_{};
};

// x2 under 30 real fps with the window's queue holding the pairs
// (ControlBlock::low_latency). Under FPSLocker's lock (or with a game that
// has time to spare) a pair presented as soon as it was ready waited in the
// window up to five refreshes, and the game's present came back whenever a
// window texture fell free behind the frame's own work: a refresh sooner or
// later from one frame to the next. The game times its frames by its
// present, so its real frames moved unevenly (a 20 fps lock, docked: in two
// blocks of three, one real step half or one and a half times the next)
// while the screen kept a perfect 1 + 2 refreshes. Holding, the game's
// present comes back when the pair it presented goes on screen by
// SteadyPace's model: on the display's grid, the same refresh every frame,
// and the window holds that pair alone, so the game's next frame is shown
// two pairs after it starts instead of more than three.
//
// Holding starts after a run of pairs presented more than a refresh before
// their refresh. It stops when two of the last four pairs were presented
// less than half a refresh before it, or (with the frames in flight) their
// copies, queued on the game's queue ahead of its next frame's capture, were
// not done half a refresh before it. The game's present comes back at most
// an eighth of a pair later than one pair after the time before: the queue
// drains, and finishing frames starts, over some frames rather than in one
// long one.
//
// While holding, the frame may also be finished in its own present (its
// capture waited for, then its generation) when the frames before show that
// the time it takes leaves three quarters of a refresh: the game's next
// frame is then shown one pair after it starts. Finishing stops at once when
// two of the last four pairs were short of half a refresh, and is not tried
// again for finish_pause_pairs pairs.
class SteadyRelease {
public:
    static constexpr std::uint32_t run_to_hold = 16;
    static constexpr std::uint32_t run_to_finish = 16;
    static constexpr std::uint32_t finish_pause_pairs = 400;
    // Pairs further apart than this many refreshes (a pause): no hold.
    static constexpr std::uint32_t most_pair_refreshes = 8;
    // Besides the capture and the generation, finishing a frame in its own
    // present takes its presents and the waits around them.
    static constexpr std::uint64_t finish_spare_ns = 1'000'000ULL;

    // A pair's first present (its generated frame, or a real frame alone)
    // made at at_ns, shown from start_ns by the model.
    void presented(std::uint64_t at_ns, std::uint64_t start_ns, std::uint64_t refresh_ns) noexcept;
    // Holding with the frames in flight, after a pair was presented: when
    // the capture made in this present was seen done (0: not by seen_ns,
    // when the present came back), and the generation's time on the GPU.
    // The pair's copies went to the game's queue ahead of that capture.
    void note_capture(std::uint64_t done_ns, std::uint64_t seen_ns, std::uint64_t generation_ns) noexcept;
    // When the game's present comes back: the last pair's start, at most an
    // eighth of a pair later than a pair after the time before, and at most
    // two pairs from now_ns; 0 for now.
    [[nodiscard]] std::uint64_t release_at(std::uint64_t now_ns) const noexcept;
    // The game's present came back at at_ns.
    void released(std::uint64_t at_ns) noexcept {
        last_release_ns_ = at_ns;
    }
    void reset() noexcept;

    [[nodiscard]] bool holding() const noexcept {
        return holding_;
    }
    [[nodiscard]] bool finishing() const noexcept {
        return finishing_;
    }
    // How long before its refresh the last pair was presented.
    [[nodiscard]] std::uint64_t lead() const noexcept {
        return lead_ns_;
    }
    // What finishing the last frame in its own present would have left
    // before its refresh, by note_capture: negative when late.
    [[nodiscard]] std::int64_t finish_lead() const noexcept {
        return finish_lead_ns_;
    }
    [[nodiscard]] std::uint64_t start() const noexcept {
        return start_ns_;
    }
    // From the pair before's start to the last one's, 0 before two.
    [[nodiscard]] std::uint64_t period() const noexcept {
        return period_ns_;
    }

private:
    // A pair short of half a refresh: two in the last four stop finishing,
    // or else holding.
    void check_short() noexcept;

    bool holding_{};
    bool finishing_{};
    std::uint32_t run_{};
    std::uint32_t finish_run_{};
    std::uint32_t short_bits_{};
    std::uint32_t pause_{};
    std::uint64_t refresh_ns_{};
    std::uint64_t start_ns_{};
    std::uint64_t period_ns_{};
    std::uint64_t lead_ns_{};
    std::uint64_t last_release_ns_{};
    std::int64_t finish_lead_ns_{};
};

// A window shared with the game's own textures (window_textures = shared):
// when the game gets its texture back for its next frame, the last pair out
// already. At once, the frame has all the time the pairs ahead of it take on
// screen, and nothing of the display's holds it (Splatoon 2 docked at 120 Hz:
// held, 40 real frames with a quarter of the GPU idle). But a game with time
// to spare starts then a refresh sooner than it has to, its frame that much
// older on screen (17 ms at 60 Hz). Holding, it starts when the pair before
// goes on screen, as a game does that draws into its window's own textures:
// right only while a frame, from its start to its generated one, takes less
// than its pair's refreshes. Held after run_to_hold frames in a row with
// enter_ns to spare, let go at the first with less than leave_ns.
//
// And whether the game is behind: with everything in turn its pairs come
// late, and what helps is a frame started before the last one's pair is made
// (opt_early_start). By the average of its frames, from less than behind_ns to
// spare until leave_ns: in the PC model 1 frame in 100 is late with 0.9 ms to
// spare and none with 1.5, and one that fits would only be older on screen
// (8 to 11 ms). One long frame is no reason.
class StartHold {
public:
    static constexpr std::uint32_t run_to_hold = 240;
    static constexpr std::uint64_t enter_ns = 4'000'000ULL;
    // The pair's copies and presents, and the display's own time to take
    // them (a pair out 3 ms before its refresh was in time in Splatoon 2).
    static constexpr std::uint64_t leave_ns = 3'000'000ULL;
    static constexpr std::uint64_t behind_ns = 1'500'000ULL;

    // A frame's generated one was ready needed_ns after the game got its
    // texture, what the display held it for aside; its pair stays room_ns on
    // screen.
    void frame(std::uint64_t needed_ns, std::uint64_t room_ns) noexcept;

    [[nodiscard]] bool holding() const noexcept {
        return holding_;
    }
    [[nodiscard]] bool behind() const noexcept {
        return behind_;
    }
    void reset() noexcept;

private:
    bool holding_{};
    bool behind_{};
    std::uint32_t run_{};
    std::uint64_t average_ns_{};
};

// Whether a shared window's game sends most of a frame's commands before it
// asks for the texture it ends in (Sonic Frontiers: 22 lists in one go, its
// acquire, the last one and its present). The last pair's copies would then
// queue behind that whole frame, so the pair goes out ahead of it instead.
// After run_to_take such frames in a row, until one that is not.
class SendsFirst {
public:
    static constexpr std::uint32_t run_to_take = 8;

    // Commands sent on the queue the game presents on: before its acquire, or
    // after it.
    constexpr void sent(const bool acquired) noexcept {
        ++(acquired ? after_ : before_);
    }
    // The game presents what they drew.
    constexpr void presented() noexcept {
        run_ = before_ > after_ ? (run_ < run_to_take ? run_ + 1U : run_) : 0U;
        before_ = 0;
        after_ = 0;
    }
    [[nodiscard]] constexpr bool taken() const noexcept {
        return run_ >= run_to_take;
    }
    constexpr void reset() noexcept {
        *this = SendsFirst{};
    }

private:
    std::uint32_t before_{};
    std::uint32_t after_{};
    std::uint32_t run_{};
};

// A game that waits for its last frame drawn before it works on the next
// (opt_start_at_once): its CPU and the GPU take turns, and one slow at its own
// work leaves the GPU idle meanwhile. Without the option it goes on some 3 ms
// before the end (what the generation's turns leave of the drawing). Here only
// as much sooner as its frame lacks to fit in the display's time, and most_ns
// at most, under those 3: with 6 Sonic Colors wrote its vertices over the ones
// still being drawn. From the longest of the last frames' drawings, so that
// one longer than the others does not leave it much more.
class DrawnWait {
public:
    static constexpr std::uint64_t most_ns = 2'000'000ULL;
    static constexpr std::uint64_t margin_ns = 500'000ULL;
    static constexpr std::uint32_t frames = 16;

    // A frame's drawing: from the game's last commands for it to its end.
    constexpr void drawn(const std::uint64_t ns) noexcept {
        drawn_[next_] = ns;
        next_ = (next_ + 1U) % frames;
        seen_ = seen_ < frames ? seen_ + 1U : seen_;
    }
    // The game's own work: from the end of its wait to its last commands.
    constexpr void worked(const std::uint64_t ns) noexcept {
        worked_ns_ = worked_ns_ == 0 ? ns : (3U * worked_ns_ + ns) / 4U;
    }
    // When it may go on with the frame sent at sent_ns still being drawn;
    // 0: once it is drawn. target_ns: what the display gives each frame.
    [[nodiscard]] constexpr std::uint64_t release_at(
        const std::uint64_t sent_ns, const std::uint64_t target_ns) const noexcept {
        if (seen_ < frames || worked_ns_ == 0) {
            return 0;
        }
        std::uint64_t longest = 0;
        for (const std::uint64_t ns : drawn_) {
            longest = ns > longest ? ns : longest;
        }
        const std::uint64_t whole = worked_ns_ + longest + margin_ns;
        if (whole <= target_ns) {
            return 0;
        }
        const std::uint64_t sooner = whole - target_ns < most_ns ? whole - target_ns : most_ns;
        return longest > sooner ? sent_ns + longest - sooner : 0;
    }
    constexpr void reset() noexcept {
        *this = DrawnWait{};
    }

private:
    std::uint64_t drawn_[frames]{};
    std::uint64_t worked_ns_{};
    std::uint32_t next_{};
    std::uint32_t seen_{};
};

// The memory a profile lets the plugin take while the game runs (reserve_when
// = running): the next piece, for at least needed bytes. In whole 2 MiB, the
// kernel's own large pages, while the profile's amount (most, of which taken
// is out already) and what the process has left to map past what the game
// keeps have room for them; else what is needed, in the 64 KiB nn::os aligns
// its regions to; 0 when that does not fit either.
[[nodiscard]] constexpr std::size_t mapped_chunk(const std::size_t needed, const std::size_t most,
    const std::size_t taken, const std::size_t left, const std::size_t kept) noexcept {
    constexpr std::size_t large_page = 2U << 20U;
    constexpr std::size_t region = 64U << 10U;
    const std::size_t allowed = most > taken ? most - taken : 0U;
    const std::size_t spare = left > kept ? left - kept : 0U;
    const std::size_t room = allowed < spare ? allowed : spare;
    if (needed == 0 || needed > room) {
        return 0;
    }
    const std::size_t whole = (needed + large_page - 1U) / large_page * large_page;
    const std::size_t exact = (needed + region - 1U) / region * region;
    return whole <= room ? whole : exact <= room ? exact : 0U;
}

// The next height to try under lines when the memory bar (memory_mb) has no
// room for them, 0 when the generator is not made any smaller: 360 lines, 512
// with flow at a quarter (generator_max_height's own limits).
[[nodiscard]] constexpr std::uint32_t lower_height(
    const std::uint32_t lines, const std::uint32_t flow_denominator) noexcept {
    constexpr std::array<std::uint32_t, 11> heights{1080, 900, 810, 720, 648, 600, 540, 512, 480, 432, 360};
    const std::uint32_t least = flow_denominator >= 3U ? 512U : 360U;
    for (const std::uint32_t height : heights) {
        if (height < lines && height >= least) {
            return height;
        }
    }
    return 0;
}

// When the overlay says that generation started: once the runtime generates,
// and again only after a change (another start of the game, other memory or
// another size) or a real stop, not after each pause of a moment (a loading
// screen, the HOME menu's first frames).
class StartNotice {
public:
    // Looks in a row without generating, for a stop to be one.
    static constexpr std::uint32_t stopped_looks = 20;

    // One look at the runtime: whether it generates, and what it does it
    // with, as one number. True when it is to be told.
    [[nodiscard]] constexpr bool look(const bool generating, const std::uint64_t with) noexcept {
        if (!generating) {
            idle_ = idle_ < stopped_looks ? idle_ + 1U : idle_;
            return false;
        }
        const bool tell = !told_ || with != with_ || idle_ >= stopped_looks;
        told_ = true;
        with_ = with;
        idle_ = 0;
        return tell;
    }

private:
    bool told_{};
    std::uint64_t with_{};
    std::uint32_t idle_{};
};

// Whether the plugin keeps an NVN function hooked in a game that started with
// generation off, where nothing is built for the rest of the run: only those
// that tell the overlay about the game's window (its textures, its crop, its
// presents). The rest stay the game's own. The plugin's hooks on them share a
// lock with its copies, held while the GPU is waited for (nvnQueueFinish):
// with nothing to copy, all it could do was make one of the game's threads
// wait for another's.
[[nodiscard]] constexpr bool hooked_when_off(const std::string_view function) noexcept {
    constexpr std::array<std::string_view, 6> watched{
        "nvnDeviceInitialize",
        "nvnTextureInitialize",
        "nvnWindowBuilderSetTextures",
        "nvnWindowInitialize",
        "nvnWindowSetCrop",
        "nvnQueuePresentTexture",
    };
    for (const std::string_view name : watched) {
        if (name == function) {
            return true;
        }
    }
    return false;
}

// Where the shader cache is read from, in order: the folder every port and
// emulator shares (renut_lsfg_folder), then lsfg switch's own.
inline constexpr std::string_view shared_cache_root = "sdmc:/config/lsfg/Cache/Deko3D";
inline constexpr std::string_view own_cache_root = "sdmc:/switch/lsfg-switch/Cache";

[[nodiscard]] std::array<std::string, 2> cache_directories(bool performance);

} // namespace lsfg::policy
