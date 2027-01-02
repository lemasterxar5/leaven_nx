// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The window's textures stay NVN's. Their pool is the game's, usually
// CPU-inaccessible and compressible (Paper Mario's is 0xa1), so mapping its
// pages into deko3d would read compressed data through other compression
// tags. Instead the game's own NVN copies between the window textures and
// pitch-linear RGBA8 images in memory of the plugin's own, which deko3d maps
// as well: a capture image for the real frame and one output image per frame
// the runtime presents. The copies go through the 2D engine, which converts
// formats and scales.

#include "../nvn_api.hpp"
#include "frame_gen.hpp"
#include "window_images.hpp"

#include <deko3d.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace lsfg::plugin::framegen {

// NVN entry points the bridge needs, resolved by the hooks on the game's device.
struct NvnProcs {
    nvn::Device* device{};
    void* memory_pool_builder_set_defaults{};
    void* memory_pool_builder_set_device{};
    void* memory_pool_builder_set_storage{};
    void* memory_pool_builder_set_flags{};
    void* memory_pool_initialize{};
    void* memory_pool_finalize{};
    void* texture_builder_set_defaults{};
    void* texture_builder_set_device{};
    void* texture_builder_set_flags{};
    void* texture_builder_set_target{};
    void* texture_builder_set_format{};
    void* texture_builder_set_size_2d{};
    void* texture_builder_set_stride{};
    void* texture_builder_set_storage{};
    void* texture_initialize{};  // the game's own, not the hook
    void* texture_finalize{};
    void* command_buffer_initialize{};
    void* command_buffer_finalize{};
    void* command_buffer_add_command_memory{};
    void* command_buffer_add_control_memory{};
    void* command_buffer_begin_recording{};
    void* command_buffer_end_recording{};
    void* command_buffer_copy_texture_to_texture{};
    void* sync_initialize{};
    void* sync_finalize{};
    void* window_set_crop{};  // the game's own, not the hook
    // Only the image scaled once (opt_scale_once): without them, the draw.
    void* command_buffer_barrier{};
    void* texture_builder_get_storage_size{};
    void* texture_write_texels{};

    [[nodiscard]] bool complete() const noexcept;
};

struct CropRect {
    std::int32_t x{};
    std::int32_t y{};
    std::int32_t width{};
    std::int32_t height{};

    friend bool operator==(const CropRect&, const CropRect&) = default;
};

// An NVN object's storage. NVN's objects are opaque; these are larger than
// any of them.
struct alignas(16) NvnObject {
    std::array<std::byte, 0x200> bytes{};
    template <typename T>
    [[nodiscard]] T* as() noexcept {
        return reinterpret_cast<T*>(bytes.data());
    }
};

// How far the copies reach for a crop: past its far edges by a margin, in
// steps, at most the whole texture.
[[nodiscard]] std::uint32_t copy_extent(std::int32_t origin, std::int32_t size, std::uint32_t whole) noexcept;
// A crop whose copies reach exactly that far (copy_extent gives width and
// height back).
[[nodiscard]] CropRect crop_covering(std::uint32_t width, std::uint32_t height) noexcept;

class NvnBridge {
public:
    // One generated frame (x2 only) and the real one when Mako scales it: x3
    // and x4's two more full-window images were 7 MiB at 720p never used.
    static constexpr std::uint32_t max_outputs = 2;
    // A slot is a frame's capture and outputs. With one, the game's present
    // waited for the last frame's generation before its own frame could be
    // copied out (the copy would overwrite what the generation reads, and
    // the generation what the last presents read): the game's CPU and the
    // GPU took turns (Sifu docked, 51 real of 60, both at 60-70 %, the
    // plugin holding the present up to 26 ms). With two, a frame is
    // captured while the last one's generation is still on the GPU; the
    // presenter keeps one frame in flight per slot. The second costs one
    // capture and the outputs again (3.7 MB each at 720p), so it is made
    // only when the pool can spare it.
    static constexpr std::uint32_t max_slots = 2;
    static constexpr std::uint32_t max_window_textures = 10;
    // The game's own textures that it draws into in turn (several).
    static constexpr std::uint32_t max_sources = 3;
    static constexpr std::uint32_t nvn_format_rgba8 = 37;
    static constexpr std::uint32_t nvn_format_rgba8_srgb = 56;
    static constexpr std::uint32_t nvn_format_bgrx8 = 154;
    static constexpr std::uint32_t nvn_format_bgra8 = 155;
    static constexpr std::uint32_t nvn_format_bgra8_srgb = 157;  // after BGRX8's
    static constexpr std::uint32_t no_texture = ~0U;

    NvnBridge() noexcept = default;
    ~NvnBridge();
    NvnBridge(const NvnBridge&) = delete;
    NvnBridge& operator=(const NvnBridge&) = delete;

    // Shared images at the window's size, and the copies between them and
    // each window texture, recorded once. drawn: which of the textures the
    // game draws every frame into, when it does not get it back before the
    // frame's pair is out (virtual_window's shared one): then no image of
    // the window's size is made (from_drawn). in_place: the antialiasing works
    // on that texture, or on any of the window's when the game draws into
    // those (drawn as many as there are textures). More than one texture from
    // drawn on: the game draws into those in turn (several).
    [[nodiscard]] bool create(const NvnProcs& procs, DkDevice dk, std::uint32_t width, std::uint32_t height,
        const nvn::Texture* const* window_textures, std::uint32_t texture_count, CropRect crop, const char*& why, std::uint32_t format = 0,
        std::uint32_t outputs = max_outputs, std::uint32_t slots = 1, std::uint32_t scaled_width = 0,
        std::uint32_t scaled_height = 0, std::uint32_t drawn = no_texture, bool in_place = false) noexcept;
    void destroy() noexcept;

    [[nodiscard]] bool valid() const noexcept {
        return valid_;
    }
    [[nodiscard]] std::uint32_t slots() const noexcept {
        return slots_;
    }
    // The pool's bytes, all of it the plugin's (freed by create and destroy).
    // Its images' memory, for the pool to count as free: made again, the
    // bridge gives it back first.
    [[nodiscard]] void* storage() const noexcept {
        return storage_;
    }
    [[nodiscard]] std::size_t storage_bytes() const noexcept {
        return (storage_ != nullptr ? storage_size_ : 0U) + (control_ != nullptr ? control_bytes_ : 0U);
    }
    // What one slot takes, for a window of width x height and outputs. several:
    // the slots of a bridge that takes the frames from several textures, 0 for
    // any other.
    [[nodiscard]] static std::size_t slot_bytes(std::uint32_t width, std::uint32_t height, std::uint32_t outputs,
        std::uint32_t scaled_width = 0, std::uint32_t scaled_height = 0, bool from_drawn = false,
        bool in_place = false, std::uint32_t several = 0) noexcept;
    // Without a capture: the real frame goes to the window straight from the
    // texture the game drew it in, and the generator's input is that texture
    // scaled by NVN's filtered copy, straight into the generator's own
    // history (inputs, two images by turns, made here for NVN to write). One
    // copy of the window's size fewer each frame, and its image (8 MiB at
    // 1080p) not made; nor a copy of deko3d's from one to the other.
    [[nodiscard]] bool from_drawn() const noexcept {
        return drawn_ != no_texture;
    }
    // from_drawn in a window of the runtime's own (opt_few_copies), where the
    // game draws into its textures in turn. A frame's stays as it was until its
    // pair is out as long as there are more of them than slots. Each frame
    // takes the copies recorded for its slot and its texture (take).
    [[nodiscard]] bool several() const noexcept {
        return sources_ > 1U;
    }
    // The generator's history is here (input). With two slots a frame would
    // come over the one before the last while the last one's generation reads
    // it: NVN scales it into its slot's own image then, free until the
    // generated frame is drawn there, and the list takes it from that.
    [[nodiscard]] bool has_inputs() const noexcept {
        return from_drawn() && slots_ == 1U;
    }
    // several: the slot's next frame is in this texture, and the window shows
    // crop of it. at_crop: a generated frame that fits in the scaled image at
    // the crop's own size is drawn at that size (scaled_part_width, _height)
    // and copied as it is. The game's thread, with the slot's last frame out.
    [[nodiscard]] bool take(std::uint32_t slot, std::uint32_t texture, CropRect crop, bool at_crop) noexcept;
    [[nodiscard]] std::uint32_t scaled_part_width(const std::uint32_t slot) const noexcept {
        return several() ? taken(slot).part_width : scaled_width_;
    }
    [[nodiscard]] std::uint32_t scaled_part_height(const std::uint32_t slot) const noexcept {
        return several() ? taken(slot).part_height : scaled_height_;
    }
    // And it is smoothed where the game drew it (window_images.hpp), the
    // generator's input taken from there after. Alone, without a generator,
    // there are no images at all then.
    [[nodiscard]] bool in_place() const noexcept {
        return in_place_;
    }
    // A strip of one of the textures, as NVN reads it and as deko3d does
    // (WindowImages::note): the copy of it for the game's queue, where
    // deko3d's goes, and, once the GPU did both, what they say.
    static constexpr std::uint32_t strip_width = 64;
    static constexpr std::uint32_t strip_height = 128;
    static constexpr std::uint32_t strip_row = strip_width * 4U;
    [[nodiscard]] std::uint64_t strip_from(std::uint32_t texture, std::uint32_t x, std::uint32_t y) noexcept;
    [[nodiscard]] DkGpuAddr strip_address() const noexcept {
        return dkMemBlockGetGpuAddr(dk_memory_) + strips_offset_ + strip_row * strip_height;
    }
    [[nodiscard]] WindowImages::Seen strips_seen() const noexcept;
    // The generated frame at the generator's size, block-linear, one per
    // slot, scaled to the whole window by NVN's own filtered copy: in place
    // of a draw into the window-sized output and a copy of it. Block-linear,
    // as the filtered copy out of a pitch-linear image left every row one
    // colour (Batman). create() fails, refused, unless NVN is seen to lay the
    // image out as deko3d does. Alone (no Mako) it takes the place of the
    // window-sized output, which is not made (has_output).
    [[nodiscard]] static std::size_t scaled_bytes(std::uint32_t width, std::uint32_t height) noexcept;
    [[nodiscard]] bool scaled_ready() const noexcept {
        return scaled_ready_;
    }
    [[nodiscard]] bool scaled_refused() const noexcept {
        return scaled_refused_;
    }
    // A slot's window-sized images, the capture's among them: alone without
    // outputs, when the real frame goes back from it and nothing is generated
    // (the antialiasing by itself).
    [[nodiscard]] static constexpr std::uint32_t images_per_slot(const std::uint32_t outputs, const bool scaled) noexcept {
        return 1U + outputs - (scaled && outputs == 1U ? 1U : 0U);
    }
    [[nodiscard]] bool has_output(const std::uint32_t index) const noexcept {
        return index >= first_output_ && index < output_count_;
    }
    // What create() was asked for, ready or not.
    [[nodiscard]] std::uint32_t scaled_width() const noexcept {
        return scaled_width_;
    }
    [[nodiscard]] std::uint32_t scaled_height() const noexcept {
        return scaled_height_;
    }
    [[nodiscard]] const DkImage& scaled(std::uint32_t slot) const noexcept {
        return scaled_[slot].image;
    }
    // Whether the slot's generated frame is in its scaled image (present_from
    // and output_texel take it from there) or in its output.
    void show_scaled(std::uint32_t slot, bool on) noexcept {
        scaled_shown_[slot] = on && scaled_ready_;
    }
    [[nodiscard]] std::uint32_t width() const noexcept {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const noexcept {
        return height_;
    }
    // RGBA8 outputs, the format of Mako's own image: Mako can store the real
    // frame's output itself.
    [[nodiscard]] bool outputs_rgba8() const noexcept {
        return format_ == nvn_format_rgba8;
    }
    // BGRX8 or BGRA8 outputs: Mako stores through an RGBA8 view of the same
    // bytes (output_store), its channels in B, G, R order. deko3d's BGRX8
    // takes no shader stores; RGBA8, four bytes a texel as well, does.
    [[nodiscard]] bool outputs_bgr() const noexcept {
        return format_ == nvn_format_bgrx8 || format_ == nvn_format_bgra8;
    }
    // Bytes of each texel that show: a BGRX8 texel's fourth one shows
    // nothing (a copy may leave anything there).
    [[nodiscard]] std::uint32_t shown_bytes() const noexcept {
        return format_ == nvn_format_bgrx8 ? 0x00FFFFFFU : 0xFFFFFFFFU;
    }
    // The same for a window's format before the bridge is made (0 is RGBA8).
    [[nodiscard]] static constexpr bool rgba8_format(const std::uint32_t format) noexcept {
        return format == 0 || format == nvn_format_rgba8;
    }
    // Whether the antialiasing takes a window of this format, and in which
    // order its channels are: RGBA8, BGRX8 and BGRA8, and each one's sRGB,
    // whose bytes are the same.
    [[nodiscard]] static constexpr bool antialiased_format(const std::uint32_t format) noexcept {
        return rgba8_format(format) || format == nvn_format_rgba8_srgb || bgr_format(format);
    }
    [[nodiscard]] static constexpr bool bgr_format(const std::uint32_t format) noexcept {
        return format >= nvn_format_bgrx8 && format <= nvn_format_bgra8_srgb;
    }
    [[nodiscard]] bool bgr() const noexcept {
        return bgr_format(format_);
    }
    // The capture's first width x height pixels, all there is in this image:
    // its bytes as RGBA8, for a pass that samples them and stores over them.
    // False without a capture.
    [[nodiscard]] bool init_capture_part(
        std::uint32_t slot, std::uint32_t width, std::uint32_t height, DkImage& image) const noexcept;
    // Memory of the slot's that nothing reads from its capture until the
    // frame is upscaled or generated: an output's, or without any the scaled
    // image's. What it will be, before the bridge is made.
    [[nodiscard]] DkGpuAddr free_address(std::uint32_t slot) const noexcept;
    [[nodiscard]] std::size_t free_bytes() const noexcept {
        return free_bytes(width_, height_, output_count_, scaled_width_, scaled_height_);
    }
    [[nodiscard]] static std::size_t free_bytes(std::uint32_t width, std::uint32_t height, std::uint32_t outputs,
        std::uint32_t scaled_width, std::uint32_t scaled_height) noexcept;
    // Outputs made: the generated frame's, and the real one's with Mako.
    [[nodiscard]] std::uint32_t output_count() const noexcept {
        return output_count_;
    }
    [[nodiscard]] const CropRect& crop() const noexcept {
        return crop_;
    }
    // Copies recorded for another crop. back_width and back_height: what the
    // real frame's way back into the window reaches at the least, when it is
    // more than the crop (upscaled within its own image).
    [[nodiscard]] bool set_crop(
        CropRect crop, std::uint32_t back_width = 0, std::uint32_t back_height = 0) noexcept;
    // What the display shows of a window texture: the crop, or all of it
    // when there is none that fits.
    [[nodiscard]] CropRect shown_rect() const noexcept;

    // deko3d's views of the shared images, by slot. The capture is of the
    // window's size; from_drawn has none, but the two inputs.
    [[nodiscard]] const DkImage& capture(std::uint32_t slot) const noexcept {
        return captures_[slot].image;
    }
    static constexpr std::uint32_t input_count = 2;
    [[nodiscard]] const DkImage& input(const std::uint32_t index) const noexcept {
        return inputs_[index].image;
    }
    // An input's memory, free until this frame's is written (in_place).
    [[nodiscard]] DkGpuAddr input_address(const std::uint32_t index) const noexcept {
        return dkMemBlockGetGpuAddr(dk_memory_) + inputs_[index % input_count].offset;
    }
    // A texel of a capture or an output, read by the CPU (the pool is CPU
    // uncached): x, y in the image. 0 for a capture not kept.
    [[nodiscard]] std::uint32_t capture_texel(std::uint32_t slot, std::uint32_t x, std::uint32_t y) const noexcept {
        return from_drawn() ? 0U : texel(captures_[slot].offset, x, y);
    }
    [[nodiscard]] std::uint32_t output_texel(std::uint32_t slot, std::uint32_t index, std::uint32_t x,
        std::uint32_t y) const noexcept {
        if (index == 0 && scaled_shown_[slot]) {
            return scaled_texel(slot, x, y);
        }
        return has_output(index) ? texel(outputs_[slot][index].offset, x, y) : 0U;
    }
    [[nodiscard]] const DkImage& output(std::uint32_t slot, std::uint32_t index) const noexcept {
        return outputs_[slot][index].image;
    }
    // An output as an RGBA8 image that takes shader stores: the output itself
    // on an RGBA8 window, the RGBA8 view of its bytes on a BGRX8 or BGRA8 one.
    [[nodiscard]] const DkImage& output_store(std::uint32_t slot, std::uint32_t index) const noexcept {
        return outputs_bgr() ? outputs_[slot][index].store_image : outputs_[slot][index].image;
    }
    // Whether two of a slot's outputs hold the same bytes (those in mask of
    // each texel) on every row_step-th row, read by the CPU (the pool is CPU
    // uncached: aligned 8-byte loads).
    [[nodiscard]] bool outputs_same(std::uint32_t slot, std::uint32_t a, std::uint32_t b,
        std::uint32_t row_step, std::uint32_t mask) const noexcept;
    // An RGBA8 window's: an RGBA8 image laid out as its outputs are
    // (pitch-linear, their stride), at the start of memory, a block of
    // output_bytes() of the caller's. A draw into it writes the bytes the
    // same draw into an output does. False on another window.
    [[nodiscard]] std::uint32_t output_bytes() const noexcept;
    [[nodiscard]] bool init_like_output(DkImageLayout& layout, DkImage& image, DkMemBlock memory) const noexcept;
    // Whether output index of slot holds the bytes such an image at other
    // (its CPU address, uncached as the pool is) holds, as outputs_same
    // compares two outputs.
    [[nodiscard]] bool output_same_as(std::uint32_t slot, std::uint32_t index, const void* other,
        std::uint32_t row_step, std::uint32_t mask) const noexcept;

    // NVN command handles: window texture -> capture (the crop, unscaled, at
    // the capture's origin), output -> window texture (the whole texture).
    // Window textures the copies were recorded for (the window's, then the
    // game's own when the window is virtual).
    [[nodiscard]] std::uint32_t window_count() const noexcept {
        return window_count_;
    }
    // input: from_drawn, which of the inputs the copy goes into.
    [[nodiscard]] std::uint64_t capture_from(
        std::uint32_t texture, std::uint32_t slot, std::uint32_t input) const noexcept {
        if (several()) {
            return taken(slot).inputs[input % input_count];
        }
        return from_drawn() ? input_commands_[input % input_count] : capture_commands_[slot][texture];
    }
    [[nodiscard]] std::uint64_t present_from(std::uint32_t slot, std::uint32_t output, std::uint32_t texture) const noexcept {
        if (output == 0 && scaled_shown_[slot]) {
            return several() ? taken(slot).scaled[texture] : scaled_commands_[slot][texture];
        }
        return present_commands_[slot][output][texture];
    }
    // capture -> window texture, back into the game's crop: the real frame
    // as NVN copied it out, with no deko3d step in between. from_drawn: from
    // the game's own texture.
    [[nodiscard]] std::uint64_t restore_from(std::uint32_t slot, std::uint32_t texture) const noexcept {
        return several() ? taken(slot).restore[texture] : restore_commands_[slot][texture];
    }

    // Fenced after the slot's capture.
    [[nodiscard]] nvn::Sync* sync(std::uint32_t slot) noexcept {
        return syncs_[slot].as<nvn::Sync>();
    }

private:
    struct Shared {
        NvnObject texture;
        DkImageLayout layout{};
        DkImage image{};
        // BGRX8 and BGRA8: the same bytes as an RGBA8 image (output_store).
        DkImageLayout store_layout{};
        DkImage store_image{};
        std::uint32_t offset{};
        bool nvn_ready{};
    };

    // several: the copies of a slot's frames drawn in one of the textures, for
    // a crop. In two halves by turns, as record() has them: when one is
    // recorded again what it was last used for is done, as the capture of a
    // later frame of the same slot was.
    struct Copies {
        std::array<NvnObject, 2> commands;
        std::array<bool, 2> ready{};
        std::uint32_t turn{};
        CropRect crop{};
        bool at_crop{};
        std::uint32_t part_width{};
        std::uint32_t part_height{};
        std::array<std::uint64_t, 2> inputs{};
        std::array<std::uint64_t, max_window_textures> restore{};
        std::array<std::uint64_t, max_window_textures> scaled{};
    };
    [[nodiscard]] const Copies& taken(const std::uint32_t slot) const noexcept {
        return copies_[slot][taken_[slot]];
    }
    [[nodiscard]] bool record_copies(std::uint32_t slot, std::uint32_t source) noexcept;

    [[nodiscard]] bool record() noexcept;
    void record_scaled(void* commands, std::uint32_t slot, std::uint32_t texture, CropRect to) noexcept;
    [[nodiscard]] bool make_scaled() noexcept;
    [[nodiscard]] bool make_strip() noexcept;
    [[nodiscard]] std::uint32_t scaled_texel(std::uint32_t slot, std::uint32_t x, std::uint32_t y) const noexcept;
    [[nodiscard]] std::uint32_t texel(std::uint32_t offset, std::uint32_t x, std::uint32_t y) const noexcept {
        if (storage_ == nullptr || x >= width_ || y >= height_) {
            return 0;
        }
        return static_cast<const volatile std::uint32_t*>(storage_)[(offset + std::uint64_t{y} * stride_ + x * 4U) / 4U];
    }

    NvnProcs procs_{};
    DkDevice dk_{};
    void* storage_{};
    // The NVN format of the shared images: the window's, so the copies
    // between them convert nothing (RGBA8 into a window of format 154
    // copied nothing in Batman).
    std::uint32_t format_{nvn_format_rgba8};
    std::size_t storage_size_{};
    DkMemBlock dk_memory_{};
    NvnObject pool_;
    bool pool_ready_{};
    // One, or by turns two (record).
    std::array<NvnObject, 2> commands_;
    std::array<bool, 2> commands_ready_{};
    std::uint32_t turn_{};
    void* control_{};
    std::uint32_t command_bytes_{};
    std::uint32_t control_bytes_{};
    std::array<NvnObject, max_slots> syncs_{};
    std::array<bool, max_slots> sync_ready_{};
    std::array<Shared, max_slots> captures_{};
    std::array<std::array<Shared, max_outputs>, max_slots> outputs_{};
    std::array<const nvn::Texture*, max_window_textures> window_{};
    std::uint32_t window_count_{};
    std::array<std::array<std::uint64_t, max_window_textures>, max_slots> capture_commands_{};
    std::array<std::array<std::array<std::uint64_t, max_window_textures>, max_outputs>, max_slots> present_commands_{};
    std::array<std::array<std::uint64_t, max_window_textures>, max_slots> restore_commands_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint32_t stride_{};
    std::uint32_t output_count_{};
    std::uint32_t slots_{1};
    CropRect crop_{};
    // What the copies cover: the crop and a margin, so a game drawing at a
    // lower resolution copies less (rounded, so they are not recorded again
    // at every crop).
    std::uint32_t copy_width_{};
    std::uint32_t copy_height_{};
    std::uint32_t back_width_{};
    std::uint32_t back_height_{};
    std::array<Shared, max_slots> scaled_{};
    // from_drawn: the generator's history, laid out as the scaled images.
    std::array<Shared, input_count> inputs_{};
    std::array<std::uint64_t, input_count> input_commands_{};
    std::array<std::array<std::uint64_t, max_window_textures>, max_slots> scaled_commands_{};
    std::array<bool, max_slots> scaled_shown_{};
    std::uint32_t scaled_width_{};
    std::uint32_t scaled_height_{};
    std::uint32_t scaled_gobs_{};
    bool scaled_ready_{};
    bool scaled_refused_{};
    std::uint32_t first_output_{};
    std::uint32_t drawn_{no_texture};
    std::uint32_t sources_{};
    std::array<std::array<Copies, max_sources>, max_slots> copies_{};
    std::array<std::uint32_t, max_slots> taken_{};
    bool in_place_{};
    // in_place: both strips, NVN's first, and the commands of its copy, made
    // again each time.
    std::uint32_t strips_offset_{};
    Shared strip_;
    NvnObject strip_commands_;
    bool strip_commands_ready_{};
    bool valid_{};
};

} // namespace lsfg::plugin::framegen
