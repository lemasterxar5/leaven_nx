// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "help.hpp"

#include <array>

namespace leaven::app {
namespace {

constexpr std::array<Topic, 8> all{{
    {"First steps",
        "1. Copy your Lossless.dll to /switch/leaven_nx/ and prepare the shaders here. You do this once.\n\n"
        "2. In Games, choose one and turn on Frame Generation.\n\n"
        "3. Open the game. If it was open, close it first: it reads its settings when it starts.\n\n"
        "While you play, the overlay (Ultrahand or Tesla, leaven_nx) changes the same settings and shows how it is going."},
    {"It does not generate frames",
        "Open the overlay inside the game and read the first line of its panel.\n\n"
        "The plugin is not in this game: 32-bit games cannot load it. Otherwise check that SaltyNX is running.\n\n"
        "Restart the game to start generating: close it and open it again.\n\n"
        "Not enough memory: raise Memory for the generator a little at a time, here or in the overlay.\n\n"
        "Starting, and it never ends: the game probably does not draw with NVN, and it is not supported."},
    {"A game closes or does not start",
        "With Safe start, a game that closes as it opens with leaven_nx opens without it the next time, so you can play and "
        "change its settings. It is tried again once you do.\n\n"
        "1. If it closes when it starts, lower Set aside for this game, in its Memory page.\n\n"
        "2. If it closes while you play, put Memory for the generator on Auto and lower the height.\n\n"
        "3. If it goes on, choose Back to defaults in its Main page. The game starts with everything off.\n\n"
        "4. If it still closes, turn the plugin off in this app's first page and try again. If it closes even so, leaven_nx "
        "is not the cause.",
        Topic::Turns::safe_start},
    {"The picture looks wrong",
        "Turn off Light form, in Image, and then the Upscaler. Change one thing at a time to know which one it was.\n\n"
        "While you play, the overlay's Emergency bypass, in Advanced, Troubleshooting, turns everything off at once."},
    {"It is not smooth",
        "Lower the height: 512, 480, 360. It is what costs the most.\n\n"
        "On a 60 Hz screen, which handheld always is, there is room for 30 real and 30 generated frames: it helps games "
        "that run at 30 fps or less. A 60 fps game needs the dock at 120 Hz, which the overlay turns on with no game "
        "open: Advanced, Docked refresh."},
    {"Lossless.dll",
        "It is a part of Lossless Scaling, a program for PC sold on Steam. leaven_nx does not include it: use your own copy.\n\n"
        "Version 3.2.2 is the one tested. Version 3.3 and later, which Steam installs now, are read too, but are not tested "
        "yet. On a PC, right click on the file, Properties, Details, shows its version."},
    {"Report a problem",
        "Open an issue at github.com/lemasterxar5/leaven_nx with the game and its version, docked or handheld, and what you "
        "had changed.\n\n"
        "Attach the newest file in /atmosphere/crash_reports/ after a crash and the file made by the overlay's Save a dump "
        "now.\n\n"
        "SaltyNX's log tells more, but every game takes longer to start while it is on. Turn it on here, open the game, and "
        "attach /SaltySD/leaven_nx.log and /SaltySD/saltynx_core.log. Then turn it off.",
        Topic::Turns::log},
    {"Credits",
        "leaven_nx is free software, GPL-3.0 or later. It stands on lsfg-nx by PalindromicBreadLoaf, renut by "
        "ChanseyIsTheBest, Cemu-nx by NaGaa95, MAKO by eugeniosegala, FidelityFX Super Resolution by AMD, SaltyNX and "
        "FPSLocker by masagrator, deko3d by fincs and libultrahand by ppkantorski.\n\n"
        "Lossless Scaling belongs to its authors. The street in the examples was made for this app."},
}};

} // namespace

std::span<const Topic> topics() noexcept {
    return all;
}

} // namespace leaven::app
