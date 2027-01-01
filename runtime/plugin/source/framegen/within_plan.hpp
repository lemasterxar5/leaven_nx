// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The upscaler within one texture: the game's picture is in a part of it and
// the result takes the place of both. Nothing of the window's size is copied;
// what makes it right is the order.
//
// A pixel of the result comes from rows of the picture that are above it, and
// the further down the further above. So the result is written from its end
// up, in steps: each one over rows that neither it nor the ones after it read.
// Near the top, where a step's rows are its own source, the picture's rows go
// first into a strip of memory of their own (rows_apart rows, 1 MB at 1080p)
// and are read from there; what one of these steps wrote over and the next
// one needs is still there.
//
// A picture at the texture's bottom is the same the other way round: from the
// result's first row down.
//
// Only the order is worked out here, no deko3d, so that the PC tests run it
// against every row it says is read and written (tests/within_tests.cpp).
#pragma once

#include "mako_params.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen::within {

// What a step takes of the picture at a time: a strip of the walk (32 rows of
// the picture, counted from its end, shaders/upscale/walk.glsl) or, for the
// filters that go pixel by pixel, a row of groups (8 rows of the result).
inline constexpr std::int32_t strip = 32;
inline constexpr std::int32_t group = 8;
// "Smooth edges" goes over the walk's rows after it, in groups of 8 rows of
// the picture, four to a strip (shaders/upscale/edges.comp).
inline constexpr std::int32_t edge_rows = 8;
inline constexpr std::int32_t edges_per_strip = strip / edge_rows;

inline constexpr std::int32_t rows_apart = 128;
inline constexpr std::size_t most_steps = 24;
inline constexpr std::int32_t few = 3;

struct Ask {
    std::int32_t crop_y{};       // where the picture starts in the texture
    std::int32_t crop_height{};  // its rows
    std::int32_t height{};       // the result's, from the texture's first
    bool walk{true};
    bool edges{};
    friend bool operator==(const Ask&, const Ask&) = default;
};

struct Rows {
    std::int32_t from{};
    std::int32_t to{};  // the first one past them
    [[nodiscard]] constexpr std::int32_t count() const noexcept {
        return std::max(to - from, 0);
    }
};

// One step: rows of the picture into the memory apart, if it reads them there,
// then the units from first to last, then the edges' groups.
struct Step {
    std::int32_t first{};
    std::int32_t last{};
    std::int32_t edge_first{};
    std::int32_t edge_last{};
    bool apart{};
    // Of the memory apart, the row the picture's first one would be at (most
    // often before its start).
    std::int32_t origin{};
    Rows kept{};                 // there already, from the step before
    std::int32_t kept_origin{};  // as it had them
    Rows copied{};               // from the texture
};

struct Plan {
    std::array<Step, most_steps> steps{};
    std::size_t count{};
    std::int32_t units{};
    bool fits{};
};

// The rows read and written by a part of the work, each a little more than
// they are: a row written in a place read is a broken picture.
class Work {
public:
    explicit Work(const Ask& ask) noexcept
        : ask_{ask}, scale_{static_cast<double>(ask.height) / static_cast<double>(std::max(ask.crop_height, 1))} {}

    [[nodiscard]] std::int32_t units() const noexcept {
        return ask_.walk ? (ask_.crop_height + strip) / strip : (ask_.height + group - 1) / group;
    }
    // The picture's first row of a strip, the one before them all starting
    // above it.
    [[nodiscard]] std::int32_t row(const std::int32_t unit) const noexcept {
        return ask_.crop_height - strip * (units() - unit);
    }
    [[nodiscard]] std::int32_t edge_row(const std::int32_t part) const noexcept {
        return row(0) + edge_rows * part;
    }
    [[nodiscard]] Rows reads(const std::int32_t first, const std::int32_t last) const noexcept {
        if (ask_.walk) {
            return inside(row(first) - 3, row(last) + 4);
        }
        const auto at = [this](const double y) noexcept {
            return static_cast<std::int32_t>(std::floor((y + 0.5) / scale_ - 0.5));
        };
        return inside(at(group * first) - 3, at(group * last - 1) + 5);
    }
    [[nodiscard]] Rows writes(const std::int32_t first, const std::int32_t last) const noexcept {
        if (!ask_.walk) {
            return {std::min(group * first, ask_.height), std::min(group * last, ask_.height)};
        }
        return {first == 0 ? 0 : out(row(first) + 0.5) - 2, last == units() ? ask_.height : std::min(out(row(last) + 0.5) + 2, ask_.height)};
    }
    [[nodiscard]] Rows edge_reads(const std::int32_t first, const std::int32_t last) const noexcept {
        return inside(edge_row(first) - 6, edge_row(last) + 6);
    }
    [[nodiscard]] Rows edge_writes(const std::int32_t first, const std::int32_t last) const noexcept {
        return {first == 0 ? 0 : out(edge_row(first)) - 2,
            last == units() * edges_per_strip ? ask_.height : std::min(out(edge_row(last)) + 2, ask_.height)};
    }

private:
    [[nodiscard]] Rows inside(const std::int32_t from, const std::int32_t to) const noexcept {
        return {std::clamp(from, 0, ask_.crop_height), std::clamp(to, 0, ask_.crop_height)};
    }
    // The result's row at a height of the picture, rounded down.
    [[nodiscard]] std::int32_t out(const double at) const noexcept {
        return static_cast<std::int32_t>(std::floor(at * scale_ - 0.5));
    }

    Ask ask_;
    double scale_;
};

// Both of a step: what it reads and writes in all.
[[nodiscard]] inline Rows both(const Rows a, const Rows b) noexcept {
    return a.count() == 0 ? b : b.count() == 0 ? a : Rows{std::min(a.from, b.from), std::max(a.to, b.to)};
}

[[nodiscard]] inline Plan plan(const Ask& ask) noexcept {
    Plan made;
    if (ask.crop_y < 0 || ask.crop_height <= 0 || ask.height < ask.crop_height) {
        return made;
    }
    const Work work{ask};
    const std::int32_t units = work.units();
    made.units = units;
    // From the result's end up while the picture is above it, as when both
    // start at the texture's first row; from its start down when the picture
    // ends where the result does, or below.
    const bool up = ask.crop_y == 0;
    if (!up && ask.crop_y + ask.crop_height < ask.height) {
        return made;
    }
    std::int32_t first = 0;  // what is left
    std::int32_t last = units;
    std::int32_t edge_first = 0;
    std::int32_t edge_last = ask.edges ? units * edges_per_strip : 0;
    Rows held{};  // of the picture, in the memory apart
    std::int32_t held_origin = 0;
    while (first < last) {
        if (made.count == made.steps.size()) {
            return made;
        }
        Step best;
        Rows best_rows{};
        std::int32_t most = 0;  // of the units
        // Straight from the texture as many units as it may, unless the
        // memory apart takes far more: a copy more and the GPU drained far
        // fewer times.
        for (const bool apart : {false, true}) {
            const std::int32_t least = apart ? most * few : 0;
            for (std::int32_t size = 1; size <= last - first; ++size) {
                Step step;
                step.apart = apart;
                step.first = up ? last - size : first;
                step.last = up ? last : first + size;
                const bool ends = step.first == first && step.last == last;
                Rows reads = work.reads(step.first, step.last);
                Rows writes = work.writes(step.first, step.last);
                if (ask.edges) {
                    // The pixels of a group reach half a row above it: those
                    // of a strip's first one are the next step's to walk.
                    step.edge_first = up ? (ends ? 0 : step.first * edges_per_strip + 1) : edge_first;
                    step.edge_last = up || ends ? edge_last : step.last * edges_per_strip;
                    reads = both(reads, work.edge_reads(step.edge_first, step.edge_last));
                    writes = both(writes, work.edge_writes(step.edge_first, step.edge_last));
                }
                // What it may write over: nothing it reads there, and for the
                // steps after it nothing but what stays in the memory apart.
                const Rows over{writes.from - ask.crop_y, writes.to - ask.crop_y};
                if (!apart) {
                    if (up ? reads.to > over.from : over.to > reads.from) {
                        break;
                    }
                } else {
                    if (!ends) {
                        reads = up ? Rows{std::clamp(over.from, 0, reads.from), reads.to}
                                   : Rows{reads.from, std::clamp(over.to, reads.to, ask.crop_height)};
                    }
                    if (reads.count() > rows_apart) {
                        break;
                    }
                    step.origin = -reads.from;
                    step.kept = Rows{std::max(reads.from, held.from), std::min(reads.to, held.to)};
                    step.kept_origin = held_origin;
                    if (step.kept.count() == 0) {
                        step.kept = {};
                        step.copied = reads;
                    } else {
                        step.copied = up ? Rows{reads.from, step.kept.from} : Rows{step.kept.to, reads.to};
                    }
                }
                if (size > least) {
                    best = step;
                    best_rows = reads;
                    most = size;
                }
            }
        }
        if (most == 0) {
            return made;
        }
        made.steps[made.count++] = best;
        if (best.apart) {
            held = best_rows;
            held_origin = best.origin;
        } else {
            held = {};
        }
        if (up) {
            last = best.first;
            edge_last = best.edge_first;
        } else {
            first = best.last;
            edge_first = best.edge_last;
        }
    }
    made.fits = true;
    return made;
}

// The passes' parameters for a step, from the whole picture's. apart_width and
// apart_height: the image of the memory apart.
[[nodiscard]] inline mako::Params step_params(mako::Params params, const Plan& plan, const Step& step,
    const std::uint32_t apart_width, const std::uint32_t apart_height) noexcept {
    if (step.apart) {
        // The picture's columns from the image's first one.
        const std::array<std::int32_t, 2> origin{0, step.origin};
        const std::array<std::uint32_t, 2> size{apart_width, apart_height};
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const auto at = static_cast<float>(origin[axis]);
            params.src_origin[axis] = at;
            params.tex_inv[axis] = 1.0F / static_cast<float>(size[axis]);
            params.tap_lo[axis] = at + 0.5F;
            params.tap_hi[axis] = at + params.src_size[axis] - 0.5F;
            params.edge_lo[axis] = at - 0.5F;
            params.edge_hi[axis] = at + 2.5F;
            params.origin[axis] = origin[axis];
        }
    }
    params.out_origin[1] = group * step.first;
    params.groups[1] = plan.units - step.first;
    return params;
}
// "Smooth edges" of the same step, from those: its marks are read from the
// strip of its first group on.
[[nodiscard]] inline mako::Params edge_params(mako::Params params, const Plan& plan, const Step& step) noexcept {
    params.groups[1] = plan.units - step.edge_first / edges_per_strip;
    params.first_edge = step.edge_first % edges_per_strip;
    return params;
}

// The rows kept go to their new place in the same image: so many at a time
// that none is written over before it is read, those nearest to where they go
// first. Calls move(from, to, rows) in order.
template<typename Move>
void keep(const Step& step, Move&& move) {
    const std::int32_t from = step.kept.from + step.kept_origin;
    const std::int32_t to = step.kept.from + step.origin;
    const std::int32_t by = to - from;
    const std::int32_t rows = step.kept.count();
    if (by == 0 || rows == 0) {
        return;
    }
    const std::int32_t most = by > 0 ? by : -by;
    for (std::int32_t done = 0; done < rows;) {
        const std::int32_t now = std::min(most, rows - done);
        const std::int32_t at = by > 0 ? rows - done - now : done;
        move(from + at, to + at, now);
        done += now;
    }
}

} // namespace lsfg::plugin::framegen::within
