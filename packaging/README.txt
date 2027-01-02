leaven_nx 0.1.61 (pre-release)
==============================

LSFG frame generation (x2) for Nintendo Switch games, as a SaltyNX plugin with
its own overlay. This is a test version: back up your saves and your card.

BEFORE YOU START
  - Games take up to a second longer to start with Frame Generation on.
  - Many games have not been tried yet. Some may not generate, or may crash.

WHAT YOU NEED
  - A Switch with Atmosphere.
  - Ultrahand or Tesla, to open the overlay.
  - Your own copy of Lossless Scaling, for its Lossless.dll. Version 3.2.2 is
    the one tested (on a PC: right click, Properties, Details). 3.3 and later
    are read too, but not tested yet. This package does NOT include the DLL.

INSTALL
  1. Back up "atmosphere" and "SaltySD" from the card, if you have them. The
     package includes SaltyNX and replaces yours, exceptions.txt too.
  2. Copy everything in this folder to the root of the microSD card and merge
     the folders.
  3. Copy your Lossless.dll to /switch/leaven_nx/Lossless.dll
  4. Restart the console.
  5. Open the homebrew menu with full memory (hold R while opening a game),
     run leaven_nx and choose "Prepare LSFG shaders". Wait for "8 of 8
     configurations prepared". This is done only once.

  Updating from 0.1.6 is optional, but recommended if you want the community's
  profiles working as they should. From an older version, games also start about
  six seconds sooner. From 0.1.2 or later, open leaven_nx in the homebrew menu
  and choose "Update". By hand, from any version, these three files over the old
  ones are enough, with no game open; the shaders and your profiles stay:
    SaltySD/plugins/leaven_nx.elf
    switch/.overlays/leaven_nx.ovl
    switch/leaven_nx/prepare.nro
  From 0.1.5 or older, then open leaven_nx once: it puts the shaders in one
  file, and games start sooner from the first time.
  For Breath of the Wild, copy too, if you have none for it:
    SaltySD/plugins/leaven_nx/profiles/01007EF00011E000

  Coming from "lsfg switch"? First delete SaltySD/plugins/lsfg-switch.elf and
  "switch/.overlays/lsfg switch.ovl", and rename the folders
  SaltySD/plugins/lsfg-switch and switch/lsfg-switch to leaven_nx.

THE APP
  leaven_nx in the homebrew menu does outside the games what the overlay does
  inside: Frame Generation and every setting of each game, explained and with a
  live example. It also turns the plugin off for all games, and installs new
  versions ("Update", with the console connected to the internet). What you
  change there starts with the game. The TV's refresh and troubleshooting are
  only in the overlay.

  Community: the profiles other players shared, with the frames they measured,
  to use one with a button. With a game open, the overlay's main page tells of
  those of that game; the app has them all. Yours is kept when you use
  another's, and you can go back to it. Each one has a label:
    Verified    leaven_nx's authors have checked it.
    Unverified  it works for who shared it, and nobody else has checked it yet.
    Very old    five or more versions have come out since: it may not go well.
  To share yours, in the overlay with the game open: Community, "Share my
  settings". It measures 10 seconds and sends the game, its settings, the frame
  rate, the plugin's time and the GPU's clock, with nothing about you or your
  console. It is public from then on. The overlay looks for profiles when it is
  opened over a game: to stop it, turn off "Look by itself" there.

  The app looks for a new version when it opens, and only tells you. To stop it,
  turn off "Look when the app opens" in "Update".

  The app and the overlay follow the console's language when it is English,
  Spanish, Portuguese, French, German, Italian, Russian, Simplified Chinese,
  Japanese or Korean, and are in English otherwise. To choose another, open
  "Language" in the app: the overlay changes too, the next time you open it.
  This file uses the English names.

USE
  1. Open a game, open the overlay menu and choose leaven_nx.
  2. Turn on "Frame Generation". It is saved for that game.
  3. Close the game and open it again (only the first time).
  4. The panel says "Generating", with real + generated frames below.

  On a 60 Hz screen (always so in handheld) x2 means 30 real + 30 generated: it
  helps games that run at 30 or less. A 60 fps game needs the dock at 120 Hz:
  Advanced > Docked refresh, with no game open.

  Jagged edges? Advanced > Image quality > Antialiasing, with FXAA or SMAA. It
  works with Frame Generation or without it, and is off until you choose one.
  If the overlay asks for it, close the game and open it again once.

  Upscaler (Mako, FSR 1): it also works with Frame Generation or without it, and
  is off until you choose a mode. It enlarges the picture of a game that draws
  into a part of its window. When a game stretches its own picture first, or its
  whole window is smaller than the screen, there is nothing for it to do, and the
  panel says "Nothing to upscale".

NO FRAMES ARE GENERATED
  Look at the first line of the overlay's panel.

  "SaltyNX is not running"
      /atmosphere/contents/0000000000534C56/ is missing, or the console was not
      restarted after copying it.
  "The plugin is not in this game"
      Check /SaltySD/plugins/leaven_nx.elf and that the game is not listed in
      /SaltySD/exceptions.txt. 32-bit games (Mario Kart 8 Deluxe up to 3.0.3,
      for one) cannot load plugins.
  "Restart the game to start generating"
      Close the game and open it again.
  "Not enough memory: Advanced, Memory"
      Advanced > Memory: move the memory bar up a little at a time, save the
      profile and restart the game. If it is still short, use "Set aside for
      this game" with what "Plugin asks for" says. If the game then closes on
      start, turn on "Take it from the running game".
  "Cannot generate: see Troubleshooting"
      The whole message is in Advanced > Troubleshooting. If it says "no shader
      cache", choose "Prepare LSFG shaders" in the app and restart the game.
  "Starting", and it stays so with no "Game resolution"
      The game probably does not draw with NVN. Those games are not supported.

  "leaven_nx cannot read this Lossless.dll", in the app: yours is a version
  it does not know. Use 3.2.2.

  Breath of the Wild: its profile is in this package, with Frame Generation
  off. Turn it on, close the game and open it again. Keep "Take it from the
  running game" on there: with memory set aside before its start, it closes.

  Still nothing? In Advanced > Image quality lower the height, save the
  profile and restart. Then delete the game's profile (see below) and start
  again from the defaults.

A GAME CRASHES
  Its title id is in the name of the newest file in /atmosphere/crash_reports/

  With Safe start, a game that closes as it opens with leaven_nx opens without
  it the next time (a game that had been going well, after two), so you can play
  and change its settings. It is tried again when you change one, or with "Try
  again at its next start" in the overlay. To turn Safe start off: Help, in the
  app.

  1. If it closes when it starts: with no game open, go to Advanced > Memory
     set aside per game and lower it, to nothing if needed.
  2. If it closes while you play: put the memory bar back on Auto, undo what
     you changed last, and lower the height in Image quality.
  3. If it goes on, delete /SaltySD/plugins/leaven_nx/profiles/<title id>/ .
     The game starts with Frame Generation off.
  4. If it still crashes, add its title id on a line of its own to
     /SaltySD/exceptions.txt: no plugin loads in that game any more. With an X
     in front of the id, SaltyNX stays out of it too. If it crashes even so,
     leaven_nx is not the cause.

  Picture broken but no crash: Advanced > Troubleshooting > Emergency bypass.

  To remove it all: delete /SaltySD/plugins/leaven_nx.elf and restart. If the
  console does not start, delete /atmosphere/contents/0000000000534C56/ from a
  PC.

REPORTING A PROBLEM
  https://github.com/lemasterxar5/leaven_nx/issues
  Say which game and version, docked or handheld, and what you had changed.
  Attach what you have of:
    /atmosphere/crash_reports/   the newest file, after a crash
    /switch/leaven_nx/           last-game-dump.txt after a crash (open the
                                 overlay with no game to write it), or the file
                                 of Advanced > Troubleshooting > Save a dump now

  SaltyNX's log tells more, but every game takes longer to start while it is on.
  Turn it on in the app (Help > Report a problem), open the game, and attach
  /SaltySD/leaven_nx.log and /SaltySD/saltynx_core.log. Then turn it off.

  Up to 0.1.5 this package turned that log on. If yours is still on, the app's
  first page says so.

LICENSE
  GPL-3.0-or-later: see LICENSE.txt and THIRD_PARTY_NOTICES.md. Source code:
  https://github.com/lemasterxar5/leaven_nx
