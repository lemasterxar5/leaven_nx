// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Port of renut's tools/tests/lsfg_light_test.cpp: LSFG's light form on the
// project's own graph. For both networks, every flow scale and every phase,
// the passes that stay see the texels the graph's order without the others
// gives them; a graph that is not the one the form was made for is refused;
// and every size and flow the overlay offers has a light chain.

#include <lsfg/backend/light.hpp>
#include <lsfg/backend/order.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/image_graph.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/common/shader_set.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace graph = lsfg::graph;
namespace light = lsfg::backend::light;
namespace order = lsfg::backend::order;

int g_failures = 0;

void fail(const std::string& what) {
    std::printf("FAIL: %s\n", what.c_str());
    ++g_failures;
}

[[nodiscard]] std::string name_of(const graph::Graph& g, const std::uint32_t dispatch) {
    return std::string{lsfg::shaders::chain_slots()[g.dispatches[dispatch].slot].name};
}

struct Flow {
    std::uint32_t numerator;
    std::uint32_t denominator;
    std::uint32_t kept;
    std::uint32_t waits;
};

void check_chain(const bool performance, const Flow flow) {
    graph::Config config;
    config.performance = performance;
    config.flow_numerator = flow.numerator;
    config.flow_denominator = flow.denominator;
    const std::string name = std::string(performance ? "performance" : "quality") + " flow "
        + std::to_string(flow.numerator) + "/" + std::to_string(flow.denominator);
    graph::Graph g;
    lsfg::backend::Schedule schedule;
    if (!lsfg::succeeded(graph::build(config, g)) || !lsfg::succeeded(lsfg::backend::schedule(g, schedule))
        || schedule.cycle == 0) {
        fail(name + ": no chain");
        return;
    }
    if (schedule.warmup_frames == 0) {
        fail(name + ": no frame before the first generated one");
    }
    light::Plan plan;
    if (!light::plan(g, plan)) {
        fail(name + ": refused: " + std::string{plan.why});
        return;
    }
    if (plan.kept != flow.kept) {
        fail(name + ": " + std::to_string(plan.kept) + " passes stay");
    }
    std::set<std::string> kinds;
    for (std::uint32_t dispatch = 0; dispatch < g.dispatches.size(); ++dispatch) {
        if (plan.skip[dispatch] == 0) {
            kinds.insert(name_of(g, dispatch));
        }
    }
    if (kinds.contains("generate") || kinds.contains("delta.0") || kinds.contains("delta.5")
        || !kinds.contains("mipmaps") || !kinds.contains("beta.0") || !kinds.contains("beta.4")
        || !kinds.contains("gamma.4") || !kinds.contains("alpha.3")) {
        fail(name + ": the wrong kinds of passes stay");
    }
    if (g.images[plan.motion].format != static_cast<std::uint8_t>(graph::Format::rgba16f)) {
        fail(name + ": the motion field is no 16-bit float image");
    }

    std::uint32_t waits = 0;
    for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
        const std::string at = name + ": phase " + std::to_string(phase);
        std::vector<order::Step> steps;
        if (!order::waves(g, phase, steps, order::all_stages, &plan.skip)
            || !order::same_result(g, phase, steps, true, order::all_stages, &plan.skip)) {
            fail(at + ": other texels than the graph's order without the passes left out");
            continue;
        }
        waits = std::max(waits, order::waits(steps));
        if (order::same_result(g, phase, steps)) {
            fail(at + ": passes for the whole chain");
        }
        // The check notices a wait taken out and a left-out pass put back.
        for (std::size_t index = 1; index < steps.size(); ++index) {
            if (!steps[index].wait) {
                continue;
            }
            std::vector<order::Step> broken = steps;
            broken[index].wait = false;
            broken[index].invalidate = false;
            if (order::same_result(g, phase, broken, true, order::all_stages, &plan.skip)) {
                fail(at + ": the wait before step " + std::to_string(index) + " went unnoticed");
            }
        }
        std::vector<order::Step> more = steps;
        more.back().dispatch = static_cast<std::uint32_t>(g.dispatches.size() - 1U);
        if (order::same_result(g, phase, more, true, order::all_stages, &plan.skip)) {
            fail(at + ": a left-out pass among the steps went unnoticed");
        }
        for (const graph::Extent output : {graph::Extent{1280, 720}, graph::Extent{640, 360}}) {
            std::vector<order::Step> sorted = steps;
            order::largest_first(g, output, sorted);
            if (!order::same_result(g, phase, sorted, true, order::all_stages, &plan.skip)) {
                fail(at + ": largest first changed what the waves give");
            }
        }
        // The images the plan says are used are the ones the steps touch, the
        // real frames and the motion field, and no step samples that one.
        std::vector<std::uint8_t> touched(g.images.size(), 0);
        for (const order::Step& step : steps) {
            order::Access access;
            static_cast<void>(order::access_of(g, step.dispatch, phase, access));
            for (std::uint32_t index = 0; index < access.read_count; ++index) {
                touched[access.reads[index]] = 1;
                if (access.reads[index] == plan.motion) {
                    fail(at + ": a pass samples the motion field");
                }
            }
            for (std::uint32_t index = 0; index < access.write_count; ++index) {
                touched[access.writes[index]] = 1;
            }
        }
        for (std::size_t image = 0; image < touched.size(); ++image) {
            if (touched[image] != 0 && plan.used[image] == 0) {
                fail(at + ": a pass uses an image the plan does not count");
            }
        }
    }
    if (waits != flow.waits) {
        fail(name + ": " + std::to_string(waits) + " waits");
    }

    // The frames nobody sees: the prepass that stays, alone.
    std::vector<std::vector<order::Step>> prepass;
    if (!order::build_prepass(g, schedule.cycle, prepass, &plan.skip) || prepass.empty() || prepass[0].empty()
        || prepass[0].size() >= plan.kept) {
        fail(name + ": no prepass-only order");
    }
    std::vector<std::vector<order::Step>> built;
    std::uint32_t graph_waits = 0;
    std::uint32_t wave_waits = 0;
    if (!order::build_checked(g, schedule.cycle, built, &graph_waits, &wave_waits, &plan.skip) || wave_waits != waits
        || graph_waits < wave_waits || built.empty() || built[0].size() != plan.kept) {
        fail(name + ": build_checked disagrees with the phases");
    }

    // The memory: less than the whole chain's, and no generated image.
    const graph::Extent output{1280, 720};
    const std::uint64_t whole = graph::owned_memory_bytes(g, output);
    const std::uint64_t less = light::owned_memory_bytes(g, plan, output);
    if (less == 0 || less >= whole || plan.used[graph::history_image_count] != 0) {
        fail(name + ": the images it does without");
    }

    // Less ghosting: the brightness is a one-channel image of the flow's size,
    // stored by the first pass alone, and with two of them by turns every
    // pass that stays samples what it did.
    if (plan.luma == light::no_image || g.images[plan.luma].format != static_cast<std::uint8_t>(graph::Format::r8)
        || graph::evaluate(g.images[plan.luma], output, graph::flow_extent(config, output)).width
            != graph::flow_extent(config, output).width) {
        fail(name + ": no brightness to keep");
    } else {
        for (std::uint32_t phase = 0; phase < schedule.cycle; ++phase) {
            bool stored = false;
            for (std::uint32_t dispatch = 0; dispatch < g.dispatches.size(); ++dispatch) {
                order::Access access;
                if (plan.skip[dispatch] != 0 || !order::access_of(g, dispatch, phase, access)) {
                    continue;
                }
                for (std::uint32_t index = 0; index < access.read_count; ++index) {
                    if (access.reads[index] == plan.luma && !stored) {
                        fail(name + ": a pass samples the last frame's brightness");
                    }
                }
                for (std::uint32_t index = 0; index < access.write_count; ++index) {
                    if (access.writes[index] == plan.luma) {
                        stored = true;
                        if (dispatch != 0) {
                            fail(name + ": another pass stores the brightness");
                        }
                    }
                }
            }
            if (!stored) {
                fail(name + ": a phase without its brightness");
            }
        }
        if (schedule.cycle % 2U != 0) {
            fail(name + ": a cycle of phases that two images by turns do not fit");
        }
    }
    // As laid out in memory: more than the texels alone, less ghosting two
    // images more, and never the whole chain's.
    const std::uint64_t laid = light::laid_out_bytes(g, &plan, output, false);
    const std::uint64_t laid_agree = light::laid_out_bytes(g, &plan, output, true);
    if (laid < less || laid_agree <= laid || laid_agree - laid > (2ULL << 20U)
        || laid_agree >= light::laid_out_bytes(g, nullptr, output, true)) {
        fail(name + ": the images as laid out");
    }

    // The draw's constants: what "generate" reaches with, at any timestamp.
    const float unit = static_cast<float>(flow.denominator) / static_cast<float>(flow.numerator);
    for (const float t : {0.5F, 0.375F, 0.7F}) {
        const light::Draw draw = light::draw(config, output, t);
        if (std::fabs(draw.reach[0] * 1280.0F - 2.0F * t * unit) > 1e-4F
            || std::fabs(draw.reach[1] * 720.0F - 2.0F * t * unit) > 1e-4F
            || std::fabs(draw.reach[2] * 1280.0F - 2.0F * (1.0F - t) * unit) > 1e-4F
            || std::fabs(draw.reach[3] * 720.0F - 2.0F * (1.0F - t) * unit) > 1e-4F
            || std::fabs(draw.weight[0] - (1.0F - t)) > 1e-6F || std::fabs(draw.weight[1] - t) > 1e-6F
            || std::fabs(draw.cell[0] * 1280.0F - 16.0F) > 1e-3F || std::fabs(draw.cell[1] * 720.0F - 16.0F) > 1e-3F
            || std::fabs(draw.step[0] * 1280.0F - 8.0F) > 1e-3F || std::fabs(draw.step[1] * 720.0F - 8.0F) > 1e-3F) {
            fail(name + ": the draw's constants");
        }
    }
    std::printf("%-28s %u of %zu passes, %u waits, cycle %u, prepass %zu, images %.2f of %.2f MB\n", name.c_str(),
        plan.kept, g.dispatches.size(), waits, schedule.cycle, prepass.empty() ? 0U : prepass[0].size(),
        static_cast<double>(less) / 1048576.0, static_cast<double>(whole) / 1048576.0);

    // Graphs that are not this one.
    const auto refused = [&](const char* const what, auto&& change) {
        graph::Graph other = g;
        change(other);
        light::Plan taken;
        if (light::plan(other, taken) || !taken.skip.empty() || taken.why.empty()) {
            fail(name + ": taken: " + what);
        }
    };
    const auto bindings = [](graph::Graph& x, const std::uint32_t dispatch, const std::uint32_t variant) {
        return x.bindings.data() + x.variants[x.dispatches[dispatch].variant_first + variant].binding_first;
    };
    const auto last = static_cast<std::uint32_t>(g.dispatches.size() - 1U);
    // A graph whose first pass is another keeps the form without that draw.
    {
        graph::Graph other = g;
        light::Plan taken;
        other.images[plan.luma].format = static_cast<std::uint8_t>(graph::Format::rgba8);
        if (!light::plan(other, taken) || taken.luma != light::no_image) {
            fail(name + ": a brightness of four channels");
        }
    }
    refused("two generated frames", [](graph::Graph& x) { x.config.generated_frames = 2; });
    refused("another last pass", [&](graph::Graph& x) { std::swap(x.dispatches[last], x.dispatches[last - 1U]); });
    refused("the blend with its two frames the other way", [&](graph::Graph& x) {
        std::swap(bindings(x, last, 0)[0], bindings(x, last, 0)[1]);
    });
    refused("the blend with its motion elsewhere", [&](graph::Graph& x) {
        std::swap(bindings(x, last, 1)[2], bindings(x, last, 1)[3]);
    });
    refused("a pass that stays sampling what a left-out one stores", [&](graph::Graph& x) {
        for (std::uint32_t dispatch = 0; dispatch < last; ++dispatch) {
            if (name_of(x, dispatch) == "beta.4") {
                bindings(x, dispatch, 0)[0] = bindings(x, last, 0)[3];
            }
        }
    });
    refused("a pass that stays sampling the motion field", [&](graph::Graph& x) {
        for (std::uint32_t dispatch = 0; dispatch < last; ++dispatch) {
            if (name_of(x, dispatch) == "alpha.1" && plan.skip[dispatch] == 0) {
                bindings(x, dispatch, 0)[0] = plan.motion;
            }
        }
    });
    refused("tables cut short", [](graph::Graph& x) { x.bindings.resize(x.bindings.size() / 2U); });
}

// Every window, height and flow scale there is: no image of the chain comes
// out empty at the scale flow_fraction gives, and the light form takes it.
void check_every_size() {
    std::uint32_t settings = 0;
    std::set<std::pair<std::uint32_t, std::uint32_t>> flows;
    for (const lsfg::policy::Extent window : {lsfg::policy::Extent{1280, 720}, lsfg::policy::Extent{1920, 1080},
             lsfg::policy::Extent{1600, 900}, lsfg::policy::Extent{960, 540}}) {
        for (std::uint32_t lines = 360; lines <= 1080; lines += 4) {
            for (const std::uint32_t asked : {1U, 2U, 3U, 4U}) {
                const lsfg::policy::Extent size = lsfg::policy::generator_extent(
                    window, lsfg::policy::generator_max_height(true, lines, 0, 720));
                const lsfg::policy::FlowFraction flow = lsfg::policy::flow_fraction(size, asked);
                const std::uint32_t scale = asked >= 3U ? 4U : asked;
                if (size.height >= 512U && (flow.numerator != 1U || flow.denominator != scale)) {
                    fail("a size that ran before runs at another flow");
                }
                if (flow.denominator > 0xFFU || flow.numerator > flow.denominator || flow.numerator == 0U) {
                    fail("a flow the cache's header cannot hold");
                }
                flows.insert({flow.numerator, flow.denominator});
                for (const bool performance : {true, false}) {
                    graph::Config config;
                    config.performance = performance;
                    config.flow_numerator = flow.numerator;
                    config.flow_denominator = flow.denominator;
                    graph::Graph g;
                    light::Plan plan;
                    if (!lsfg::succeeded(graph::build(config, g)) || !light::plan(g, plan)) {
                        fail("no light chain at " + std::to_string(size.width) + "x" + std::to_string(size.height));
                        continue;
                    }
                    const graph::Extent output{size.width, size.height};
                    const graph::Extent reduced = graph::flow_extent(config, output);
                    for (const graph::ImageDesc& image : g.images) {
                        const graph::Extent extent = graph::evaluate(image, output, reduced);
                        if (extent.width == 0 || extent.height == 0) {
                            fail("an empty image at " + std::to_string(size.width) + "x"
                                + std::to_string(size.height) + " flow " + std::to_string(flow.numerator) + "/"
                                + std::to_string(flow.denominator));
                            break;
                        }
                    }
                    ++settings;
                }
            }
        }
    }
    std::printf("%u settings, %zu flow scales\n", settings, flows.size());
}

} // namespace

int main() {
    // The three scales, two fractions flow_fraction gives (360 and 480 lines
    // at a quarter) and a scale smaller than any.
    for (const bool performance : {true, false}) {
        for (const Flow flow : {Flow{1, 1, 60, 35}, Flow{1, 2, 51, 30}, Flow{1, 4, 42, 25}, Flow{9, 25, 51, 30},
                 Flow{27, 100, 51, 30}, Flow{1, 5, 42, 25}}) {
            check_chain(performance, flow);
        }
    }
    check_every_size();
    if (g_failures != 0) {
        std::printf("%d failures\n", g_failures);
        return 1;
    }
    std::printf("light tests passed\n");
    return 0;
}
