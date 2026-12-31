// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The live example: the street drawn as a game would at 30 fps, with the
// plugin's own generator and upscalers run on it (runtime/plugin/source/
// framegen), so what is seen is what a game gets.

#include "program.hpp"
#include "screen.hpp"
#include "worker.hpp"

#include "../../../../runtime/plugin/source/framegen/gpu.hpp"
#include "../app/host.hpp"
#include "../app/scene.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace leaven::console {

class Preview {
public:
    Preview(lsfg::plugin::framegen::Gpu& gpu, Screen& screen) noexcept : gpu_(gpu), screen_(screen) {}
    ~Preview();
    Preview(const Preview&) = delete;
    Preview& operator=(const Preview&) = delete;

    [[nodiscard]] bool create();
    void ask(const app::PreviewAsk& ask) noexcept {
        ask_ = ask;
    }
    // Once in each frame of the screen: ticks sixtieths of a second went by.
    void update(unsigned ticks);
    [[nodiscard]] const app::PreviewState& state() const noexcept {
        return state_;
    }
    // The game's frames shown so far, and how many had their generated one.
    [[nodiscard]] unsigned seen() const noexcept {
        return seen_;
    }
    [[nodiscard]] unsigned generated() const noexcept {
        return generated_;
    }
    // Gives back the memory it can do without: before the shaders are made.
    void release();
    // The shaders on the card are others now: reads them again.
    void read_again() noexcept {
        failed_ = false;
        read_again_ = true;
    }

private:
    using GenConfig = lsfg::plugin::framegen::GenConfig;
    using FrameGen = lsfg::plugin::framegen::FrameGen;
    using OwnImage = lsfg::plugin::framegen::OwnImage;

    // One of the game's frames and what goes with it. The picture made for
    // the moment between it and the next one is in made.
    struct Moment {
        OwnImage real;   // the frame itself
        OwnImage other;  // the same moment as made, really drawn; or stretched
        OwnImage made;   // generated, or upscaled
        app::Mat4 real_clip{};
        app::Mat4 made_clip{};
        double time{};
        app::Example example{};
        bool generated{};
        std::uint64_t last_seen{};  // the last frame of the screen it was in
    };
    static constexpr std::size_t moments = 4;

    [[nodiscard]] bool make_images(bool docked);
    void drop_images();
    void draw_scene(DkCmdBuf commands, const OwnImage& target, const DkImage& depth, double time, app::Mat4& clip) noexcept;
    void look_after_generator();
    void finish_job();
    void start_job();
    void restart();
    void show();
    [[nodiscard]] GenConfig wanted_config() const noexcept;
    [[nodiscard]] bool restarts(const app::PreviewAsk& was, const app::PreviewAsk& now) const noexcept;
    [[nodiscard]] Moment& moment(const std::int64_t number) noexcept {
        return ring_[static_cast<std::size_t>(number) % moments];
    }
    [[nodiscard]] bool free(const Moment& moment) const noexcept {
        return screen_.frames() >= moment.last_seen + Screen::in_flight;
    }

    lsfg::plugin::framegen::Gpu& gpu_;
    Screen& screen_;
    app::PreviewAsk ask_{};
    app::PreviewAsk running_{};
    app::PreviewState state_{};

    app::scene::Mesh mesh_;
    Program program_;
    Program depth_only_;
    Block vertices_;
    Block uniforms_;

    // The pictures' size: a TV's or the console's screen.
    bool docked_{};
    bool no_room_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::array<Moment, moments> ring_{};
    std::unique_ptr<OwnImage> low_;     // the game's picture before the upscaler
    std::unique_ptr<OwnImage> small_;   // the generated one before it is scaled
    struct Depth {
        Block memory;
        DkImage image{};
    };
    std::unique_ptr<lsfg::plugin::framegen::Antialias> smoother_;
    std::unique_ptr<Depth> depth_;
    std::unique_ptr<Depth> low_depth_;
    [[nodiscard]] std::unique_ptr<Depth> make_depth(std::uint32_t width, std::uint32_t height) const;

    std::unique_ptr<FrameGen> generator_;
    std::unique_ptr<FrameGen> loading_;
    GenConfig loading_config_{};
    Worker loader_;
    bool failed_{};
    bool read_again_{};
    GenConfig failed_config_{};
    std::string problem_;

    // Moments by number: shown is on the screen, finished the last one with
    // everything made, real_ the last with its own frame drawn.
    std::int64_t shown_{-1};
    std::int64_t finished_{-1};
    std::int64_t real_{-1};
    unsigned half_{};       // 0: the frame itself; 1: the moment after it
    unsigned warming_{};    // frames the generator still has to see first
    double first_time_{2.0};
    std::int64_t first_number_{};
    bool working_{};
    bool job_finishes_{};
    std::uint32_t job_{};
    std::vector<float> times_;
    unsigned seen_{};
    unsigned generated_{};
};

} // namespace leaven::console
