// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The deko3d side of the runtime: a device on the game's borrowed nvdrv
// session, a graphics queue, command memory in fenced slices, and the passes
// the presenter records besides the chain: copies, the present draw and the
// upscalers.

#include "antialias.hpp"
#include "frame_gen.hpp"

#include <lsfg/common/error.hpp>
#include <lsfg/common/protocol.hpp>

#include <deko3d.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace lsfg::plugin::framegen {

class Within;

struct Rect {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
};

class Gpu {
public:
    // One frame's commands are recorded while at most the one before runs
    // (the next is recorded once its presents are done): two slices, not
    // renut's four, and 512 KiB less.
    static constexpr std::uint32_t slices = 2;
    // A frame's commands take under 8 KiB: the dispatches' jobs go into the
    // queue's own memory (below), not here. The app's scenes take more, and
    // it asks for it (create).
    static constexpr std::uint32_t usual_slice = 64U * 1024U;
    // The queue's ring of compute jobs (QMD and constants, 1 KiB each):
    // deko3d waits for the GPU to be idle and invalidates the constant cache
    // each time it wraps. deko3d's default.
    static constexpr std::uint32_t compute_job_slots = 128;
    // The queue's own command memory, where deko3d writes each job (about
    // 0.9 KiB a dispatch, 88 KiB a frame of the whole chain, 38 of the light
    // form), signalling a fence every sixteenth and kicking the GPU off past
    // the threshold, which a frame does not reach.
    static constexpr std::uint32_t queue_command_memory = 256U * 1024U;
    static constexpr std::uint32_t queue_flush_threshold = queue_command_memory / 2U;

    Gpu() noexcept = default;
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    // What it takes of the game's memory, a piece at a time: the queue's
    // work memory (scratch and jobs) and command memory, the slices, the
    // programs' code, and the tables and deko3d's own objects.
    static constexpr std::array<std::uint32_t, 5> pieces{
        queue_scratch_per_warp * 128U + compute_job_slots * 1024U + (16U << 10U), queue_command_memory + (8U << 10U),
        slices * usual_slice + (8U << 10U), 176U << 10U, 64U << 10U};

    // slice: the command memory of one frame.
    [[nodiscard]] ErrorCode create(std::uint32_t slice = usual_slice) noexcept;
    [[nodiscard]] bool valid() const noexcept {
        return device_ != nullptr && (queue_ != nullptr || released_);
    }
    // The queue's GPU channel, given back to the game (its video decoder
    // could not open NVDEC's while it existed) and taken again: the device
    // and every block stay. Submits do nothing while it is given back.
    void release_queue() noexcept;
    [[nodiscard]] bool restore_queue() noexcept;
    [[nodiscard]] bool queue_released() const noexcept {
        return released_;
    }
    [[nodiscard]] DkDevice device() const noexcept {
        return device_;
    }
    [[nodiscard]] bool fp16_available() const noexcept {
        return fp16_valid_;
    }

    // Opens the next slice of command memory, waiting for its last use.
    DkCmdBuf begin() noexcept;
    // Submits what was recorded since begin() and flushes. wait blocks until
    // the GPU finished it.
    void submit(bool wait) noexcept;
    // Waits for everything submitted.
    void idle() noexcept;
    // Whether the last submit's fence has signaled, without waiting.
    [[nodiscard]] bool current_done() noexcept {
        return !fence_used_[current_] || dkFenceWait(&fences_[current_], 0) == DkResult_Success;
    }
        // Waits (bounded) for the last submit's fence.
    void wait_current() noexcept {
        if (fence_used_[current_]) {
            wait_fence(fences_[current_]);
        }
    }
        [[nodiscard]] bool timed_out() const noexcept {
        return timed_out_;
    }
    // After a wait ran out of time: whether everything submitted has run
    // since, without waiting. Then the GPU was slow, not stuck, and
    // timed_out() is false again.
    [[nodiscard]] bool caught_up() noexcept;

    // The 2D engine: an unfiltered blit at the same size (renut_lsfg_blit_copies),
    // filtered when the sizes differ. Not for compressed targets.
    void blit(DkCmdBuf commands, const DkImage& src, Rect from, const DkImage& dst, Rect to) noexcept;
    // The copy engine (the form before renut_lsfg_blit_copies).
    void copy(DkCmdBuf commands, const DkImage& src, const DkImage& dst, std::uint32_t width,
        std::uint32_t height) noexcept;
    // The 3D engine: src's rectangle into the whole of dst, any format, any
    // compression, filtered when scaled.
    void draw(DkCmdBuf commands, const DkImage& src, Rect from, std::uint32_t src_width, std::uint32_t src_height,
        const DkImage& dst, std::uint32_t dst_width, std::uint32_t dst_height) noexcept;
    // The same draw sampling texture, a handle into the descriptor tables
    // bound now (the chain's): no tables bound, no descriptor invalidated.
    void draw_bound(DkCmdBuf commands, DkResHandle texture, Rect from, std::uint32_t src_width,
        std::uint32_t src_height, const DkImage& dst, std::uint32_t dst_width, std::uint32_t dst_height) noexcept;
    // The generated frame of LSFG's light form, drawn from the chain's tables
    // into the whole of dst (FrameGen::light_draw), after the small draw that
    // looks for the agreed motion when it has one.
    void draw_light(DkCmdBuf commands, const LightDraw& light, const DkImage& dst, std::uint32_t dst_width,
        std::uint32_t dst_height) noexcept;
    // The chain bound its own tables since: the next draw or upscale binds
    // the runtime's again and invalidates the descriptor caches.
    void tables_replaced() noexcept {
        tables_ = Tables::other;
    }
    // Mako, FP16 Mako, FSR 1 or bilinear from src's crop into the whole of
    // dst (an RGBA8 load/store image), and into also as well when given
    // (another RGBA8 image of dst's size: the real frame's output), its
    // channels in B, G, R order with also_bgr (the RGBA8 view of a BGRX8 or
    // BGRA8 one). edges: "Smooth edges" (Mako and FSR 1; FP32: it goes
    // before fp16).
    void upscale(DkCmdBuf commands, protocol::UpscaleFilter filter, bool fp16, bool edges, const DkImage& src,
        Rect crop, std::uint32_t src_width, std::uint32_t src_height, const DkImage& dst, std::uint32_t dst_width,
        std::uint32_t dst_height, float sharpness, float flat, const DkImage* also = nullptr,
        bool also_bgr = false) noexcept;
    // The same over the texture the picture is in (an RGBA8 image that takes
    // shader stores): from its crop into its first width columns and height
    // rows, neither less than the crop's. Nothing else in the list may be
    // writing it; everything after waits for a full barrier with the image
    // cache invalidated, the caller's. False, nothing recorded, when the
    // picture is where that cannot be done.
    [[nodiscard]] bool upscale_within(DkCmdBuf commands, Within& own, protocol::UpscaleFilter filter, bool fp16,
        bool edges, const DkImage& window, std::uint32_t window_width, std::uint32_t window_height, Rect crop,
        std::uint32_t width, std::uint32_t height, float sharpness, float flat) noexcept;
    // Whether a pass asked to smooth edges does: not bilinear's, and not when
    // there was no memory for the marks.
    [[nodiscard]] bool smooths_edges(const protocol::UpscaleFilter filter) const noexcept {
        return filter != protocol::UpscaleFilter::bilinear
            && marks_refused_.load(std::memory_order_relaxed) == ~0U;
    }

    // FXAA or SMAA 1x of a finished picture, in place: an RGBA8 image that
    // takes shader stores, of height rows and no more (bgr: its channels are
    // in B, G, R order), the picture the first width columns of its across
    // ones, and past them, if there are more, what go_on() leaves there.
    // first and second: memory nothing needs until the barrier after it, for
    // its marks and list. Everything after waits for a full barrier with the
    // image cache invalidated, the caller's. False, nothing recorded, when
    // they do not fit there.
    [[nodiscard]] bool antialias(DkCmdBuf commands, Antialias& filter, const DkImage& picture, std::uint32_t width,
        std::uint32_t height, std::uint32_t across, bool bgr, aa::Scratch first = {},
        aa::Scratch second = {}) noexcept;
    // An image's column before edge over the columns from edge on, which a
    // pass reading past a picture that ends there finds as it would the edge
    // of a texture. The caller's barrier after it.
    static void go_on(DkCmdBuf commands, const DkImage& image, std::uint32_t edge, std::uint32_t columns,
        std::uint32_t rows) noexcept;

    // A GPU timestamp into report slot index (renut_lsfg_profile).
    void timestamp(DkCmdBuf commands, std::uint32_t index) noexcept;
    [[nodiscard]] std::uint64_t timestamp_ns(std::uint32_t index) const noexcept;
    static constexpr std::uint32_t timestamp_slots = 512;

private:
    void wait_fence(DkFence& fence) noexcept;
    bool timed_out_{};
    [[nodiscard]] std::uint32_t next_descriptor() noexcept;
    void bind_tables(DkCmdBuf commands) noexcept;
    void draw_states(DkCmdBuf commands, DkResHandle texture, Rect from, std::uint32_t src_width,
        std::uint32_t src_height, const DkImage& dst, std::uint32_t dst_width, std::uint32_t dst_height) noexcept;
    // One triangle over the whole of dst with this fragment shader, its
    // uniform (binding 0) and textures (from binding 0).
    void draw_whole(DkCmdBuf commands, const DkShader& fragment, const void* params, std::uint32_t params_size,
        const DkResHandle* textures, std::uint32_t texture_count, const DkImage& dst, std::uint32_t dst_width,
        std::uint32_t dst_height) noexcept;
    // Which descriptor tables the list being recorded has bound: none yet
    // (deko3d invalidated the descriptor caches when its submission
    // started), the runtime's, or another's (the chain's).
    enum class Tables : std::uint8_t { none, own, other };
    Tables tables_{};
    // Mako's parameters in its own uniform region: as the submitted lists
    // left them, and as the list being recorded pushed them. The same ones
    // again are not pushed (they stay in the buffer).
    struct Pushed {
        std::array<std::uint8_t, 256> bytes{};
        std::uint32_t size{};
    };
    Pushed upscale_buffer_;
    Pushed upscale_list_;

    [[nodiscard]] bool create_queue() noexcept;
    DkDevice device_{};
    DkQueue queue_{};
    bool released_{};
    DkCmdBuf commands_{};
    Block command_memory_;
    std::array<DkFence, slices> fences_{};
    std::array<bool, slices> fence_used_{};
    std::uint32_t slice_size_{};
    std::uint32_t slice_{};
    std::uint32_t current_{};

    Block code_;
    DkShader present_vertex_{};
    DkShader present_fragment_{};
    DkShader light_fragment_{};
    DkShader agree_fragment_{};
    DkShader light_agree_fragment_{};
    DkShader mako_{};
    DkShader mako_flat_{};
    DkShader mako_marks_{};
    DkShader mako_flat_marks_{};
    DkShader mako_edges_{};
    DkShader mako_fp16_{};
    DkShader fsr1_{};
    DkShader fsr1_marks_{};
    DkShader fsr1_edges_{};
    DkShader bilinear_{};
    bool fp16_valid_{};

    static constexpr std::uint32_t descriptor_count = 64;
    Block image_descriptors_;
    Block sampler_descriptors_;
    Block uniforms_;
    Block timestamps_;
    // What upscaling takes with these settings: a walk down the crop, or a
    // pass pixel by pixel in groups of 8 x 8; and after it "Smooth edges".
    struct Passes {
        const DkShader* shader{};
        const DkShader* then{};
        bool walk{};
        bool smooth{};
    };
    [[nodiscard]] Passes passes_for(protocol::UpscaleFilter filter, bool fp16, bool edges, float flat,
        std::uint32_t marks_bytes) noexcept;
    // What "Smooth edges" writes down between its two passes.
    [[nodiscard]] bool marks_fit(std::uint32_t bytes) noexcept;
    std::unique_ptr<Block> marks_;
    std::uint32_t marks_bytes_{};
    std::atomic<std::uint32_t> marks_refused_{~0U};  // the size there was no memory for
    std::uint32_t next_descriptor_{};
};

} // namespace lsfg::plugin::framegen
