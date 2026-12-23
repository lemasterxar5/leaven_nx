// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Port of renut's tools/tests/lsfg_order_test.cpp: the chain's dispatches in
// waves give every dispatch the texels the graph's own order gives it, for
// every phase of every chain the runtime can build (both networks, one to
// three generated frames, flow 1/1 to 1/4), and the check itself catches a
// broken order.

#include <lsfg/backend/order.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/image_graph.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace order = lsfg::backend::order;
namespace graph = lsfg::graph;

int g_failures = 0;

void fail(const std::string& what) {
    std::printf("FAIL: %s\n", what.c_str());
    ++g_failures;
}

void check_chain(const bool performance, const std::uint32_t generated, const std::uint32_t flow) {
    graph::Config config;
    config.performance = performance;
    config.generated_frames = generated;
    config.flow_denominator = flow;
    const std::string name = std::string(performance ? "performance" : "quality") + " x"
        + std::to_string(generated + 1) + " flow 1/" + std::to_string(flow);

    graph::Graph g;
    if (!lsfg::succeeded(graph::build(config, g))) {
        fail(name + ": no graph");
        return;
    }
    lsfg::backend::Schedule schedule;
    if (!lsfg::succeeded(lsfg::backend::schedule(g, schedule)) || schedule.cycle == 0) {
        fail(name + ": no schedule");
        return;
    }

    std::uint32_t waits_graph = 0;
    std::uint32_t waits_waves = 0;
    for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
        std::vector<order::Step> plain;
        std::vector<order::Step> waves;
        if (!order::graph_order(g, phase, plain) || !order::waves(g, phase, waves)) {
            fail(name + ": phase " + std::to_string(phase) + " not ordered");
            continue;
        }
        if (!order::same_result(g, phase, plain, false)) {
            fail(name + ": phase " + std::to_string(phase) + ": the graph's own order fails the check");
        }
        if (!order::same_result(g, phase, waves)) {
            fail(name + ": phase " + std::to_string(phase) + ": the waves differ from the graph's order");
        }
        if (order::waits(waves) > order::waits(plain)) {
            fail(name + ": phase " + std::to_string(phase) + ": more barriers than the graph's order");
        }
        if (waves.empty() || waves.front().wait) {
            fail(name + ": phase " + std::to_string(phase) + ": a barrier before the first dispatch");
        }
        waits_graph = std::max(waits_graph, order::waits(plain));
        waits_waves = std::max(waits_waves, order::waits(waves));
    }

    // renut_lsfg_skip_unshown: the prepass alone, for frames nobody sees,
    // leaves the next frames as the whole chain does, and its waves are its
    // own dispatches in their graph order's result.
    {
        std::vector<std::vector<order::Step>> prepass;
        if (!order::prepass_alone_suffices(g, schedule.cycle) || !order::build_prepass(g, schedule.cycle, prepass)
            || prepass.size() != schedule.cycle) {
            fail(name + ": no prepass-only order");
        } else {
            std::uint32_t stage0 = 0;
            for (const graph::DispatchEntry& entry : g.dispatches) {
                stage0 += entry.stage == graph::prepass_stage ? 1U : 0U;
            }
            for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
                std::vector<order::Step> full;
                static_cast<void>(order::waves(g, phase, full));
                if (prepass[phase].size() != stage0 || stage0 == g.dispatches.size()
                    || !order::same_result(g, phase, prepass[phase], true, graph::prepass_stage)
                    || order::waits(prepass[phase]) > order::waits(full) || prepass[phase].front().wait) {
                    fail(name + ": phase " + std::to_string(phase) + ": the prepass-only order is wrong");
                }
            }
        }
        // A prepass dispatch whose image the next frame samples, moved to a
        // later stage, must stop the prepass-only frames.
        graph::Graph moved = g;
        bool found = false;
        for (std::uint32_t dispatch = 0; dispatch < moved.dispatches.size() && !found; ++dispatch) {
            order::Access access;
            if (moved.dispatches[dispatch].stage != graph::prepass_stage
                || !order::access_of(moved, dispatch, 0, access)) {
                continue;
            }
            for (std::uint32_t i = 0; i < access.write_count && !found; ++i) {
                // Sampled by an earlier dispatch of the frame: from the last frame.
                for (std::uint32_t before = 0; before < dispatch && !found; ++before) {
                    order::Access other;
                    static_cast<void>(order::access_of(moved, before, 0, other));
                    for (std::uint32_t r = 0; r < other.read_count; ++r) {
                        found = found || other.reads[r] == access.writes[i];
                    }
                }
            }
            if (found) {
                moved.dispatches[dispatch].stage = 1;
            }
        }
        if (!found) {
            fail(name + ": no image handed to the next frame by the prepass");
        } else if (order::prepass_alone_suffices(moved, schedule.cycle)) {
            fail(name + ": a later stage writing what the next frame reads went unnoticed");
        }
    }

    std::vector<std::vector<order::Step>> checked;
    std::uint32_t built_graph = 0;
    std::uint32_t built_waves = 0;
    if (!order::build_checked(g, schedule.cycle, checked, &built_graph, &built_waves)
        || built_waves != waits_waves || built_graph != waits_graph) {
        fail(name + ": build_checked disagrees with the phases");
    }

    std::printf("%-26s %3zu dispatches, cycle %u: %u barriers in graph order, %u in waves\n",
        name.c_str(),
        g.dispatches.size(),
        schedule.cycle,
        waits_graph,
        waits_waves);

    // The count the project quotes: 41 a frame whatever the number of
    // generated frames, against 84 per generated frame in graph order.
    if (waits_waves > 41) {
        fail(name + ": more than 41 barriers in waves (" + std::to_string(waits_waves) + ")");
    }

    // A missing barrier must be caught.
    std::vector<order::Step> waves;
    static_cast<void>(order::waves(g, 0, waves));
    {
        std::vector<order::Step> broken = waves;
        std::size_t at = 0;
        for (std::size_t i = 1; i < broken.size(); ++i) {
            if (broken[i].wait) {
                at = i;
                break;
            }
        }
        if (at != 0) {
            broken[at].wait = false;
            broken[at].invalidate = false;
            if (order::same_result(g, 0, broken)) {
                fail(name + ": a missing barrier went unnoticed");
            }
        }
    }
    // A needed invalidation of the texture cache left out must be caught: a
    // wave sampling an image stored into after it was sampled.
    {
        std::uint32_t needed = 0;
        for (std::size_t i = 0; i < waves.size(); ++i) {
            if (!waves[i].invalidate) {
                continue;
            }
            ++needed;
            std::vector<order::Step> broken = waves;
            broken[i].invalidate = false;
            if (order::same_result(g, 0, broken)) {
                fail(name + ": an invalidation that was needed went unnoticed");
            }
        }
        // 7 of 41 for both networks: the rest invalidated before sampling
        // images the cache had never held.
        if (needed == 0 || needed > 7) {
            fail(name + ": " + std::to_string(needed) + " invalidations in waves, expected 1 to 7");
        }
        // The old rule (every image stored into since the last
        // invalidation) passes the new check: it only invalidates more.
        std::printf("%-26s %u texture cache invalidations of %u barriers\n", name.c_str(), needed, order::waits(waves));
    }
    // The present draw samples the generated frames with no invalidation of
    // the texture cache before it: no pass may sample one, nor sample a
    // history image (the blit before the chain writes one).
    for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
        for (const graph::DispatchEntry& entry : g.dispatches) {
            if (entry.variant_count == 0) {
                continue;
            }
            const graph::VariantEntry& v = g.variants[entry.variant_first + phase % entry.variant_count];
            for (std::uint32_t t = 0; t < v.texture_count; ++t) {
                const std::uint32_t image = g.bindings[v.binding_first + t];
                if (static_cast<graph::ImageRole>(g.images[image].role) == graph::ImageRole::generated) {
                    fail(name + ": a pass samples a generated frame");
                }
            }
            for (std::uint32_t w = 0; w < v.storage_count; ++w) {
                const std::uint32_t image = g.bindings[v.binding_first + v.texture_count + w];
                if (static_cast<graph::ImageRole>(g.images[image].role) == graph::ImageRole::history) {
                    fail(name + ": a pass stores into a history image");
                }
            }
        }
    }
    // The largest dispatch of each wave first gives the same texels, for
    // every phase and size.
    for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
        for (const graph::Extent output : {graph::Extent{1280, 720}, graph::Extent{1920, 1080}, graph::Extent{960, 540},
                 graph::Extent{1366, 768}}) {
            std::vector<order::Step> sorted;
            static_cast<void>(order::waves(g, phase, sorted));
            const std::uint32_t barriers = order::waits(sorted);
            const std::uint32_t invalidations = order::invalidations(sorted);
            order::largest_first(g, output, sorted);
            if (!order::same_result(g, phase, sorted) || order::waits(sorted) != barriers
                || order::invalidations(sorted) != invalidations) {
                fail(name + ": largest first changed what the waves give");
            }
            for (std::size_t i = 1; i < sorted.size(); ++i) {
                if (sorted[i].invalidate && !sorted[i].wait) {
                    fail(name + ": an invalidation without its barrier");
                }
            }
        }
    }
    // So must two dependent dispatches swapped.
    {
        std::vector<order::Step> broken;
        static_cast<void>(order::graph_order(g, 0, broken));
        std::swap(broken[0].dispatch, broken[1].dispatch);
        for (order::Step& step : broken) {
            step.wait = true;
            step.invalidate = true;
        }
        broken[0].wait = false;
        broken[0].invalidate = false;
        if (order::same_result(g, 0, broken)) {
            fail(name + ": a swapped pair went unnoticed");
        }
    }
}

// renut_lsfg_direct_out's check runs the generate passes again after the
// chain: every x2 chain must end with them, and they alone store the
// generated frame.
void check_generate_tail(const bool performance, const std::uint32_t flow) {
    graph::Config config;
    config.performance = performance;
    config.generated_frames = 1;
    config.flow_denominator = flow;
    const std::string name = std::string(performance ? "performance" : "quality") + " x2 flow 1/" + std::to_string(flow);
    graph::Graph g;
    lsfg::backend::Schedule schedule;
    if (!lsfg::succeeded(graph::build(config, g)) || !lsfg::succeeded(lsfg::backend::schedule(g, schedule))
        || schedule.cycle == 0) {
        fail(name + ": no graph");
        return;
    }
    for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
        std::uint32_t first = 0;
        if (!order::generate_tail(g, phase, first)) {
            fail(name + ": phase " + std::to_string(phase) + " does not end with the generate passes");
            continue;
        }
        // The one generate pass of x2, the graph's last dispatch.
        if (first + 1U != g.dispatches.size()) {
            fail(name + ": phase " + std::to_string(phase) + " generate passes from " + std::to_string(first));
        }
        order::Access access;
        if (!order::access_of(g, first, phase, access) || access.write_count != 1
            || access.writes[0] != graph::history_image_count) {
            fail(name + ": phase " + std::to_string(phase) + " generate pass stores elsewhere");
        }
    }
}

} // namespace

int main() {
    for (const bool performance : {true, false}) {
        for (const std::uint32_t flow : {1U, 2U, 4U}) {
            check_generate_tail(performance, flow);
        }
    }
    // A graph with a dispatch after its generate pass is refused: the pass
    // run again could sample what that dispatch changed.
    {
        graph::Config config;
        config.performance = true;
        graph::Graph g;
        static_cast<void>(graph::build(config, g));
        g.dispatches.push_back(g.dispatches.front());
        std::uint32_t first = 0;
        if (order::generate_tail(g, 0, first)) {
            fail("a graph with a dispatch after its generate pass passed");
        }
    }

    for (const bool performance : {true, false}) {
        for (const std::uint32_t generated : {1U, 2U, 3U}) {
            for (const std::uint32_t flow : {1U, 2U, 4U}) {
                check_chain(performance, generated, flow);
            }
        }
    }

    // A graph whose tables are cut short is refused, not read past its end.
    {
        graph::Config config;
        config.performance = true;
        graph::Graph g;
        static_cast<void>(graph::build(config, g));
        g.bindings.resize(g.bindings.size() / 2);
        std::vector<order::Step> steps;
        if (order::waves(g, 0, steps) || !steps.empty()) {
            fail("a cut graph was ordered");
        }
        if (order::graph_order(g, 0, steps) || !steps.empty()) {
            fail("a cut graph was ordered (graph order)");
        }
        std::vector<std::vector<order::Step>> checked;
        if (order::build_checked(g, 2, checked) || !checked.empty()) {
            fail("a cut graph was built");
        }
    }

    if (g_failures != 0) {
        std::printf("order_tests: %d failures\n", g_failures);
        return 1;
    }
    std::printf("order_tests: OK\n");
    return 0;
}
