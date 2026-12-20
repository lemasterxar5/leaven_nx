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

} // namespace

int main() {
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
