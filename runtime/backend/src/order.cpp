// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/backend/order.hpp>

#include <algorithm>

namespace lsfg::backend::order {

bool access_of(
    const graph::Graph& graph,
    const std::uint32_t dispatch,
    const std::uint32_t phase,
    Access& out) noexcept {
    if (dispatch >= graph.dispatches.size()) {
        return false;
    }
    const graph::DispatchEntry& entry = graph.dispatches[dispatch];
    if (entry.variant_count == 0) {
        return false;
    }
    const std::uint64_t variant
        = std::uint64_t{entry.variant_first} + (phase % entry.variant_count);
    if (variant >= graph.variants.size()) {
        return false;
    }
    const graph::VariantEntry& v = graph.variants[static_cast<std::size_t>(variant)];
    const std::uint64_t count = std::uint64_t{v.texture_count} + v.storage_count;
    if (std::uint64_t{v.binding_first} + count > graph.bindings.size()) {
        return false;
    }
    const std::uint32_t* const bindings = graph.bindings.data() + v.binding_first;
    for (std::uint64_t index = 0; index < count; ++index) {
        if (bindings[index] >= graph.images.size()) {
            return false;
        }
    }
    out.reads = bindings;
    out.read_count = v.texture_count;
    out.writes = bindings + v.texture_count;
    out.write_count = v.storage_count;
    return true;
}

namespace {

// Whether the dispatch is one of the stage's that run.
[[nodiscard]] bool in_stage(
    const graph::Graph& graph, const std::uint32_t dispatch, const int stage, const Skip* const skip) noexcept {
    return (stage == all_stages || graph.dispatches[dispatch].stage == static_cast<std::uint32_t>(stage))
        && (skip == nullptr || dispatch >= skip->size() || (*skip)[dispatch] == 0);
}

} // namespace

bool waves(const graph::Graph& graph, const std::uint32_t phase, std::vector<Step>& out, const int stage,
    const Skip* const skip) {
    out.clear();
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    if (count == 0) {
        return false;
    }

    constexpr std::int32_t none = -1;
    std::vector<std::int32_t> last_write(graph.images.size(), none);
    std::vector<std::int32_t> last_read(graph.images.size(), none);
    std::vector<std::int32_t> wave(count, 0);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        Access access;
        if (!access_of(graph, dispatch, phase, access)) {
            out.clear();
            return false;
        }
        if (!in_stage(graph, dispatch, stage, skip)) {
            continue;
        }
        std::int32_t w = 0;
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            w = std::max(w, last_write[access.reads[i]] + 1);
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            w = std::max(w, last_write[access.writes[i]] + 1);
            w = std::max(w, last_read[access.writes[i]] + 1);
        }
        wave[dispatch] = w;
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            last_read[access.reads[i]] = std::max(last_read[access.reads[i]], w);
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            last_write[access.writes[i]] = std::max(last_write[access.writes[i]], w);
        }
    }

    std::vector<std::uint32_t> sorted;
    sorted.reserve(count);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        if (in_stage(graph, dispatch, stage, skip)) {
            sorted.push_back(dispatch);
        }
    }
    std::stable_sort(sorted.begin(), sorted.end(), [&](const std::uint32_t a, const std::uint32_t b) {
        return wave[a] < wave[b];
    });
    const auto kept = static_cast<std::uint32_t>(sorted.size());
    if (kept == 0) {
        return false;
    }

    // The frame begins with the texture cache invalidated (deko3d does it at
    // each submission's start), so the first wave never needs it. After
    // that the cache holds lines only of images sampled since the last
    // invalidation: the chain's shaders never read a storage image (no
    // OpImageRead in any of its modules), and stores go to the L2. A line
    // goes stale only when an image is stored into after being sampled, and
    // only sampling such an image again needs the cache invalidated: 7
    // invalidations of 41 barriers, where invalidating before every wave
    // that samples an image stored into since was 41.
    std::vector<std::uint8_t> cached(graph.images.size(), 0);
    std::vector<std::uint8_t> stale(graph.images.size(), 0);
    out.reserve(kept);
    for (std::uint32_t at = 0; at < kept;) {
        std::uint32_t end = at;
        while (end < kept && wave[sorted[end]] == wave[sorted[at]]) {
            ++end;
        }
        bool invalidate = false;
        for (std::uint32_t i = at; i < end; ++i) {
            Access access;
            static_cast<void>(access_of(graph, sorted[i], phase, access));
            for (std::uint32_t r = 0; r < access.read_count; ++r) {
                invalidate = invalidate || stale[access.reads[r]] != 0;
            }
        }
        if (invalidate) {
            std::fill(cached.begin(), cached.end(), std::uint8_t{0});
            std::fill(stale.begin(), stale.end(), std::uint8_t{0});
        }
        for (std::uint32_t i = at; i < end; ++i) {
            Access access;
            static_cast<void>(access_of(graph, sorted[i], phase, access));
            for (std::uint32_t r = 0; r < access.read_count; ++r) {
                cached[access.reads[r]] = 1;
            }
        }
        for (std::uint32_t i = at; i < end; ++i) {
            Access access;
            static_cast<void>(access_of(graph, sorted[i], phase, access));
            for (std::uint32_t s = 0; s < access.write_count; ++s) {
                if (cached[access.writes[s]] != 0) {
                    stale[access.writes[s]] = 1;
                }
            }
            const bool opens = i == at && at != 0;
            out.push_back(Step{sorted[i], opens, opens && invalidate});
        }
        at = end;
    }
    return true;
}

void largest_first(const graph::Graph& graph, const graph::Extent output, std::vector<Step>& steps) {
    const graph::Extent flow = graph::flow_extent(graph.config, output);
    const auto work = [&](const std::uint32_t dispatch) {
        if (dispatch >= graph.dispatches.size()) {
            return std::uint64_t{0};
        }
        const graph::DispatchEntry& entry = graph.dispatches[dispatch];
        if (entry.grid_image >= graph.images.size()) {
            return std::uint64_t{0};
        }
        const graph::Extent grid = graph::evaluate(graph.images[entry.grid_image], output, flow);
        const std::uint32_t tile = 1U << entry.grid_shift;
        return std::uint64_t{(grid.width + tile - 1U) / tile} * ((grid.height + tile - 1U) / tile)
            * (std::uint64_t{tile} * tile);
    };
    for (std::size_t at = 0; at < steps.size();) {
        std::size_t end = at + 1U;
        while (end < steps.size() && !steps[end].wait) {
            ++end;
        }
        const bool wait = steps[at].wait;
        const bool invalidate = steps[at].invalidate;
        std::stable_sort(steps.begin() + static_cast<std::ptrdiff_t>(at), steps.begin() + static_cast<std::ptrdiff_t>(end),
            [&](const Step& a, const Step& b) { return work(a.dispatch) > work(b.dispatch); });
        // The barrier stays where the wave opens.
        for (std::size_t i = at; i < end; ++i) {
            steps[i].wait = i == at && wait;
            steps[i].invalidate = i == at && invalidate;
        }
        at = end;
    }
}

bool graph_order(const graph::Graph& graph, const std::uint32_t phase, std::vector<Step>& out,
    const Skip* const skip) {
    out.clear();
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    if (count == 0) {
        return false;
    }

    constexpr std::uint8_t read = 1;
    constexpr std::uint8_t written = 2;
    std::vector<std::uint8_t> hazards(graph.images.size(), 0);
    out.reserve(count);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        Access access;
        if (!access_of(graph, dispatch, phase, access)) {
            out.clear();
            return false;
        }
        if (!in_stage(graph, dispatch, all_stages, skip)) {
            continue;
        }
        bool wait = false;
        bool invalidate = false;
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            if ((hazards[access.reads[i]] & written) != 0) {
                wait = invalidate = true;
            }
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            if (hazards[access.writes[i]] != 0) {
                wait = true;
            }
        }
        if (wait) {
            std::fill(hazards.begin(), hazards.end(), std::uint8_t{0});
        }
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            hazards[access.reads[i]] |= read;
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            hazards[access.writes[i]] |= written;
        }
        out.push_back(Step{dispatch, wait, invalidate});
    }
    return true;
}

bool generate_tail(const graph::Graph& graph, const std::uint32_t phase, std::uint32_t& first) noexcept {
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    const std::uint32_t generated = graph.config.generated_frames;
    const auto is_generated = [generated](const std::uint32_t image) noexcept {
        return image >= graph::history_image_count && image < graph::history_image_count + generated;
    };
    first = count;
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        Access access;
        if (!access_of(graph, dispatch, phase, access)) {
            return false;
        }
        for (std::uint32_t index = 0; index < access.read_count; ++index) {
            if (is_generated(access.reads[index])) {
                return false;
            }
        }
        bool stores = false;
        bool other = false;
        for (std::uint32_t index = 0; index < access.write_count; ++index) {
            (is_generated(access.writes[index]) ? stores : other) = true;
        }
        if (stores && other) {
            return false;
        }
        if (stores) {
            if (first == count) {
                first = dispatch;
            }
        } else if (first != count) {
            return false;
        }
    }
    return first != count;
}

std::uint32_t waits(const std::vector<Step>& steps) noexcept {
    std::uint32_t total = 0;
    for (const Step& step : steps) {
        total += step.wait ? 1U : 0U;
    }
    return total;
}

std::uint32_t invalidations(const std::vector<Step>& steps) noexcept {
    std::uint32_t total = 0;
    for (const Step& step : steps) {
        total += step.invalidate ? 1U : 0U;
    }
    return total;
}

bool same_result(
    const graph::Graph& graph,
    const std::uint32_t phase,
    const std::vector<Step>& steps,
    const bool check_cache,
    const int stage,
    const Skip* const skip) {
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    std::uint32_t wanted = 0;
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        wanted += in_stage(graph, dispatch, stage, skip) ? 1U : 0U;
    }
    if (steps.size() != wanted || wanted == 0) {
        return false;
    }

    // What the image held before this frame.
    constexpr std::uint32_t before = 0xFFFF'FFFFU;
    std::vector<std::uint32_t> writer(graph.images.size(), before);
    std::vector<std::vector<std::uint32_t>> want(count);
    for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
        Access access;
        if (!access_of(graph, dispatch, phase, access)) {
            return false;
        }
        if (!in_stage(graph, dispatch, stage, skip)) {
            continue;
        }
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            want[dispatch].push_back(writer[access.reads[i]]);
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            writer[access.writes[i]] = dispatch;
        }
    }
    const std::vector<std::uint32_t> want_final = writer;

    std::fill(writer.begin(), writer.end(), before);
    std::vector<std::uint8_t> seen(count, 0);
    std::vector<std::uint8_t> read_now(graph.images.size(), 0);
    std::vector<std::uint8_t> written_now(graph.images.size(), 0);
    // The texture cache: images sampled since the last invalidation, and
    // those of them stored into since (their lines stale).
    std::vector<std::uint8_t> cached(graph.images.size(), 0);
    std::vector<std::uint8_t> stale(graph.images.size(), 0);
    for (const Step& step : steps) {
        if (step.dispatch >= count || seen[step.dispatch] != 0 || !in_stage(graph, step.dispatch, stage, skip)) {
            return false;
        }
        seen[step.dispatch] = 1;
        if (step.wait) {
            std::fill(read_now.begin(), read_now.end(), std::uint8_t{0});
            std::fill(written_now.begin(), written_now.end(), std::uint8_t{0});
            if (step.invalidate) {
                std::fill(cached.begin(), cached.end(), std::uint8_t{0});
                std::fill(stale.begin(), stale.end(), std::uint8_t{0});
            }
        }
        Access access;
        if (!access_of(graph, step.dispatch, phase, access)) {
            return false;
        }
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            const std::uint32_t image = access.reads[i];
            if (written_now[image] != 0 || (check_cache && stale[image] != 0)) {
                return false;
            }
            if (writer[image] != want[step.dispatch][i]) {
                return false;
            }
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            const std::uint32_t image = access.writes[i];
            if (written_now[image] != 0 || read_now[image] != 0) {
                return false;
            }
        }
        for (std::uint32_t i = 0; i < access.read_count; ++i) {
            read_now[access.reads[i]] = 1;
            cached[access.reads[i]] = 1;
        }
        for (std::uint32_t i = 0; i < access.write_count; ++i) {
            written_now[access.writes[i]] = 1;
            if (cached[access.writes[i]] != 0) {
                stale[access.writes[i]] = 1;
            }
            writer[access.writes[i]] = step.dispatch;
        }
    }
    return writer == want_final;
}

bool prepass_alone_suffices(const graph::Graph& graph, const std::uint32_t cycle, const Skip* const skip) {
    const auto count = static_cast<std::uint32_t>(graph.dispatches.size());
    const std::size_t images = graph.images.size();
    if (count == 0 || cycle == 0) {
        return false;
    }
    constexpr std::uint32_t none = 0xFFFF'FFFFU;
    const auto later = [&](const std::uint32_t dispatch) {
        return dispatch != none && graph.dispatches[dispatch].stage != graph::prepass_stage;
    };
    // What one frame hands the next: sampled before stored into, at any phase.
    std::vector<std::uint8_t> carried(images, 0);
    for (std::uint32_t phase = 0; phase < cycle; ++phase) {
        std::vector<std::uint8_t> stored(images, 0);
        for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
            Access access;
            if (!access_of(graph, dispatch, phase, access)) {
                return false;
            }
            if (!in_stage(graph, dispatch, all_stages, skip)) {
                continue;
            }
            for (std::uint32_t i = 0; i < access.read_count; ++i) {
                if (stored[access.reads[i]] == 0) {
                    carried[access.reads[i]] = 1;
                }
            }
            for (std::uint32_t i = 0; i < access.write_count; ++i) {
                stored[access.writes[i]] = 1;
            }
        }
    }
    for (std::uint32_t phase = 0; phase < cycle; ++phase) {
        std::vector<std::uint32_t> writer(images, none);
        for (std::uint32_t dispatch = 0; dispatch < count; ++dispatch) {
            Access access;
            static_cast<void>(access_of(graph, dispatch, phase, access));
            if (!in_stage(graph, dispatch, all_stages, skip)) {
                continue;
            }
            if (graph.dispatches[dispatch].stage == graph::prepass_stage) {
                for (std::uint32_t i = 0; i < access.read_count; ++i) {
                    if (later(writer[access.reads[i]])) {
                        return false;
                    }
                }
            }
            for (std::uint32_t i = 0; i < access.write_count; ++i) {
                writer[access.writes[i]] = dispatch;
            }
        }
        for (std::size_t image = 0; image < images; ++image) {
            if (carried[image] != 0 && later(writer[image])) {
                return false;
            }
        }
    }
    return true;
}

bool build_prepass(const graph::Graph& graph, const std::uint32_t cycle, std::vector<std::vector<Step>>& out,
    const Skip* const skip) {
    out.clear();
    if (!prepass_alone_suffices(graph, cycle, skip)) {
        return false;
    }
    out.assign(cycle, {});
    for (std::uint32_t phase = 0; phase < cycle; ++phase) {
        if (!waves(graph, phase, out[phase], graph::prepass_stage, skip)
            || !same_result(graph, phase, out[phase], true, graph::prepass_stage, skip)) {
            out.clear();
            return false;
        }
    }
    return true;
}

bool build_checked(
    const graph::Graph& graph,
    const std::uint32_t cycle,
    std::vector<std::vector<Step>>& out,
    std::uint32_t* const graph_waits,
    std::uint32_t* const wave_waits,
    const Skip* const skip) {
    out.assign(cycle, {});
    std::uint32_t most_graph = 0;
    std::uint32_t most_waves = 0;
    for (std::uint32_t phase = 0; phase < cycle; ++phase) {
        std::vector<Step> plain;
        if (!waves(graph, phase, out[phase], all_stages, skip)
            || !same_result(graph, phase, out[phase], true, all_stages, skip)
            || !graph_order(graph, phase, plain, skip)
            || waits(out[phase]) > waits(plain)) {
            out.clear();
            return false;
        }
        most_graph = std::max(most_graph, waits(plain));
        most_waves = std::max(most_waves, waits(out[phase]));
    }
    if (graph_waits != nullptr) {
        *graph_waits = most_graph;
    }
    if (wave_waits != nullptr) {
        *wave_waits = most_waves;
    }
    return cycle != 0;
}

} // namespace lsfg::backend::order
