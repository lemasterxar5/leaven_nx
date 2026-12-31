// Copyright 2026 leaven_nx contributors
// Copyright 2026 ChanseyIsTheBest (renut_nx_ultimate_base), lemasterxar5 (blacklight_reswitch)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// renut's FrameGen (lsfg_present.cpp, after colosia-nx and Cemu-nx's
// DKFrameGenerator) on lsfg-nx's backend: the history and generated images are
// RGBA8 images of its own, the real frame is blitted into the history image of
// the phase, the chain's dispatches run, and the generated frames are read out.
// N generated frames per real one (x2, x3, x4) share one prepass, and with
// waves the whole chain still takes 41 barriers.

#include <lsfg/backend/binding.hpp>
#include <lsfg/backend/cache_load.hpp>
#include <lsfg/backend/layout.hpp>
#include <lsfg/backend/light.hpp>
#include <lsfg/backend/order.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/error.hpp>
#include <lsfg/common/image_graph.hpp>

#include <deko3d.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lsfg::plugin::framegen {

// Scratch (local memory) each warp gets on the queue. The LSFG shaders the
// prepare app makes and the plugin's own ask for 2 KiB, every one of them
// (the shader compiler's room for calls and branches); deko3d sets aside this
// times every warp of the GPU (128), so 64 KiB took 8 MiB of the game's
// memory where 256 KiB does. A shader that needs more is refused.
inline constexpr std::uint32_t queue_scratch_per_warp = 2U << 10U;

// A deko3d memory block that frees itself.
class Block {
public:
    Block() noexcept = default;
    ~Block();
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;

    [[nodiscard]] bool create(DkDevice device, std::uint32_t size, std::uint32_t flags) noexcept;
    [[nodiscard]] DkMemBlock handle() const noexcept {
        return block_;
    }
    [[nodiscard]] void* cpu() const noexcept;
    [[nodiscard]] DkGpuAddr gpu() const noexcept;

private:
    DkMemBlock block_{};
};

// An image of the plugin's own, in the blocks that waste the fewest rows
// under it (block_linear::tightest_gobs).
class OwnImage {
public:
    // What it takes, the memory's alignment included.
    [[nodiscard]] static std::size_t bytes(
        std::uint32_t width, std::uint32_t height, std::uint32_t bytes_per_texel = 4) noexcept;
    // memory_bytes() of an RGBA8 one not made yet.
    [[nodiscard]] static std::size_t usable_bytes(std::uint32_t width, std::uint32_t height) noexcept;
    [[nodiscard]] bool create(DkDevice device, std::uint32_t width, std::uint32_t height,
        DkImageFormat format = DkImageFormat_RGBA8_Unorm) noexcept;

    [[nodiscard]] const DkImage& image() const noexcept {
        return image_;
    }
    [[nodiscard]] std::uint32_t width() const noexcept {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }
    // Its memory, for what may write there while nothing needs the image.
    [[nodiscard]] DkGpuAddr memory() const noexcept {
        return memory_.gpu();
    }
    [[nodiscard]] std::size_t memory_bytes() const noexcept {
        return static_cast<std::size_t>(dkImageLayoutGetSize(&layout_));
    }

private:
    Block memory_;
    DkImageLayout layout_{};
    DkImage image_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
};

struct GenConfig {
    std::uint32_t width{};
    std::uint32_t height{};
    // As asked for: the chain runs at policy::flow_fraction of it.
    std::uint32_t flow_denominator{4};
    bool performance{true};
    std::uint32_t generated_frames{1};
    // renut_lsfg_sampler_base_level (A/B 647): no mip filtering.
    bool sampler_base_level{};
    // LSFG's light form (opt_light); the whole chain when it is refused
    // (FrameGen::light).
    bool light{};
    // Less ghosting with it (opt_agree, FrameGen::agree).
    bool agree{};
    // The waits between waves from the compute engine (opt_compute_wait).
    bool compute_wait{};
    // The history images are the caller's: none are made here, and nothing
    // runs before set_history().
    bool outside_history{};

    friend bool operator==(const GenConfig&, const GenConfig&) = default;
};

// How one frame's chain is recorded.
struct RecordOptions {
    bool waves{};          // renut_lsfg_waves
    int direct_slot{-1};   // renut_lsfg_direct_out: the present slot the last passes store into
    bool pass_marks{};     // renut_lsfg_profile_passes
    // renut_lsfg_skip_unshown (648): the prepass alone, for a frame whose
    // generated frames nobody will see (its own waves; the whole chain when
    // the prepass alone would not leave the next frames the same).
    bool prepass_only{};
    // opt_recorded: the phase's list called, once it was recorded; it is the
    // first time, when may_record (the memory for it is there).
    bool recorded{};
    bool may_record{};
};

// The draw that ends the light form (Gpu::draw_light): textures in the
// chain's tables, and the shaders' uniform. With agreed_image the small draw
// goes before it, into that image: from the two frames' brightness and the
// motion field, the motion they agree on, which the last draw samples too.
struct LightDraw {
    DkResHandle before{};
    DkResHandle now{};
    DkResHandle motion{};
    backend::light::Draw params{};
    const DkImage* agreed_image{};
    std::uint32_t agreed_width{};
    std::uint32_t agreed_height{};
    DkResHandle luma_before{};
    DkResHandle luma_now{};
    DkResHandle agreed{};
};

// The sampler the runtime's draws sample with: linear, clamped to the edge.
inline void describe_present_sampler(DkSampler& sampler) noexcept {
    dkSamplerDefaults(&sampler);
    sampler.minFilter = DkFilter_Linear;
    sampler.magFilter = DkFilter_Linear;
    for (DkWrapMode& mode : sampler.wrapMode) {
        mode = DkWrapMode_ClampToEdge;
    }
}

// What ran in the command list before the chain's begin().
enum class Before : std::uint8_t {
    nothing,  // the chain is the list's first work: deko3d invalidated every cache at the submission
    copy,     // the 2D engine wrote the input: wait
    tables,   // the runtime's own descriptor tables were bound (Mako, a draw): wait, descriptor caches
    compute,  // Mako's dispatch wrote the input, its tables bound: wait as between waves, descriptor caches
    check,    // renut_lsfg_check's second run: everything, the texture cache and the L2 too
};

class FrameGen {
public:
    static constexpr std::uint32_t slots = 2;  // the present's two slots

    FrameGen() noexcept = default;
    ~FrameGen();
    FrameGen(const FrameGen&) = delete;
    FrameGen& operator=(const FrameGen&) = delete;

    // Reads the shader cache (the shared folder first, then leaven_nx's
    // own) and builds everything the chain needs at this size.
    [[nodiscard]] ErrorCode create(DkDevice device, const GenConfig& config);

    [[nodiscard]] const std::string& failure() const noexcept {
        return failure_;
    }
    [[nodiscard]] const std::string& cache_directory() const noexcept {
        return cache_directory_;
    }
    [[nodiscard]] const GenConfig& config() const noexcept {
        return config_;
    }

    // renut_lsfg_direct_out: the images the last passes store into, per slot
    // and generated frame, in place of the generator's own. RGBA8 at the
    // generator's size. False leaves the generator's own images.
    [[nodiscard]] bool set_outputs(const std::array<std::array<const DkImage*, 3>, slots>& images) noexcept;
    [[nodiscard]] bool direct_outputs() const noexcept {
        return outputs_;
    }

    // renut_lsfg_draw_into_history: the history images are the caller's
    // (RGBA8 at the generator's size). The chain starts again.
    [[nodiscard]] bool set_history(const DkImage* first, const DkImage* second) noexcept;
    [[nodiscard]] bool external_history() const noexcept {
        return external_[0] != nullptr;
    }

    [[nodiscard]] const DkImage& input() const noexcept {
        return history(phase_);
    }
    // The generator's own image under input(), null when it is the caller's:
    // until the real frame goes into it, nothing reads what its memory has.
    [[nodiscard]] const OwnImage* own_input() const noexcept {
        return external_history() ? nullptr : history_[input_index()].get();
    }
    [[nodiscard]] std::uint32_t input_index() const noexcept {
        return phase_ % graph::history_image_count;
    }
    [[nodiscard]] const DkImage& history(std::uint32_t index) const noexcept;
    [[nodiscard]] const DkImage& generated(std::uint32_t index) const noexcept;
    // The images of generated frames it has: none in the light form.
    [[nodiscard]] std::uint32_t generated_count() const noexcept {
        return static_cast<std::uint32_t>(generated_.size());
    }
    // The generated frames it makes a turn, each in an output of the bridge:
    // the light form's too, which has no image of its own.
    [[nodiscard]] std::uint32_t frames_made() const noexcept {
        return light_ ? 1U : generated_count();
    }
    // Whether it runs LSFG's light form: the chain ends at the motion field
    // and light_draw() draws the generated frame from it.
    [[nodiscard]] bool light() const noexcept {
        return light_;
    }
    // Whether that draw looks for the motion the real frames agree on.
    [[nodiscard]] bool agree() const noexcept {
        return agree_;
    }
    // The draw for the frame whose dispatches were recorded at this phase.
    [[nodiscard]] LightDraw light_draw(std::uint32_t phase, float timestamp) const noexcept;
    // Lists recorded once so far (opt_recorded), and what one more takes of
    // the pool at most.
    [[nodiscard]] std::uint32_t recorded_lists() const noexcept {
        return recorded_count_;
    }
    static constexpr std::size_t recorded_list_bytes = 48U << 10U;
    [[nodiscard]] std::uint32_t phase() const noexcept {
        return phase_;
    }
    [[nodiscard]] bool has_waves() const noexcept {
        return !waves_.empty();
    }
    [[nodiscard]] std::uint32_t barriers_per_frame(bool waves) const noexcept {
        return waves && has_waves() ? wave_waits_ : graph_waits_;
    }

    void reset() noexcept {
        frames_since_reset_ = 0;
    }
    [[nodiscard]] bool ready() const noexcept {
        return frames_since_reset_ > schedule_.warmup_frames;
    }
    // What advance() will return for the frame being recorded.
    [[nodiscard]] bool ready_after_advance() const noexcept {
        return frames_since_reset_ + 1U > schedule_.warmup_frames;
    }
    // The frames it has to be given before the first good one.
    [[nodiscard]] std::uint32_t warmup_frames() const noexcept {
        return schedule_.warmup_frames;
    }
    [[nodiscard]] bool has_prepass_order() const noexcept {
        return !prepass_waves_.empty();
    }

    // The generated frame as a texture in the chain's own tables, sampled as
    // the runtime's draw samples it: the present's draw reads it with no
    // change of tables after the chain.
    [[nodiscard]] DkResHandle present_texture(std::uint32_t index) const noexcept;

    // A frame's chain: begin, dispatches for phase(), end, then advance (true
    // once the generated frames are valid).
    void begin(DkCmdBuf commands, Before before) noexcept;
    void dispatches(DkCmdBuf commands, std::uint32_t phase, const RecordOptions& options);
    // Everything after waits for the chain: the check's read-backs and runs.
    void end(DkCmdBuf commands) noexcept;
    // The present's draws after it: they wait for the chain and sample its
    // images, in the chain's tables still.
    void end_for_present(DkCmdBuf commands) noexcept;
    // renut_lsfg_direct_out's check: the generate passes of phase once more,
    // right after that phase's dispatches, into the slot's outputs or, with
    // -1, the generator's own images. They close the chain and store the
    // generated frames alone (order::generate_tail), so they sample what
    // they sampled in it and store the same texels. Only when
    // generate_last(); false, recording nothing, otherwise.
    [[nodiscard]] bool generate_again(DkCmdBuf commands, std::uint32_t phase, int direct_slot);
    [[nodiscard]] bool generate_last() const noexcept {
        return generate_last_;
    }
    [[nodiscard]] bool advance() noexcept;

    // The generated frame index's timestamp, its place between the two real
    // frames (graph::constant_buffer: 0.5 for x2), pushed into its uniform in
    // the list when it changes (the steady pace's): the dispatches after it
    // read it, the chains before it on the GPU kept theirs. Recorded before
    // dispatches().
    void push_timestamp(DkCmdBuf commands, std::uint32_t index, float timestamp) noexcept;
    [[nodiscard]] float default_timestamp(std::uint32_t index) const noexcept;

    using PassMark = void (*)(void* user, DkCmdBuf commands, std::uint32_t chain_slot);
    void set_pass_mark(PassMark mark, void* user) noexcept {
        pass_mark_ = mark;
        pass_mark_user_ = user;
    }

private:
    [[nodiscard]] ErrorCode fail(ErrorCode code, std::string why);
    // The tables: the chain's descriptors, one per slot and generated frame
    // for the images the last passes may store into directly, each generated
    // frame as the present's draw samples it, and those of less ghosting (the
    // brightness's second image, sampled and stored, and the agreed motion).
    static constexpr std::uint32_t agree_descriptors = 3;
    [[nodiscard]] std::uint32_t descriptor_count() const noexcept {
        return image_descriptors_ + (slots + 1U) * graph::max_generated_frames + agree_descriptors;
    }
    [[nodiscard]] std::uint32_t agree_descriptor(const std::uint32_t index) const noexcept {
        return image_descriptors_ + (slots + 1U) * graph::max_generated_frames + index;
    }
    // Every dispatch before it done; images: and the texture cache dropped.
    void wait(DkCmdBuf commands, bool images) const noexcept;
    [[nodiscard]] bool emit_dispatch(DkCmdBuf commands, std::uint32_t dispatch, std::uint32_t phase, int direct);
    void record_graph_order(DkCmdBuf commands, std::uint32_t phase, int direct, bool marks);
    void record_steps(DkCmdBuf commands, const std::vector<backend::order::Step>& steps, std::uint32_t phase,
        int direct, bool marks);
    // Nothing known of what the list has bound: the next dispatch binds all
    // it uses.
    void forget_bound() noexcept;

    // One phase's list of dispatches, recorded once (opt_recorded): the
    // whole chain into its own image or into one of the slots' outputs, or
    // the prepass alone.
    static constexpr std::uint32_t recorded_forms = 2U + slots;
    static constexpr std::uint32_t recorded_command_bytes = 4096;
    struct Recorded {
        DkCmdBuf buffer{};
        DkCmdList list{};
        Block memory;
    };

    DkDevice device_{};
    GenConfig config_{};
    graph::Config graph_config_{};
    cache::Loaded cache_;
    backend::Schedule schedule_;
    backend::Plan plan_;
    backend::DescriptorLayout layout_;
    // The light form's plan: which dispatches it leaves out and the images
    // the rest use. light_ false: the whole chain, no skip.
    backend::light::Plan light_plan_;
    bool light_{};
    // Less ghosting: the brightness (light_plan_.luma) goes by turns into its
    // own image and this other one, so that the last frame's is still there.
    bool agree_{};
    DkImage luma_other_{};
    DkImage agreed_{};
    Block code_;
    Block image_memory_;
    Block image_set_;
    Block sampler_set_;
    Block uniforms_;
    std::vector<DkShader> shaders_;
    std::vector<DkImage> images_;
    std::vector<const DkImage*> chain_;
    std::array<std::unique_ptr<OwnImage>, 2> history_;
    std::array<const DkImage*, 2> external_{};
    std::vector<std::unique_ptr<OwnImage>> generated_;
    std::vector<std::uint8_t> hazards_;
    std::vector<std::uint32_t> hazard_images_;
    // What the last dispatch since begin() bound: a bind of the same is a
    // control command (16 bytes, read at submit) that changes nothing.
    const DkShader* bound_shader_{};
    std::array<DkResHandle, backend::max_texture_slots> bound_textures_{};
    std::array<DkResHandle, backend::max_storage_slots> bound_storages_{};
    std::uint32_t bound_texture_slots_{};
    std::uint32_t bound_storage_slots_{};
    std::uint32_t bound_uniform_slot_{~0U};
    DkGpuAddr bound_uniform_{};
    // What each generated frame's uniform holds as its timestamp.
    std::array<float, graph::max_generated_frames> timestamps_{};
    std::vector<std::vector<backend::order::Step>> waves_;
    std::vector<std::vector<backend::order::Step>> prepass_waves_;
    std::vector<Recorded> recorded_;  // by phase and form, made at the first
    std::uint32_t recorded_count_{};
    std::uint32_t graph_waits_{};
    std::uint32_t wave_waits_{};
    std::uint32_t image_descriptors_{};
    std::uint32_t phase_{};
    std::uint32_t frames_since_reset_{};
    bool outputs_{};
    // Every phase ends with the generate passes (generate_again).
    bool generate_last_{};
    PassMark pass_mark_{};
    void* pass_mark_user_{};
    std::string failure_;
    std::string cache_directory_;
};

} // namespace lsfg::plugin::framegen
