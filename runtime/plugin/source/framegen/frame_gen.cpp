// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lemasterxar5 (blacklight_reswitch)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "frame_gen.hpp"

#include <lsfg/common/block_linear.hpp>
#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/dksh.hpp>
#include <lsfg/common/policy.hpp>
#include <lsfg/deko3d/compute_wait.hpp>

#include "../preload.hpp"
#include "../sd_card.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>

namespace lsfg::plugin::framegen {
namespace {

constexpr std::uint32_t descriptor_size = sizeof(DkImageDescriptor);
static_assert(sizeof(DkImageDescriptor) == sizeof(DkSamplerDescriptor));
static_assert(backend::uniform_buffer_stride % DK_UNIFORM_BUF_ALIGNMENT == 0);
static_assert(backend::max_texture_slots <= DK_NUM_TEXTURE_BINDINGS);
static_assert(backend::max_storage_slots <= DK_NUM_IMAGE_BINDINGS);

// Cemu-nx's budget, as renut's.
constexpr std::uint64_t memory_budget = 128ULL * 1024U * 1024U;
constexpr std::uint32_t max_scratch_per_warp = queue_scratch_per_warp;
constexpr std::uint8_t hazard_read = 1;
constexpr std::uint8_t hazard_written = 2;
constexpr std::uint32_t outputs_per_slot = graph::max_generated_frames;

[[nodiscard]] std::uint32_t align_up(const std::uint64_t value, const std::uint32_t alignment) noexcept {
    return static_cast<std::uint32_t>((value + alignment - 1U) & ~std::uint64_t{alignment - 1U});
}

[[nodiscard]] DkImageFormat format_of(const graph::Format format) noexcept {
    switch (format) {
    case graph::Format::rgba8:
        return DkImageFormat_RGBA8_Unorm;
    case graph::Format::r8:
        return DkImageFormat_R8_Unorm;
    case graph::Format::rgba16f:
        return DkImageFormat_RGBA16_Float;
    }
    return DkImageFormat_None;
}

[[nodiscard]] DkTileSize tile_of(const std::uint32_t gobs) noexcept {
    return gobs >= 16U ? DkTileSize_SixteenGobs
        : gobs >= 8U   ? DkTileSize_EightGobs
        : gobs >= 4U   ? DkTileSize_FourGobs
        : gobs >= 2U   ? DkTileSize_TwoGobs
                       : DkTileSize_OneGob;
}

void describe_sampler(const std::uint32_t index, const bool base_level, DkSampler& sampler) noexcept {
    dkSamplerDefaults(&sampler);
    sampler.minFilter = DkFilter_Linear;
    sampler.magFilter = DkFilter_Linear;
    // Every image of the chain has one level, so no mip filtering samples the
    // same texels (renut_lsfg_sampler_base_level, A/B 647).
    sampler.mipFilter = base_level ? DkMipFilter_None : DkMipFilter_Linear;
    const bool edge = index == static_cast<std::uint32_t>(graph::Sampler::edge)
        || index == backend::introduced_sampler;
    for (DkWrapMode& mode : sampler.wrapMode) {
        mode = edge ? DkWrapMode_ClampToEdge : DkWrapMode_ClampToBorder;
    }
    if (index == static_cast<std::uint32_t>(graph::Sampler::border_white)) {
        for (auto& channel : sampler.borderColor) {
            channel.value_f = 1.0F;
        }
    }
}

} // namespace

Block::~Block() {
    if (block_ != nullptr) {
        dkMemBlockDestroy(block_);
    }
}

bool Block::create(const DkDevice device, const std::uint32_t size, const std::uint32_t flags) noexcept {
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, device, align_up(std::max<std::uint32_t>(size, 1U), DK_MEMBLOCK_ALIGNMENT));
    maker.flags = flags;
    block_ = dkMemBlockCreate(&maker);
    return block_ != nullptr;
}

void* Block::cpu() const noexcept {
    return dkMemBlockGetCpuAddr(block_);
}

DkGpuAddr Block::gpu() const noexcept {
    return dkMemBlockGetGpuAddr(block_);
}

std::size_t OwnImage::bytes(
    const std::uint32_t width, const std::uint32_t height, const std::uint32_t bytes_per_texel) noexcept {
    const std::size_t image
        = block_linear::size(width * bytes_per_texel, height, block_linear::tightest_gobs(height));
    return align_up(image, DK_MEMBLOCK_ALIGNMENT) + DK_MEMBLOCK_ALIGNMENT;
}

std::size_t OwnImage::usable_bytes(const std::uint32_t width, const std::uint32_t height) noexcept {
    return block_linear::size(width * 4U, height, block_linear::tightest_gobs(height));
}

bool OwnImage::create(const DkDevice device, const std::uint32_t width, const std::uint32_t height,
    const DkImageFormat format) noexcept {
    width_ = width;
    height_ = height;
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, device);
    maker.tileSize = tile_of(block_linear::tightest_gobs(height));
    maker.flags = DkImageFlags_CustomTileSize | DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine
        | (format == DkImageFormat_RGBA8_Unorm ? static_cast<std::uint32_t>(DkImageFlags_UsageLoadStore) : 0U);
    maker.format = format;
    maker.dimensions[0] = width;
    maker.dimensions[1] = height;
    dkImageLayoutInitialize(&layout_, &maker);
    if (!memory_.create(device, static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout_)),
            DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit)) {
        return false;
    }
    dkImageInitialize(&image_, &layout_, memory_.handle(), 0);
    return true;
}

FrameGen::~FrameGen() {
    for (Recorded& recorded : recorded_) {
        if (recorded.buffer != nullptr) {
            dkCmdBufDestroy(recorded.buffer);
        }
    }
}

ErrorCode FrameGen::fail(const ErrorCode code, std::string why) {
    failure_ = std::move(why);
    return code;
}

ErrorCode FrameGen::create(const DkDevice device, const GenConfig& config) {
    device_ = device;
    config_ = config;
    graph_config_.performance = config.performance;
    graph_config_.generated_frames = std::clamp(config.generated_frames, 1U, graph::max_generated_frames);
    const std::uint32_t asked_flow = policy::flow_fraction({1080, 1080}, config.flow_denominator).denominator;
    const policy::FlowFraction flow_scale
        = policy::flow_fraction({config.width, config.height}, config.flow_denominator);
    graph_config_.flow_numerator = flow_scale.numerator;
    graph_config_.flow_denominator = flow_scale.denominator;

    // renut_lsfg_folder: the shared folder first, then leaven_nx's own,
    // then what the prepare app wrote (one directory per DLL and options, so
    // they are searched). A cache prepared for this network and flow first,
    // then one for this network at another flow: the modules are the same.
    ErrorCode read = ErrorCode::cache_missing;
    {
        // The caches read into memory before the game ran; the SD card
        // through SaltyNX only when none was read (a game that leaves a
        // session free).
        const preload::Scope memory;
        const bool from_memory = memory.ready();
        std::optional<sd_card::Scope> sd;
        if (!from_memory) {
            sd.emplace();
            if (!sd->ready()) {
                return fail(ErrorCode::cache_missing,
                    "no shader cache was read at game start, and the SD card is not reachable through SaltyNX");
            }
        }
        std::vector<std::string> candidates;
        for (const std::string& directory : policy::cache_directories(config.performance)) {
            candidates.push_back(directory);
        }
        for (const char* const root : {"sdmc:/switch/leaven_nx/cache", "sdmc:/switch/lsfg-nx/cache"}) {
            for (const std::string& name : from_memory ? preload::directories(root) : sd_card::directories(root)) {
                candidates.push_back(std::string(root).append("/").append(name));
            }
        }
        const auto matches = [this, asked_flow](const cache::ManifestHeader& header, const bool exact_flow) {
            const bool performance = (header.options & 1U) != 0;
            const std::uint32_t flow = (header.options >> 16U) & 0xFFU;
            return performance == graph_config_.performance && (!exact_flow || flow == asked_flow);
        };
        for (const bool exact_flow : {true, false}) {
            for (const std::string& directory : candidates) {
                // Its header first: the modules of a cache for another
                // network or flow (up to 25 files) are not read.
                cache::ManifestHeader header;
                if (!succeeded(cache::read_header(directory, header)) || !matches(header, exact_flow)) {
                    continue;
                }
                cache::Loaded loaded;
                if (succeeded(cache::read(directory, loaded)) && matches(loaded.header, exact_flow)) {
                    cache_ = std::move(loaded);
                    cache_directory_ = directory;
                    read = ErrorCode::ok;
                    break;
                }
            }
            if (succeeded(read)) {
                break;
            }
        }
    }
    if (!succeeded(read)) {
        return fail(read, "no shader cache: run the prepare app with your own Lossless.dll");
    }
    if (const ErrorCode code = graph::build(graph_config_, cache_.graph); !succeeded(code)) {
        return fail(code, "no chain for this configuration");
    }
    cache::describe(cache_.header, cache_.graph);
    {
        std::vector<cache::PassEntry> passes;
        std::vector<cache::SlotEntry> slot_entries;
        for (const cache::LoadedPass& pass : cache_.passes) {
            cache::PassEntry entry = pass.entry;
            entry.slot_first = static_cast<std::uint32_t>(slot_entries.size());
            passes.push_back(entry);
            slot_entries.insert(slot_entries.end(), pass.slots.begin(), pass.slots.end());
        }
        if (const ErrorCode code = cache::validate(cache_.header, passes, slot_entries, cache_.graph); !succeeded(code)) {
            return fail(code, "the prepared shaders do not fit this configuration");
        }
    }
    if (const ErrorCode code = backend::schedule(cache_.graph, schedule_); !succeeded(code) || schedule_.cycle == 0) {
        return fail(succeeded(code) ? ErrorCode::invalid_state : code, "the chain cannot be scheduled");
    }

    // LSFG's light form, when this is the chain it was made for.
    light_ = config.light && backend::light::plan(cache_.graph, light_plan_);
    // Two images by turns only when a phase and the one a cycle later are the
    // same turn.
    agree_ = light_ && config.agree && light_plan_.luma != backend::light::no_image && schedule_.cycle % 2U == 0;
    const backend::order::Skip* const skip = light_ ? &light_plan_.skip : nullptr;
    const auto unused = [this](const std::uint32_t image) noexcept {
        return light_ && image < light_plan_.used.size() && light_plan_.used[image] == 0;
    };

    backend::Request request;
    request.config = graph_config_;
    request.precision = cache::Precision::high;
    request.output = {config.width, config.height};
    request.memory_budget_bytes = memory_budget;
    backend::Rejection why;
    if (!backend::accept(cache_, request, plan_, why)) {
        return fail(why.code, std::string("the chain cannot run at this size: ").append(why.reason));
    }
    if (const ErrorCode code = backend::describe(cache_.graph, layout_); !succeeded(code)) {
        return fail(code, "the descriptors cannot be laid out");
    }

    // The code of every pass that runs in one block: the light form leaves out
    // half of them.
    std::vector<std::uint8_t> runs(cache_.passes.size(), light_ ? 0U : 1U);
    for (std::size_t dispatch = 0; light_ && dispatch < plan_.dispatches.size(); ++dispatch) {
        if (light_plan_.skip[dispatch] == 0 && plan_.dispatches[dispatch].pass < runs.size()) {
            runs[plan_.dispatches[dispatch].pass] = 1;
        }
    }
    std::uint32_t max_scratch = 0;
    {
        std::vector<std::uint32_t> offsets;
        backend::Arena arena;
        for (std::size_t index = 0; index < cache_.passes.size(); ++index) {
            if (runs[index] == 0) {
                offsets.push_back(0);
                continue;
            }
            dksh::FileHeader header;
            std::memcpy(&header, cache_.passes[index].dksh.data(), sizeof(header));
            offsets.push_back(arena.place(header.code_size, DK_SHADER_CODE_ALIGNMENT));
        }
        static_cast<void>(arena.place(DK_SHADER_CODE_UNUSABLE_SIZE, 1));
        if (arena.overflowed()
            || !code_.create(device_, arena.block_size(),
                DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
            return fail(ErrorCode::out_of_memory, "the shaders do not fit one code block");
        }
        auto* const bytes = static_cast<std::uint8_t*>(code_.cpu());
        shaders_.assign(cache_.passes.size(), DkShader{});
        for (std::size_t index = 0; index < cache_.passes.size(); ++index) {
            if (runs[index] == 0) {
                continue;
            }
            const cache::LoadedPass& pass = cache_.passes[index];
            dksh::FileHeader header;
            std::memcpy(&header, pass.dksh.data(), sizeof(header));
            std::memcpy(bytes + offsets[index], pass.dksh.data() + header.control_size, header.code_size);
            DkShaderMaker maker;
            dkShaderMakerDefaults(&maker, code_.handle(), offsets[index]);
            maker.control = pass.dksh.data();
            dkShaderInitialize(&shaders_[index], &maker);
            dksh::ComputeProgram program;
            if (succeeded(dksh::validate(std::span<const std::uint8_t>(pass.dksh.data(), pass.dksh.size()), program))) {
                max_scratch = std::max(max_scratch, program.per_warp_scratch_bytes);
            }
            if (!dkShaderIsValid(&shaders_[index])) {
                return fail(ErrorCode::shader_interface_mismatch, "a shader would not load");
            }
        }
    }
    if (max_scratch > max_scratch_per_warp) {
        return fail(ErrorCode::unsupported, "the shaders need more scratch than the queue has");
    }

    // History and generated frames as images of their own, the rest one block.
    const std::size_t count = plan_.images.size();
    std::vector<DkImageLayout> layouts(count);
    std::vector<std::uint32_t> offsets(count, 0);
    std::vector<bool> owned(count, false);
    images_.assign(count, DkImage{});
    chain_.assign(count, nullptr);
    backend::Arena arena;
    for (std::uint32_t index = 0; index < count; ++index) {
        const backend::ImagePlan& image = plan_.images[index];
        // The images of the passes the light form leaves out, the generated
        // frame's among them.
        if (unused(index) || (config.outside_history && index < graph::history_image_count)) {
            continue;
        }
        if (image.role == graph::ImageRole::history || image.role == graph::ImageRole::generated) {
            auto made = std::make_unique<OwnImage>();
            if (!made->create(device_, image.extent.width, image.extent.height)) {
                return fail(ErrorCode::out_of_memory, "no memory for a history or generated image");
            }
            chain_[index] = &made->image();
            if (image.role == graph::ImageRole::history && index < graph::history_image_count) {
                history_[index] = std::move(made);
            } else if (index == graph::history_image_count + generated_.size()) {
                generated_.push_back(std::move(made));
            } else {
                return fail(ErrorCode::invalid_state, "a history or generated image out of place");
            }
            continue;
        }
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, device_);
        // deko3d lays out 6 to 8 rows with one-gob tiles but describes the
        // image with two (Cemu-nx's note).
        maker.flags = DkImageFlags_UsageLoadStore | (image.extent.height <= 8 ? static_cast<std::uint32_t>(DkImageFlags_CustomTileSize) : 0U);
        maker.tileSize = DkTileSize_OneGob;
        maker.format = format_of(image.format);
        maker.dimensions[0] = image.extent.width;
        maker.dimensions[1] = image.extent.height;
        dkImageLayoutInitialize(&layouts[index], &maker);
        offsets[index] = arena.place(dkImageLayoutGetSize(&layouts[index]), dkImageLayoutGetAlignment(&layouts[index]));
        owned[index] = true;
    }
    // Less ghosting: the brightness's second image, laid out as its first, and
    // the agreed motion, a draw's target.
    DkImageLayout agreed_layout;
    std::uint32_t agreed_offset = 0;
    std::uint32_t luma_offset = 0;
    if (agree_) {
        const DkImageLayout& luma = layouts[light_plan_.luma];
        luma_offset = arena.place(dkImageLayoutGetSize(&luma), dkImageLayoutGetAlignment(&luma));
        const graph::Extent cells = backend::light::agree_extent({config.width, config.height});
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, device_);
        maker.flags = DkImageFlags_UsageRender;
        maker.format = DkImageFormat_RGBA16_Float;
        maker.dimensions[0] = cells.width;
        maker.dimensions[1] = cells.height;
        dkImageLayoutInitialize(&agreed_layout, &maker);
        agreed_offset = arena.place(dkImageLayoutGetSize(&agreed_layout), dkImageLayoutGetAlignment(&agreed_layout));
    }
    const bool history_made = config.outside_history ? !history_[0] && !history_[1] : history_[0] && history_[1];
    if (!history_made || generated_.size() != (light_ ? 0U : graph_config_.generated_frames)) {
        return fail(ErrorCode::invalid_state, "unexpected history or generated images");
    }
    if (arena.overflowed()
        || !image_memory_.create(device_, arena.block_size(),
            DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit)) {
        return fail(ErrorCode::out_of_memory, "the chain's images do not fit");
    }
    for (std::uint32_t index = 0; index < count; ++index) {
        if (owned[index]) {
            dkImageInitialize(&images_[index], &layouts[index], image_memory_.handle(), offsets[index]);
            chain_[index] = &images_[index];
        }
    }

    image_descriptors_ = layout_.image_descriptors;
    const std::uint32_t descriptors = descriptor_count();
    if (!image_set_.create(device_, descriptors * descriptor_size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
        || !sampler_set_.create(device_, (backend::sampler_descriptor_count + 1U) * descriptor_size,
            DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
        return fail(ErrorCode::out_of_memory, "no memory for descriptors");
    }
    std::memset(image_set_.cpu(), 0, std::size_t{descriptors} * descriptor_size);
    auto* const table = static_cast<std::uint8_t*>(image_set_.cpu());
    for (std::uint32_t index = 0; index < layout_.images.size() && index < chain_.size(); ++index) {
        const backend::ImageDescriptors& entry = layout_.images[index];
        if (chain_[index] == nullptr) {
            continue;
        }
        DkImageView view;
        dkImageViewDefaults(&view, chain_[index]);
        if (entry.sampled != backend::no_descriptor) {
            dkImageDescriptorInitialize(
                reinterpret_cast<DkImageDescriptor*>(table + entry.sampled * descriptor_size), &view, false, false);
        }
        if (entry.storage != backend::no_descriptor) {
            dkImageDescriptorInitialize(
                reinterpret_cast<DkImageDescriptor*>(table + entry.storage * descriptor_size), &view, true, false);
        }
    }
    if (agree_) {
        dkImageInitialize(&luma_other_, &layouts[light_plan_.luma], image_memory_.handle(), luma_offset);
        dkImageInitialize(&agreed_, &agreed_layout, image_memory_.handle(), agreed_offset);
        const auto describe = [this, table](const std::uint32_t index, const DkImage& image, const bool storage) {
            DkImageView view;
            dkImageViewDefaults(&view, &image);
            dkImageDescriptorInitialize(
                reinterpret_cast<DkImageDescriptor*>(table + agree_descriptor(index) * descriptor_size), &view, storage,
                false);
        };
        describe(0, luma_other_, false);
        describe(1, luma_other_, true);
        describe(2, agreed_, false);
    }
    auto* const samplers = static_cast<std::uint8_t*>(sampler_set_.cpu());
    for (std::uint32_t index = 0; index < backend::sampler_descriptor_count; ++index) {
        DkSampler sampler;
        describe_sampler(index, config.sampler_base_level, sampler);
        dkSamplerDescriptorInitialize(reinterpret_cast<DkSamplerDescriptor*>(samplers + index * descriptor_size), &sampler);
    }
    // The present's sampler, after the chain's: the same bytes as the
    // runtime's own (describe_present_sampler), so its draw samples the
    // generated frames as it did from its own tables.
    {
        DkSampler sampler;
        describe_present_sampler(sampler);
        dkSamplerDescriptorInitialize(reinterpret_cast<DkSamplerDescriptor*>(
                                          samplers + backend::sampler_descriptor_count * descriptor_size),
            &sampler);
    }
    for (std::uint32_t index = 0; index < generated_.size() && index < outputs_per_slot; ++index) {
        DkImageView view;
        dkImageViewDefaults(&view, &generated_[index]->image());
        dkImageDescriptorInitialize(reinterpret_cast<DkImageDescriptor*>(
                                        table + (image_descriptors_ + slots * outputs_per_slot + index) * descriptor_size),
            &view, false, false);
    }
    if (plan_.uniform_buffers != 0) {
        if (!uniforms_.create(device_, plan_.uniform_buffers * backend::uniform_buffer_stride,
                DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
            return fail(ErrorCode::out_of_memory, "no memory for uniforms");
        }
        auto* const uniform = static_cast<std::uint8_t*>(uniforms_.cpu());
        for (std::uint32_t index = 0; index < plan_.uniform_buffers; ++index) {
            const graph::ConstantBuffer contents = graph::constant_buffer(index, graph_config_);
            std::memcpy(uniform + index * backend::uniform_buffer_stride, &contents, sizeof(contents));
        }
    }
    for (std::uint32_t index = 0; index < timestamps_.size(); ++index) {
        timestamps_[index] = default_timestamp(index);
    }
    // The shaders' code is in the code block and deko3d keeps what it needs
    // of their headers: the copies read from the cache go back to the pool.
    for (cache::LoadedPass& pass : cache_.passes) {
        std::vector<std::uint8_t>{}.swap(pass.dksh);
    }
    hazards_.assign(cache_.graph.images.size(), 0);
    hazard_images_.reserve(cache_.graph.images.size());

    // renut_lsfg_waves: every phase's waves, made and checked once; any
    // failure keeps the graph's own order for every phase.
    if (!backend::order::build_checked(cache_.graph, schedule_.cycle, waves_, &graph_waits_, &wave_waits_, skip)) {
        waves_.clear();
        std::vector<backend::order::Step> plain;
        if (backend::order::graph_order(cache_.graph, 0, plain, skip)) {
            graph_waits_ = backend::order::waits(plain);
        }
    }
    // renut_lsfg_skip_unshown: the prepass's own waves (34 dispatches and 9
    // barriers of 100 and 41 at x2), only when the graph shows the prepass
    // alone hands the next frame what the whole chain does.
    if (waves_.empty() || !backend::order::build_prepass(cache_.graph, schedule_.cycle, prepass_waves_, skip)) {
        prepass_waves_.clear();
    }
    // Each wave's largest dispatch first, checked again against the graph's
    // order; a phase that would not pass keeps its waves as they were.
    {
        const graph::Extent output{config.width, config.height};
        for (std::uint32_t phase = 0; phase < waves_.size(); ++phase) {
            std::vector<backend::order::Step> sorted = waves_[phase];
            backend::order::largest_first(cache_.graph, output, sorted);
            if (backend::order::same_result(cache_.graph, phase, sorted, true, backend::order::all_stages, skip)) {
                waves_[phase] = std::move(sorted);
            }
        }
        for (std::uint32_t phase = 0; phase < prepass_waves_.size(); ++phase) {
            std::vector<backend::order::Step> sorted = prepass_waves_[phase];
            backend::order::largest_first(cache_.graph, output, sorted);
            if (backend::order::same_result(cache_.graph, phase, sorted, true, graph::prepass_stage, skip)) {
                prepass_waves_[phase] = std::move(sorted);
            }
        }
    }
    // renut_lsfg_direct_out's check: the generate passes close every phase.
    generate_last_ = !light_;
    for (std::uint32_t phase = 0; phase < schedule_.cycle; ++phase) {
        std::uint32_t first = 0;
        generate_last_ = generate_last_ && backend::order::generate_tail(cache_.graph, phase, first);
    }
    return ErrorCode::ok;
}

bool FrameGen::set_outputs(const std::array<std::array<const DkImage*, 3>, slots>& images) noexcept {
    outputs_ = false;
    // The light form's frame is drawn, not stored by a pass.
    if (light_) {
        return false;
    }
    auto* const table = static_cast<std::uint8_t*>(image_set_.cpu());
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
        for (std::uint32_t frame = 0; frame < generated_count(); ++frame) {
            if (images[slot][frame] == nullptr) {
                return false;
            }
        }
    }
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
        for (std::uint32_t frame = 0; frame < generated_count(); ++frame) {
            DkImageView view;
            dkImageViewDefaults(&view, images[slot][frame]);
            dkImageDescriptorInitialize(reinterpret_cast<DkImageDescriptor*>(
                                            table + (image_descriptors_ + slot * outputs_per_slot + frame) * descriptor_size),
                &view, true, false);
        }
    }
    outputs_ = true;
    return true;
}

bool FrameGen::set_history(const DkImage* const first, const DkImage* const second) noexcept {
    if (first == nullptr || second == nullptr || first == second
        || schedule_.cycle % graph::history_image_count != 0) {
        return false;
    }
    const std::array<const DkImage*, 2> images{first, second};
    auto* const table = static_cast<std::uint8_t*>(image_set_.cpu());
    for (std::uint32_t index = 0; index < graph::history_image_count; ++index) {
        if (index >= layout_.images.size() || layout_.images[index].sampled == backend::no_descriptor
            || layout_.images[index].storage != backend::no_descriptor) {
            return false;
        }
    }
    for (std::uint32_t index = 0; index < graph::history_image_count; ++index) {
        DkImageView view;
        dkImageViewDefaults(&view, images[index]);
        dkImageDescriptorInitialize(
            reinterpret_cast<DkImageDescriptor*>(table + layout_.images[index].sampled * descriptor_size), &view, false,
            false);
        external_[index] = images[index];
        chain_[index] = images[index];
        history_[index].reset();
    }
    reset();
    return true;
}

const DkImage& FrameGen::history(const std::uint32_t index) const noexcept {
    const std::uint32_t at = index % graph::history_image_count;
    return external_[at] != nullptr ? *external_[at] : history_[at]->image();
}

const DkImage& FrameGen::generated(const std::uint32_t index) const noexcept {
    return generated_[index]->image();
}

DkResHandle FrameGen::present_texture(const std::uint32_t index) const noexcept {
    return dkMakeTextureHandle(image_descriptors_ + slots * outputs_per_slot + index, backend::sampler_descriptor_count);
}

LightDraw FrameGen::light_draw(const std::uint32_t phase, const float timestamp) const noexcept {
    // As the chain's own last pass has them (light::plan checked it): the
    // frame before is the other phase's history image, the new one its own.
    // The present's sampler: linear, clamped to the edge.
    const auto texture = [this](const std::uint32_t image) noexcept {
        return dkMakeTextureHandle(layout_.images[image].sampled, backend::sampler_descriptor_count);
    };
    const std::uint32_t now = phase % graph::history_image_count;
    LightDraw out;
    out.before = texture(1U - now);
    out.now = texture(now);
    out.motion = texture(light_plan_.motion);
    out.params = backend::light::draw(graph_config_, {config_.width, config_.height}, timestamp);
    if (agree_) {
        // The brightness goes into its own image in the even phases
        // (emit_dispatch).
        const DkResHandle own = texture(light_plan_.luma);
        const DkResHandle other = dkMakeTextureHandle(agree_descriptor(0), backend::sampler_descriptor_count);
        const bool odd = phase % 2U != 0;
        const graph::Extent cells = backend::light::agree_extent({config_.width, config_.height});
        out.luma_before = odd ? own : other;
        out.luma_now = odd ? other : own;
        out.agreed_image = &agreed_;
        out.agreed_width = cells.width;
        out.agreed_height = cells.height;
        out.agreed = dkMakeTextureHandle(agree_descriptor(2), backend::sampler_descriptor_count);
    }
    return out;
}

void FrameGen::wait(const DkCmdBuf commands, const bool images) const noexcept {
    if (config_.compute_wait) {
        deko3d::compute_wait(commands, images);
    } else {
        dkCmdBufBarrier(
            commands, DkBarrier_Primitives, images ? static_cast<std::uint32_t>(DkInvalidateFlags_Image) : 0U);
    }
}

void FrameGen::forget_bound() noexcept {
    bound_shader_ = nullptr;
    bound_texture_slots_ = 0;
    bound_storage_slots_ = 0;
    bound_uniform_slot_ = ~0U;
}

void FrameGen::begin(const DkCmdBuf commands, const Before before) noexcept {
    dkCmdBufBindImageDescriptorSet(commands, image_set_.gpu(), descriptor_count());
    dkCmdBufBindSamplerDescriptorSet(commands, sampler_set_.gpu(), backend::sampler_descriptor_count + 1U);
    // No L2 flush (renut_lsfg_skip_l2_flush, 643): deko3d invalidates the L2
    // when each submission starts (Queue::postSubmitFlush), after everything
    // the CPU wrote and NVN copied for it, and what the GPU wrote since sits
    // in the same L2 the chain reads through.
    // No texture cache invalidation either: the submission's start
    // invalidated it, and nothing before the chain in this list samples an
    // image the chain samples (the blit, Mako and the input draw write the
    // input and sample the capture, which the chain never reads), so no line
    // of one can be stale.
    switch (before) {
    case Before::nothing:
        // Nothing in flight and every cache invalidated by deko3d at the
        // submission's start: nothing to wait for or invalidate.
        break;
    case Before::copy:
        // The 2D engine binds no descriptor tables.
        dkCmdBufBarrier(commands, DkBarrier_Full, 0);
        break;
    case Before::tables:
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Descriptors);
        break;
    case Before::compute:
        // A dispatch wrote the input, as one wave writes what the next reads:
        // the same wait as between waves (the 3D engine's WaitForIdle, which
        // the waves rely on for compute), not the host's (DkBarrier_Full's
        // SetReference and the stop of the command prefetch). The texture
        // cache as above: nothing sampled the input in this submission.
        dkCmdBufBarrier(commands, DkBarrier_Primitives, DkInvalidateFlags_Descriptors);
        break;
    case Before::check:
        dkCmdBufBarrier(commands, DkBarrier_Full,
            DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache);
        break;
    }
    for (const std::uint32_t image : hazard_images_) {
        hazards_[image] = 0;
    }
    hazard_images_.clear();
    // Whatever was bound before (Mako, another frame), the first dispatch
    // binds all it uses.
    forget_bound();
}

bool FrameGen::emit_dispatch(
    const DkCmdBuf commands, const std::uint32_t dispatch, const std::uint32_t phase, const int direct) {
    backend::DispatchBinding binding;
    if (!succeeded(backend::bind(cache_, plan_, layout_, dispatch, phase, binding))) {
        return false;
    }
    const DkShader* const shader = &shaders_[binding.pass];
    if (shader != bound_shader_) {
        dkCmdBufBindShaders(commands, DkStageFlag_Compute, &shader, 1);
        bound_shader_ = shader;
    }
    // Less ghosting: the odd phases' brightness has its own image.
    const bool other_luma = agree_ && phase % 2U != 0;
    std::array<DkResHandle, backend::max_texture_slots> textures{};
    std::uint32_t texture_slots = 0;
    for (std::uint32_t index = 0; index < binding.texture_count; ++index) {
        const backend::TextureBinding& texture = binding.textures[index];
        const std::uint32_t descriptor = other_luma && texture.image == light_plan_.luma ? agree_descriptor(0)
                                                                                         : texture.descriptor;
        textures[texture.slot] = dkMakeTextureHandle(descriptor, texture.sampler);
        texture_slots = std::max(texture_slots, texture.slot + 1U);
    }
    // Only the slots that change; slots past the last bound keep what they had,
    // as when every slot was bound again.
    for (std::uint32_t slot = 0; slot < texture_slots; ++slot) {
        if (slot >= bound_texture_slots_ || bound_textures_[slot] != textures[slot]) {
            std::uint32_t end = slot + 1U;
            while (end < texture_slots && (end >= bound_texture_slots_ || bound_textures_[end] != textures[end])) {
                ++end;
            }
            dkCmdBufBindTextures(commands, DkStage_Compute, slot, textures.data() + slot, end - slot);
            for (std::uint32_t changed = slot; changed < end; ++changed) {
                bound_textures_[changed] = textures[changed];
            }
            slot = end - 1U;
        }
    }
    bound_texture_slots_ = std::max(bound_texture_slots_, texture_slots);
    std::array<DkResHandle, backend::max_storage_slots> storages{};
    std::uint32_t storage_slots = 0;
    for (std::uint32_t index = 0; index < binding.storage_count; ++index) {
        const backend::StorageBinding& storage = binding.storages[index];
        std::uint32_t descriptor = other_luma && storage.image == light_plan_.luma ? agree_descriptor(1)
                                                                                   : storage.descriptor;
        // renut_lsfg_direct_out: a generated image is the slot's output.
        if (direct >= 0 && storage.image >= graph::history_image_count
            && storage.image < graph::history_image_count + generated_count()) {
            descriptor = image_descriptors_ + static_cast<std::uint32_t>(direct) * outputs_per_slot
                + (storage.image - graph::history_image_count);
        }
        storages[storage.slot] = dkMakeImageHandle(descriptor);
        storage_slots = std::max(storage_slots, storage.slot + 1U);
    }
    for (std::uint32_t slot = 0; slot < storage_slots; ++slot) {
        if (slot >= bound_storage_slots_ || bound_storages_[slot] != storages[slot]) {
            std::uint32_t end = slot + 1U;
            while (end < storage_slots && (end >= bound_storage_slots_ || bound_storages_[end] != storages[end])) {
                ++end;
            }
            dkCmdBufBindImages(commands, DkStage_Compute, slot, storages.data() + slot, end - slot);
            for (std::uint32_t changed = slot; changed < end; ++changed) {
                bound_storages_[changed] = storages[changed];
            }
            slot = end - 1U;
        }
    }
    bound_storage_slots_ = std::max(bound_storage_slots_, storage_slots);
    if (binding.uniform_slot != backend::no_slot) {
        const DkGpuAddr address = uniforms_.gpu() + binding.uniform_buffer * backend::uniform_buffer_stride;
        if (binding.uniform_slot != bound_uniform_slot_ || address != bound_uniform_) {
            dkCmdBufBindUniformBuffer(commands, DkStage_Compute, binding.uniform_slot, address,
                backend::uniform_buffer_stride);
            bound_uniform_slot_ = binding.uniform_slot;
            bound_uniform_ = address;
        }
    }
    dkCmdBufDispatchCompute(commands, binding.groups_x, binding.groups_y, 1);
    return true;
}

void FrameGen::push_timestamp(const DkCmdBuf commands, const std::uint32_t index, const float timestamp) noexcept {
    // Frame index's chain reads uniform 1 + index (graph::constant_buffer).
    const std::uint32_t buffer = 1U + index;
    if (index >= timestamps_.size() || buffer >= plan_.uniform_buffers || timestamps_[index] == timestamp) {
        return;
    }
    dkCmdBufPushConstants(commands, uniforms_.gpu() + buffer * backend::uniform_buffer_stride,
        backend::uniform_buffer_stride, offsetof(graph::ConstantBuffer, timestamp), sizeof(timestamp), &timestamp);
    timestamps_[index] = timestamp;
}

float FrameGen::default_timestamp(const std::uint32_t index) const noexcept {
    return graph::constant_buffer(1U + index, graph_config_).timestamp;
}

void FrameGen::record_graph_order(const DkCmdBuf commands, const std::uint32_t phase, const int direct, const bool marks) {
    for (std::uint32_t dispatch = 0; dispatch < cache_.graph.dispatches.size(); ++dispatch) {
        if (light_ && light_plan_.skip[dispatch] != 0) {
            continue;
        }
        backend::order::Access access;
        if (!backend::order::access_of(cache_.graph, dispatch, phase, access)) {
            return;
        }
        bool waits = false;
        bool images = false;
        for (std::uint32_t index = 0; index < access.read_count; ++index) {
            if ((hazards_[access.reads[index]] & hazard_written) != 0) {
                waits = true;
                images = true;
            }
        }
        for (std::uint32_t index = 0; index < access.write_count; ++index) {
            if (hazards_[access.writes[index]] != 0) {
                waits = true;
            }
        }
        if (waits) {
            wait(commands, images);
            for (const std::uint32_t image : hazard_images_) {
                hazards_[image] = 0;
            }
            hazard_images_.clear();
        }
        const auto mark = [this](const std::uint32_t image, const std::uint8_t hazard) {
            if (hazards_[image] == 0) {
                hazard_images_.push_back(image);
            }
            hazards_[image] |= hazard;
        };
        for (std::uint32_t index = 0; index < access.read_count; ++index) {
            mark(access.reads[index], hazard_read);
        }
        for (std::uint32_t index = 0; index < access.write_count; ++index) {
            mark(access.writes[index], hazard_written);
        }
        static_cast<void>(emit_dispatch(commands, dispatch, phase, direct));
        if (marks && pass_mark_ != nullptr) {
            pass_mark_(pass_mark_user_, commands, cache_.graph.dispatches[dispatch].slot);
        }
    }
}

void FrameGen::dispatches(const DkCmdBuf commands, const std::uint32_t phase, const RecordOptions& options) {
    const int direct = options.direct_slot >= 0 && options.direct_slot < static_cast<int>(slots) && outputs_
        ? options.direct_slot
        : -1;
    // The prepass alone: its own waves, whose barriers stand between its own
    // dispatches (skipping the later stages' dispatches out of the full
    // waves dropped a wave's barrier with its first dispatch).
    const bool prepass = options.prepass_only && phase < prepass_waves_.size();
    const std::vector<std::vector<backend::order::Step>>& order = prepass ? prepass_waves_ : waves_;
    const std::size_t whole = light_ ? light_plan_.kept : cache_.graph.dispatches.size();
    if ((!options.waves && !prepass) || phase >= order.size() || (!prepass && order[phase].size() != whole)) {
        record_graph_order(commands, phase, direct, options.pass_marks);
        return;
    }
    // opt_recorded: this phase's list, always the same commands (the
    // descriptors and uniforms it names are changed in place), recorded into
    // a buffer of its own the first time and called from then on. deko3d
    // aborts when it runs out of memory: only while there is plenty.
    if (options.recorded && !options.pass_marks) {
        if (recorded_.empty() && options.may_record) {
            recorded_ = std::vector<Recorded>(std::size_t{schedule_.cycle} * recorded_forms);
        }
        const std::size_t at = std::size_t{phase} * recorded_forms
            + (prepass ? 1U : direct < 0 ? 0U : 2U + static_cast<std::uint32_t>(direct));
        if (at < recorded_.size()) {
            Recorded& recorded = recorded_[at];
            if (recorded.list == 0 && recorded.buffer == nullptr && options.may_record
                && recorded.memory.create(device_, recorded_command_bytes,
                    DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
                DkCmdBufMaker maker;
                dkCmdBufMakerDefaults(&maker, device_);
                recorded.buffer = dkCmdBufCreate(&maker);
                if (recorded.buffer != nullptr) {
                    dkCmdBufAddMemory(recorded.buffer, recorded.memory.handle(), 0, recorded_command_bytes);
                    // It binds all it uses, whatever was bound before it.
                    forget_bound();
                    record_steps(recorded.buffer, order[phase], phase, direct, false);
                    recorded.list = dkCmdBufFinishList(recorded.buffer);
                    ++recorded_count_;
                }
            }
            if (recorded.list != 0) {
                dkCmdBufCallList(commands, recorded.list);
                forget_bound();
                return;
            }
        }
    }
    record_steps(commands, order[phase], phase, direct, options.pass_marks);
}

void FrameGen::record_steps(const DkCmdBuf commands, const std::vector<backend::order::Step>& steps,
    const std::uint32_t phase, const int direct, const bool marks) {
    for (const backend::order::Step& step : steps) {
        if (step.wait) {
            wait(commands, step.invalidate);
        }
        static_cast<void>(emit_dispatch(commands, step.dispatch, phase, direct));
        if (marks && pass_mark_ != nullptr) {
            pass_mark_(pass_mark_user_, commands, cache_.graph.dispatches[step.dispatch].slot);
        }
    }
}

bool FrameGen::generate_again(const DkCmdBuf commands, const std::uint32_t phase, const int direct_slot) {
    std::uint32_t first = 0;
    if (!generate_last_ || !backend::order::generate_tail(cache_.graph, phase, first)) {
        return false;
    }
    const int direct = direct_slot >= 0 && direct_slot < static_cast<int>(slots) && outputs_ ? direct_slot : -1;
    // After the chain's last dispatch: what was bound stays valid, and no
    // barrier is needed (every image the passes sample was done before
    // their first run; they store into other images than that run did).
    for (std::uint32_t dispatch = first; dispatch < cache_.graph.dispatches.size(); ++dispatch) {
        static_cast<void>(emit_dispatch(commands, dispatch, phase, direct));
    }
    return true;
}

void FrameGen::end(const DkCmdBuf commands) noexcept {
    dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
}

void FrameGen::end_for_present(const DkCmdBuf commands) noexcept {
    // renut_lsfg_present_light_barrier (646): the chain's dispatches done,
    // as between two waves; no drain of the command processor
    // (DkBarrier_Full) and no descriptor invalidation: the draws sample from
    // these same tables. Nor of the texture cache: the draws sample only the
    // generated frames, which nothing sampled since the submission's start
    // invalidated it (the check reads them back by copy, not by sampling).
    dkCmdBufBarrier(commands, DkBarrier_Primitives, 0);
}

bool FrameGen::advance() noexcept {
    phase_ = (phase_ + 1U) % schedule_.cycle;
    ++frames_since_reset_;
    return ready();
}

} // namespace lsfg::plugin::framegen
