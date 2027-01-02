// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the pages ask of the machine they run on. The console answers in
// source/console; a PC can answer with made up games to draw the pages.

#include "canvas.hpp"
#include "community.hpp"
#include "maths.hpp"
#include "options.hpp"
#include "release.hpp"
#include "scene.hpp"

#include <lsfg/common/start_guard.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace leaven::app {

using lsfg::start_guard::Kept;

struct Input {
    // Pressed since the last frame; the arrows also come again when held.
    bool up{}, down{}, left{}, right{};
    bool a{}, b{}, x{}, y{};
    bool l{}, r{}, zl{}, zr{};
    bool plus{}, minus{};
    float turn_x{}, turn_y{};  // the right stick, from -1 to 1
    // A finger that came and went without moving, and one that moves.
    bool tapped{};
    bool touching{};
    float touch_x{}, touch_y{};
    float dragged{};
    float seconds{1.0F / 60.0F};
};

struct Game {
    std::uint64_t id{};
    std::string name;
    Texture icon{textures::none};
    bool generating{};  // Frame Generation is on in it
    bool upscaling{};
    bool smoothing{};   // its Antialiasing is on, which needs no Frame Generation
    bool open{};        // it is the one suspended behind this app
    Kept kept{};        // why the plugin stays out of it, if it does
    std::uint64_t grown{};  // frames generated in it
};

// Whether everything needed is on the card.
struct Health {
    bool saltynx{};
    bool saltynx_running{};
    bool plugin{};
    bool plugin_on{};  // SaltyNX loads it
    bool overlay{};
    bool log{};        // SaltyNX's, which every game's start waits for
    bool dll{};
    std::string dll_version;  // "3.2.2"; empty when it does not say
    unsigned prepared{};      // shader configurations on the card
    bool full_memory{true};   // not opened from the album
    bool safe_start{true};    // a game that closes as it opens starts without the plugin
    bool update_check{true};  // a new version is looked for when the app opens

    static constexpr unsigned configurations = 8;
    static constexpr const char* tested_dll = "3.2.2";
};

struct ShaderWork {
    enum class State : std::uint8_t { idle, running, done, failed };
    State state{};
    unsigned prepared{};       // finished configurations
    unsigned configurations{Health::configurations};
    unsigned modules{};        // compiled of the one being made
    unsigned modules_each{25};
    std::string doing;
    std::string problem;
};

struct UpdateWork {
    enum class State : std::uint8_t { idle, checking, current, available, downloading, installing, done, failed };
    State state{};
    std::optional<Release> release;
    std::uint64_t received{};
    std::uint64_t total{};
    bool other_saltynx{};  // after installing: the package's SaltyNX is another and was left out
    bool restart{};        // after installing: SaltyNX changed, and starts with the console
    std::string problem;
};

struct CommunityWork {
    enum class State : std::uint8_t { idle, looking, ready, failed };
    State state{};
    std::shared_ptr<const std::vector<SharedProfile>> list;  // the last one that came
    std::string problem;
};

// What the 3D preview has to show.
struct PreviewAsk {
    bool wanted{};
    Example example{Example::motion};
    bool docked{};
    protocol::ControlBlock settings{};
    scene::View view{};
    bool frozen{};  // on a generated frame
};

struct PreviewState {
    bool ready{};       // textures::with has a picture
    bool loading{};
    bool generated{};   // the generated frames in it are the real thing
    std::string problem;  // why there are none
    unsigned width{}, height{};              // the screen it plays at
    unsigned made_width{}, made_height{};    // the generated frame's size
    unsigned game_width{}, game_height{};    // the upscaler's input
    float generate_ms{};
    float upscale_ms{};
    Mat4 to_clip{};  // where the model's points are in the picture shown
};

class Host {
public:
    Host() = default;
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    virtual ~Host() = default;

    [[nodiscard]] virtual const char* version() const = 0;
    [[nodiscard]] virtual bool docked() const = 0;

    // The language chosen, by its code; empty: the console's.
    [[nodiscard]] virtual std::string language() const = 0;
    // Shows everything in it from now on, the overlay too; false when it
    // could not be kept.
    [[nodiscard]] virtual bool speak(std::string_view code) = 0;

    [[nodiscard]] virtual const Health& health() const = 0;
    virtual void look_again() = 0;  // health and games
    // The plugin in every game.
    [[nodiscard]] virtual bool turn_plugin(bool on) = 0;
    [[nodiscard]] virtual bool turn_log(bool on) = 0;
    [[nodiscard]] virtual bool turn_safe_start(bool on) = 0;
    [[nodiscard]] virtual bool turn_update_check(bool on) = 0;

    [[nodiscard]] virtual const std::vector<Game>& games() const = 0;
    [[nodiscard]] virtual bool games_loading() const = 0;

    // A game's profile; false when it is there and cannot be read.
    [[nodiscard]] virtual bool load(std::uint64_t id, Values& out) = 0;
    [[nodiscard]] virtual bool save(std::uint64_t id, const Values& values) = 0;
    [[nodiscard]] virtual bool forget(std::uint64_t id) = 0;
    // The plugin is in the game again from its next start.
    [[nodiscard]] virtual bool try_again(std::uint64_t id) = 0;

    // The profiles of other players.
    virtual void look_community() = 0;
    [[nodiscard]] virtual CommunityWork community_work() = 0;
    // The game's own, as it is shared; empty when nothing in it is the player's.
    [[nodiscard]] virtual std::string packed(std::uint64_t id) = 0;
    // One of theirs in the place of the game's, which is kept aside.
    [[nodiscard]] virtual bool use(std::uint64_t id, const SharedProfile& shared) = 0;
    [[nodiscard]] virtual bool kept_aside(std::uint64_t id) = 0;
    [[nodiscard]] virtual bool bring_back(std::uint64_t id) = 0;

    virtual void prepare_shaders() = 0;
    virtual void stop_shaders() = 0;
    [[nodiscard]] virtual ShaderWork shader_work() = 0;

    virtual void check_update() = 0;
    virtual void install_update(bool saltynx_too) = 0;
    [[nodiscard]] virtual UpdateWork update_work() = 0;
    // The newer one that was found, empty for none.
    [[nodiscard]] virtual std::string new_version() = 0;
    // Opens the app again, the new one.
    virtual void restart() = 0;

    virtual void preview(const PreviewAsk& ask) = 0;
    [[nodiscard]] virtual const PreviewState& preview_state() const = 0;
};

} // namespace leaven::app
