// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "preview.hpp"

#include <lsfg/common/language.hpp>
#include <lsfg/common/policy.hpp>

#include <depth_frag_dksh.h>
#include <scene_frag_dksh.h>
#include <scene_vert_dksh.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>

namespace leaven::console {
namespace {

namespace protocol = lsfg::protocol;
namespace scene = app::scene;
using lsfg::language::english;
using lsfg::language::format;
using lsfg::plugin::framegen::Before;
using lsfg::plugin::framegen::RecordOptions;
using lsfg::plugin::framegen::Rect;

constexpr double game_frame = 1.0 / 30.0;
constexpr std::uint32_t region = 0x100;
static_assert(sizeof(scene::Uniforms) <= region);

[[nodiscard]] constexpr DkVtxAttribState attribute(const std::size_t offset, const DkVtxAttribSize size,
    const DkVtxAttribType type) noexcept {
    DkVtxAttribState out{};
    out.offset = static_cast<std::uint32_t>(offset) & 0x3FFFU;
    out.size = size;
    out.type = type;
    return out;
}

constexpr std::array<DkVtxAttribState, 5> attributes{
    attribute(offsetof(scene::Vertex, position), DkVtxAttribSize_3x32, DkVtxAttribType_Float),
    attribute(offsetof(scene::Vertex, normal), DkVtxAttribSize_3x32, DkVtxAttribType_Float),
    attribute(offsetof(scene::Vertex, uv), DkVtxAttribSize_2x32, DkVtxAttribType_Float),
    attribute(offsetof(scene::Vertex, material), DkVtxAttribSize_1x32, DkVtxAttribType_Float),
    attribute(offsetof(scene::Vertex, colour), DkVtxAttribSize_4x8, DkVtxAttribType_Unorm),
};

[[nodiscard]] bool has(const protocol::ControlBlock& settings, const std::uint32_t option) noexcept {
    return (settings.optimizations & option) != 0;
}

[[nodiscard]] bool same_upscale(const protocol::UpscaleSettings& a, const protocol::UpscaleSettings& b) noexcept {
    return a.filter == b.filter && a.sharpness_milli == b.sharpness_milli && a.flat_milli == b.flat_milli
        && a.smooth_edges == b.smooth_edges && a.fp16 == b.fp16;
}

// What the example of the antialiasing shows: with it off, SMAA.
[[nodiscard]] protocol::Antialiasing smoothing(const protocol::ControlBlock& settings) noexcept {
    return settings.antialiasing == protocol::Antialiasing::fxaa ? protocol::Antialiasing::fxaa : protocol::Antialiasing::smaa;
}

// The examples that need nothing of the generator.
[[nodiscard]] bool still(const app::Example example) noexcept {
    return example == app::Example::upscaler || example == app::Example::antialiasing;
}

[[nodiscard]] Rect whole(const std::uint32_t width, const std::uint32_t height) noexcept {
    return {0, 0, width, height};
}

} // namespace

Preview::~Preview() {
    loader_.wait();
    loading_.reset();
    // Neither queue may still read what goes now.
    drop_images();
}

bool Preview::create() {
    mesh_ = scene::build();
    const auto size = static_cast<std::uint32_t>(mesh_.vertices.size() * sizeof(scene::Vertex));
    if (!program_.create(gpu_.device(), {scene_vert_dksh, scene_vert_dksh_size}, {scene_frag_dksh, scene_frag_dksh_size})
        || !depth_only_.create(gpu_.device(), {scene_vert_dksh, scene_vert_dksh_size}, {depth_frag_dksh, depth_frag_dksh_size})
        || !vertices_.create(gpu_.device(), size, shared_memory)
        || !uniforms_.create(gpu_.device(), region * scene::draws, shared_memory)) {
        return false;
    }
    std::memcpy(vertices_.cpu(), mesh_.vertices.data(), size);
    // Only where each part is was still needed.
    std::vector<scene::Vertex>{}.swap(mesh_.vertices);
    return true;
}

std::unique_ptr<Preview::Depth> Preview::make_depth(const std::uint32_t width, const std::uint32_t height) const {
    auto out = std::make_unique<Depth>();
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, gpu_.device());
    maker.flags = DkImageFlags_UsageRender | DkImageFlags_HwCompression;
    maker.format = DkImageFormat_Z24S8;
    maker.dimensions[0] = width;
    maker.dimensions[1] = height;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    if (!out->memory.create(gpu_.device(), static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout)),
            DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)) {
        return nullptr;
    }
    dkImageInitialize(&out->image, &layout, out->memory.handle(), 0);
    return out;
}

void Preview::drop_images() {
    gpu_.idle();
    screen_.idle();
    screen_.clear_pictures();
    working_ = false;
    for (Moment& each : ring_) {
        // In place: an image does not move.
        std::destroy_at(&each);
        std::construct_at(&each);
    }
    low_.reset();
    small_.reset();
    smoother_.reset();
    depth_.reset();
    low_depth_.reset();
    width_ = 0;
    height_ = 0;
    shown_ = finished_ = real_ = -1;
    state_.ready = false;
}

bool Preview::make_images(const bool docked) {
    drop_images();
    docked_ = docked;
    const std::uint32_t width = docked ? 1920U : 1280U;
    const std::uint32_t height = docked ? 1080U : 720U;
    const DkDevice device = gpu_.device();
    std::uint32_t place = 0;
    for (Moment& each : ring_) {
        for (OwnImage* const image : {&each.real, &each.other, &each.made}) {
            if (!image->create(device, width, height)) {
                drop_images();
                return false;
            }
            screen_.set_picture(place++, image->image());
        }
    }
    // A common size for a game that cannot reach the screen's.
    low_ = std::make_unique<OwnImage>();
    if (!low_->create(device, width * 2U / 3U, height * 2U / 3U)) {
        drop_images();
        return false;
    }
    depth_ = make_depth(width, height);
    low_depth_ = make_depth(width * 2U / 3U, height * 2U / 3U);
    if (depth_ == nullptr || low_depth_ == nullptr) {
        drop_images();
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void Preview::release() {
    loader_.wait();
    loading_.reset();
    drop_images();
    generator_.reset();
    times_.clear();
    no_room_ = false;
}

Preview::GenConfig Preview::wanted_config() const noexcept {
    const protocol::ControlBlock& settings = ask_.settings;
    const std::uint32_t lines = lsfg::policy::generator_max_height(ask_.docked, ask_.docked ? settings.height_docked : 0U,
        ask_.docked ? 0U : settings.height_handheld, settings.max_height);
    const lsfg::policy::Extent size
        = lsfg::policy::generator_extent({ask_.docked ? 1920U : 1280U, ask_.docked ? 1080U : 720U}, lines);
    GenConfig config;
    config.width = size.width;
    config.height = size.height;
    config.flow_denominator = settings.flow_denominator;
    config.performance = settings.preset == protocol::QualityPreset::performance;
    config.sampler_base_level = has(settings, protocol::opt_sampler_base_level);
    config.light = has(settings, protocol::opt_light);
    config.agree = config.light && has(settings, protocol::opt_agree);
    config.compute_wait = has(settings, protocol::opt_compute_wait);
    return config;
}

// The generator for the settings asked for, made in a thread: it reads the
// shaders from the card. The one before works until it is there.
void Preview::look_after_generator() {
    if (loading_ != nullptr && !loader_.busy()) {
        loader_.wait();
        const bool good = !loader_.failed() && loading_->failure().empty();
        if (good) {
            gpu_.idle();
            generator_ = std::move(loading_);
            small_ = std::make_unique<OwnImage>();
            if (!small_->create(gpu_.device(), loading_config_.width, loading_config_.height)) {
                small_.reset();
            }
            failed_ = false;
            problem_.clear();
            restart();
        } else {
            failed_ = true;
            failed_config_ = loading_config_;
            problem_ = loading_->failure().find("no shader cache") != std::string::npos
                ? english("Prepare the shaders to see the generated frames here")
                : loader_.failed() ? english("There is not enough memory for the generated frames")
                                   : format(english("This cannot be shown here: %s"), loading_->failure().c_str());
            loading_.reset();
            gpu_.idle();
            generator_.reset();
            restart();
        }
    }
    if (still(ask_.example) || loading_ != nullptr) {
        return;
    }
    const GenConfig config = wanted_config();
    if (!read_again_ && ((generator_ != nullptr && generator_->config() == config) || (failed_ && failed_config_ == config))) {
        return;
    }
    read_again_ = false;
    loading_ = std::make_unique<FrameGen>();
    loading_config_ = config;
    FrameGen* const generator = loading_.get();
    const DkDevice device = gpu_.device();
    if (!loader_.start([generator, device, config] { static_cast<void>(generator->create(device, config)); })) {
        loading_.reset();
        failed_ = true;
        failed_config_ = config;
        problem_ = format(english("This cannot be shown here: %s"), "no thread for it");
    }
}

bool Preview::restarts(const app::PreviewAsk& was, const app::PreviewAsk& now) const noexcept {
    if (was.example != now.example || was.docked != now.docked) {
        return true;
    }
    if (!now.frozen) {
        return false;
    }
    // Stopped, nothing new comes by itself.
    return was.view.yaw != now.view.yaw || was.view.pitch != now.view.pitch
        || !same_upscale(was.settings.upscale_docked, now.settings.upscale_docked)
        || smoothing(was.settings) != smoothing(now.settings)
        || has(was.settings, protocol::opt_scale_once) != has(now.settings, protocol::opt_scale_once);
}

// From here on everything is made again: the moment after the one on the
// screen, or that same one when it is stopped.
void Preview::restart() {
    if (width_ == 0) {
        return;
    }
    if (working_) {
        gpu_.wait_current();
        working_ = false;
    }
    first_time_ = shown_ < 0 ? 2.0 : moment(shown_).time + (running_.frozen ? 0.0 : game_frame);
    first_number_ = shown_ + 1;
    finished_ = shown_;
    real_ = shown_;
    warming_ = 0;
    times_.clear();
    if (generator_ != nullptr) {
        generator_->reset();
        warming_ = generator_->warmup_frames();
    }
}

void Preview::draw_scene(const DkCmdBuf commands, const OwnImage& target, const DkImage& depth, const double time,
    app::Mat4& clip) noexcept {
    const auto width = static_cast<float>(target.width());
    const auto height = static_cast<float>(target.height());
    const scene::Frame frame = scene::at(time, width, height, running_.view);
    clip = frame.to_clip;

    DkImageView colour_view;
    DkImageView depth_view;
    dkImageViewDefaults(&colour_view, &target.image());
    dkImageViewDefaults(&depth_view, &depth);
    dkCmdBufBindRenderTarget(commands, &colour_view, &depth_view);
    const DkViewport viewport{0.0F, 0.0F, width, height, 0.0F, 1.0F};
    dkCmdBufSetViewports(commands, 0, &viewport, 1);
    const DkScissor scissor{0, 0, target.width(), target.height()};
    dkCmdBufSetScissors(commands, 0, &scissor, 1);
    dkCmdBufClearColorFloat(commands, 0, DkColorMask_RGBA, 0.5F, 0.7F, 0.9F, 1.0F);
    dkCmdBufClearDepthStencil(commands, true, 1.0F, 0xFF, 0);

    DkRasterizerState rasterizer;
    dkRasterizerStateDefaults(&rasterizer);
    rasterizer.cullMode = DkFace_None;
    DkColorState colour;
    dkColorStateDefaults(&colour);
    DkColorWriteState write;
    dkColorWriteStateDefaults(&write);
    DkDepthStencilState test;
    dkDepthStencilStateDefaults(&test);
    test.depthTestEnable = true;
    test.depthWriteEnable = true;
    test.depthCompareOp = DkCompareOp_Lequal;
    dkCmdBufBindRasterizerState(commands, &rasterizer);
    dkCmdBufBindColorState(commands, &colour);
    dkCmdBufBindDepthStencilState(commands, &test);

    dkCmdBufBindVtxAttribState(commands, attributes.data(), attributes.size());
    const DkVtxBufferState stride{sizeof(scene::Vertex), 0};
    dkCmdBufBindVtxBufferState(commands, &stride, 1);
    dkCmdBufBindVtxBuffer(commands, 0, vertices_.gpu(), dkMemBlockGetSize(vertices_.handle()));
    // Twice: how far everything is, and then the colour of what is seen.
    for (const bool only_depth : {true, false}) {
        const Program& program = only_depth ? depth_only_ : program_;
        const DkShader* const shaders[] = {&program.vertex, &program.fragment};
        dkCmdBufBindShaders(commands, DkStageFlag_GraphicsMask, shaders, 2);
        dkColorWriteStateSetMask(&write, 0, only_depth ? 0U : static_cast<std::uint32_t>(DkColorMask_RGBA));
        dkCmdBufBindColorWriteState(commands, &write);
        for (std::uint32_t part = 0; part < scene::draws; ++part) {
            const DkGpuAddr address = uniforms_.gpu() + part * region;
            dkCmdBufBindUniformBuffer(commands, DkStage_Vertex, 0, address, region);
            dkCmdBufBindUniformBuffer(commands, DkStage_Fragment, 0, address, region);
            dkCmdBufPushConstants(commands, address, region, 0, sizeof(scene::Uniforms), &frame.parts[part]);
            dkCmdBufDraw(commands, DkPrimitive_Triangles, mesh_.parts[part].count, 1, mesh_.parts[part].first, 0);
        }
    }
    dkCmdBufBarrier(commands, DkBarrier_Fragments, 0);
    dkCmdBufDiscardDepthStencil(commands);
}

void Preview::finish_job() {
    if (!working_ || !gpu_.current_done()) {
        return;
    }
    working_ = false;
    if (!job_finishes_) {
        return;
    }
    ++finished_;
    const std::uint64_t start = gpu_.timestamp_ns(job_ * 2U);
    const std::uint64_t end = gpu_.timestamp_ns(job_ * 2U + 1U);
    if (still(running_.example) || moment(finished_).generated) {
        if (times_.size() >= 15U) {
            times_.erase(times_.begin());
        }
        times_.push_back(static_cast<float>(end - start) / 1'000'000.0F);
    }
}

void Preview::start_job() {
    if (working_ || width_ == 0) {
        return;
    }
    const std::int64_t number = finished_ + 1;
    // Stopped: the moment on the screen is all there is to make.
    if (running_.frozen && number > first_number_) {
        return;
    }
    Moment& now = moment(number);
    if (shown_ >= 0 && number - shown_ >= static_cast<std::int64_t>(moments)) {
        return;
    }
    job_ = (job_ + 1U) % 64U;
    const auto time_of = [this](const std::int64_t which) {
        return first_time_ + static_cast<double>(which - first_number_) * game_frame;
    };

    if (running_.example == app::Example::upscaler) {
        if (!free(now)) {
            return;
        }
        const DkCmdBuf commands = gpu_.begin();
        now.time = time_of(number);
        now.example = running_.example;
        draw_scene(commands, *low_, low_depth_->image, now.time, now.real_clip);
        now.made_clip = now.real_clip;
        now.generated = false;
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        gpu_.draw(commands, low_->image(), whole(low_->width(), low_->height()), low_->width(), low_->height(),
            now.other.image(), width_, height_);
        dkCmdBufBarrier(commands, DkBarrier_Full, 0);
        gpu_.timestamp(commands, job_ * 2U);
        const protocol::UpscaleSettings& how = running_.settings.upscale_docked;
        gpu_.upscale(commands, how.filter, how.fp16 != 0, how.smooth_edges != 0, low_->image(),
            whole(low_->width(), low_->height()), low_->width(), low_->height(), now.made.image(), width_, height_,
            static_cast<float>(how.sharpness_milli) / 1000.0F, static_cast<float>(how.flat_milli) / 1000.0F);
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        gpu_.timestamp(commands, job_ * 2U + 1U);
        gpu_.submit(false);
        real_ = number;
        working_ = true;
        job_finishes_ = true;
        return;
    }

    if (running_.example == app::Example::antialiasing) {
        const protocol::Antialiasing kind = smoothing(running_.settings);
        if (!free(now)) {
            return;
        }
        if (smoother_ == nullptr || smoother_->kind() != kind) {
            gpu_.idle();
            smoother_ = std::make_unique<lsfg::plugin::framegen::Antialias>();
            if (!smoother_->create(gpu_.device(), kind, lsfg::plugin::framegen::aa::own_bytes(kind, width_, height_))) {
                smoother_.reset();
                return;
            }
        }
        const DkCmdBuf commands = gpu_.begin();
        now.time = time_of(number);
        now.example = running_.example;
        draw_scene(commands, now.other, depth_->image, now.time, now.real_clip);
        now.made_clip = now.real_clip;
        now.generated = false;
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        gpu_.blit(commands, now.other.image(), whole(width_, height_), now.made.image(), whole(width_, height_));
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        gpu_.timestamp(commands, job_ * 2U);
        static_cast<void>(gpu_.antialias(commands, *smoother_, now.made.image(), width_, height_, width_, false));
        dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
        gpu_.timestamp(commands, job_ * 2U + 1U);
        gpu_.submit(false);
        real_ = number;
        working_ = true;
        job_finishes_ = true;
        return;
    }

    // The frame the generator has to see: this moment's own while it has
    // none (and some before it, for a generator that just started), the next
    // one's after that.
    FrameGen* const generator = generator_.get();
    const bool own = real_ < number;
    Moment& fed = own ? now : moment(number + 1);
    if (!free(fed) || !free(now)) {
        return;
    }
    double time = time_of(own ? number : number + 1);
    if (own && warming_ > 1U) {
        time -= static_cast<double>(warming_ - 1U) * game_frame;
    }
    const DkCmdBuf commands = gpu_.begin();
    if (!own && running_.example == app::Example::generated) {
        draw_scene(commands, now.other, depth_->image, now.time + 0.5 * game_frame, now.made_clip);
    } else if (!own) {
        now.made_clip = scene::at(now.time + 0.5 * game_frame, static_cast<float>(width_), static_cast<float>(height_),
            running_.view).to_clip;
    }
    draw_scene(commands, fed.real, depth_->image, time, fed.real_clip);
    fed.time = time;
    now.example = running_.example;
    now.generated = false;
    dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
    gpu_.timestamp(commands, job_ * 2U);
    if (generator != nullptr) {
        // As the presenter records a frame.
        const GenConfig& config = generator->config();
        const bool scale_once = has(running_.settings, protocol::opt_scale_once) && small_ != nullptr;
        gpu_.blit(commands, fed.real.image(), whole(width_, height_), generator->input(), whole(config.width, config.height));
        const std::uint32_t phase = generator->phase();
        generator->begin(commands, Before::copy);
        gpu_.tables_replaced();
        RecordOptions record;
        record.waves = has(running_.settings, protocol::opt_waves);
        generator->dispatches(commands, phase, record);
        if (generator->advance() && !own) {
            const Rect made = whole(config.width, config.height);
            if (generator->light()) {
                generator->end_for_present(commands);
                if (scale_once) {
                    gpu_.draw_light(commands, generator->light_draw(phase, 0.5F), small_->image(), config.width, config.height);
                    dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
                    gpu_.blit(commands, small_->image(), made, now.made.image(), whole(width_, height_));
                } else {
                    gpu_.draw_light(commands, generator->light_draw(phase, 0.5F), now.made.image(), width_, height_);
                }
            } else if (scale_once) {
                generator->end(commands);
                gpu_.blit(commands, generator->generated(0), made, now.made.image(), whole(width_, height_));
            } else {
                generator->end_for_present(commands);
                gpu_.draw_bound(commands, generator->present_texture(0), made, config.width, config.height,
                    now.made.image(), width_, height_);
            }
            now.generated = true;
        }
    }
    dkCmdBufBarrier(commands, DkBarrier_Full, DkInvalidateFlags_Image);
    gpu_.timestamp(commands, job_ * 2U + 1U);
    gpu_.submit(false);
    working_ = true;
    job_finishes_ = !own;
    if (!own) {
        real_ = number + 1;
    } else if (warming_ > 1U) {
        --warming_;
    } else {
        warming_ = 0;
        real_ = number;
    }
}

void Preview::show() {
    state_.width = width_;
    state_.height = height_;
    const bool generates = !still(running_.example);
    state_.loading = generates && loading_ != nullptr;
    state_.problem = generates && failed_ ? problem_ : std::string{};
    if (shown_ < 0) {
        state_.ready = false;
        return;
    }
    Moment& now = moment(shown_);
    now.last_seen = screen_.frames();
    const auto place = static_cast<std::uint32_t>(static_cast<std::size_t>(shown_) % moments) * 3U;
    // As it was made: the example can be another one since.
    const bool upscaler = still(now.example);
    const bool between = half_ != 0;
    // Without a generated one the game's own frame stays.
    const bool made = upscaler || (between && now.generated);
    const bool drawn = upscaler || (between && now.example == app::Example::generated);
    screen_.show(app::textures::without, place + (drawn ? 1U : 0U));
    screen_.show(app::textures::with, place + (made ? 2U : 0U));
    state_.ready = true;
    state_.generated = now.generated;
    state_.to_clip = between && !upscaler ? now.made_clip : now.real_clip;
    state_.game_width = low_->width();
    state_.game_height = low_->height();
    if (generator_ != nullptr) {
        state_.made_width = generator_->config().width;
        state_.made_height = generator_->config().height;
    }
    if (!times_.empty()) {
        std::vector<float> sorted = times_;
        std::sort(sorted.begin(), sorted.end());
        (still(running_.example) ? state_.upscale_ms : state_.generate_ms) = sorted[sorted.size() / 2U];
    }
}

void Preview::update(const unsigned ticks) {
    finish_job();
    if (!ask_.wanted) {
        return;
    }
    if (width_ == 0 || docked_ != ask_.docked) {
        // Once for each size: asking again gives the same answer.
        if (no_room_ && docked_ == ask_.docked) {
            return;
        }
        no_room_ = !make_images(ask_.docked);
        if (no_room_) {
            state_.problem = english("There is not enough memory for the example");
            return;
        }
        running_ = ask_;
        half_ = 0;
        restart();
    } else {
        const app::PreviewAsk was = running_;
        running_ = ask_;
        if (restarts(was, ask_)) {
            restart();
        }
    }
    look_after_generator();
    finish_job();

    const auto next = [this] {
        if (finished_ > shown_) {
            ++shown_;
            half_ = 0;
        }
    };
    if (running_.frozen) {
        // On the moment between two frames, made with the settings of now.
        if (first_number_ > shown_ && finished_ >= first_number_) {
            shown_ = first_number_;
        }
        half_ = 1;
    } else if (shown_ < 0) {
        next();
    } else {
        for (unsigned tick = 0; tick < std::min(ticks, 4U); ++tick) {
            if (half_ == 0) {
                half_ = 1;
                // The upscaler's own example generates nothing, nor the antialiasing's.
                if (!still(moment(shown_).example)) {
                    ++seen_;
                    generated_ += moment(shown_).generated ? 1U : 0U;
                }
            } else {
                next();
            }
        }
    }
    start_job();
    show();
}

} // namespace leaven::console
