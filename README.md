# leaven_nx

Lossless Scaling frame generation (LSFG) for NVN games on the Nintendo Switch, with a spatial upscaler and docked
refresh rates above 60 Hz. It is a SaltyNX plugin plus its own overlay, `leaven_nx.ovl`, and an app for the homebrew
menu. It neither includes nor needs FPSLocker: install that separately if you want its FPS limiter.

> **Status: experimental.** It generates frames on a real console, but most tests were made with earlier builds: read
> [What has been verified](#what-has-been-verified) before you rely on it.

## Features

- **Status panel**: the overlay's main page shows the frame rate (real + generated), the resolutions, the GPU time and
  memory the plugin takes, and the console's clocks and GPU load.
- **Short starts**: with Frame Generation on, a game waits for the plugin about half a second or less when it starts. Up
  to 0.1.5 it was 5 to 8 seconds.
- **Light form** (on by default): the generated frame costs about half the GPU time, and the image changes slightly. In
  Sonic Frontiers, at 1152x648 and 768 MHz, it went from about 2.7 ms to 1.4 ms (different scenes and RAM clocks).
- **Less ghosting** (on by default): less of the previous frame shows behind what moves, for a little more GPU time.
- **Memory saving** (on by default): the generated frame is stored at its own size and scaled once, which needs less
  memory and GPU time when it is smaller than the window. The game's frame is not copied first either, when neither the
  upscaler nor the antialiasing is on.
- **Memory bar**: sets how many MB the generator may take while the game runs. It is made as tall as fits.
- **More than 60 Hz in the dock**: any refresh rate from 70 to 120 Hz, with any cable or display. Each new one is tried
  for 10 seconds and goes back unless you confirm it with ZL + ZR. The plugin never changes the refresh by itself.
- **Upscaler** (off by default): Mako, AMD FSR 1 or bilinear, with optional edge smoothing for games without
  antialiasing. It works with Frame Generation or without it, in games that draw into a part of their window.
- **Antialiasing** (off by default): FXAA or SMAA, with Frame Generation or without it.
- **Community profiles**: what other players use in each game and the frames they measured, put in with one button. You
  share yours the same way, with no account.
- **Safe start** (on by default): a game that closes as it opens with leaven_nx opens without it the next time.
- **The app**: every setting explained, with a live example, and new versions installed from the console.
- **Ten languages**: English, Spanish, Portuguese, French, German, Italian, Russian, Simplified Chinese, Japanese and
  Korean, in the app and the overlay.
- **Per-game profiles** in `SaltySD/plugins/leaven_nx/profiles/<title id>/profile.ini`, written by the overlay and the
  app.

## Installation

You need Atmosphère, Ultrahand (or Tesla) and your own copy of Lossless Scaling. **Version 3.2.2** of its `Lossless.dll`
is the one tested. 3.3 and later, Steam's public version now, are read too since 0.1.6, but that has not been tried with
a real copy of them yet.

1. Back up `atmosphere/` and `SaltySD/` from the microSD card. If the package includes SaltyNX (the ones in Releases do)
   it replaces yours, `SaltySD/exceptions.txt` too.
2. Download the zip from [Releases](https://github.com/lemasterxar5/leaven_nx/releases), or build it (see
   [Building](#building), it is left in `build/switch-release/sd-package/`), and copy what is inside to the root of the
   card:
   - `SaltySD/plugins/leaven_nx.elf`: the plugin. It loads in every game and generates nothing until you turn it on.
   - `SaltySD/plugins/leaven_nx/profiles/`: profiles. Copying them replaces those of the same games on the card.
   - `switch/.overlays/leaven_nx.ovl`: the overlay. It can live next to `FPSLocker.ovl`.
   - `switch/leaven_nx/prepare.nro`: the app, **leaven_nx** in the homebrew menu.
   - `switch/leaven_nx/test-pattern.nro`: a test app, not needed to play.
   - With `-DLSFG_BUILD_SALTYNX=ON`, also `atmosphere/` and the project's SaltyNX, without the docked refresh limit.
     Otherwise the SaltyNX you already have is used.
3. Copy **your** `Lossless.dll` to `/switch/leaven_nx/Lossless.dll`. This repository does not include it.
4. Restart the console.
5. **Prepare the shaders** (required, once): open the homebrew menu, preferably with full memory (hold R while opening
   a game), run **leaven_nx** and choose **Prepare LSFG shaders**. Wait for `8 of 8 configurations prepared`. They are
   kept in `/switch/leaven_nx/cache/`.

**Updating?** From 0.1.2 or later, choose **Update** in the app, with the console connected to the internet. By hand,
copy the plugin, the overlay and the app over the old ones, all three together and with no game open, and then open the
app once. The shaders and your profiles stay.

**Coming from the version called "lsfg switch"?** Before copying anything, delete `SaltySD/plugins/lsfg-switch.elf` and
`switch/.overlays/lsfg switch.ovl` (games would load both plugins), and rename the folders
`SaltySD/plugins/lsfg-switch` and `switch/lsfg-switch` to `leaven_nx`. That keeps your profiles, `Lossless.dll` and the
shaders already prepared.

## Usage

1. Open the game. If it was open while you prepared the shaders, close it first: they are read when it starts.
2. Open **leaven_nx** in the overlay menu and turn on **Frame Generation**. It is saved to the game's profile.
3. The first time, restart the game.

With Frame Generation on, a game waits for the plugin **about half a second or less when it starts**: 0.2 to 0.6 s in
four starts measured on a console, where it used to be 6.7 s. What SaltyNX itself takes is apart, and does not change.
SaltyNX's log makes every start longer: the packages up to 0.1.5 turned it on, and the app says so if it still is
(**Help** → **Report a problem** turns it off).

### The overlay

| Page | What is in it |
|---|---|
| Main page | The status panel, **Frame Generation**, **Upscaler**, **Community** and **Advanced** |
| **Upscaler** | Mode, filter, sharpness, flat areas, edge smoothing. One set for docked and handheld, saved by itself |
| **Community** | What others measured in the open game, **Share my settings**, and going back to your own profile |
| **Advanced** → **Image quality** | Height of the generated frame, preset, flow scale, **Antialiasing**, **Light form**, **Less ghosting**, **Scale generated frame once**, **Fewer copies** |
| **Advanced** → **Pacing and latency** | Steady pace, low latency, frames in flight, and what makes some games wait less |
| **Advanced** → **Memory** | The memory bar, and the memory set aside from the next start |
| **Advanced** → **Optimizations** | Those that leave the image as it is |
| **Advanced** → **Troubleshooting** | Full status, **Save a dump now**, **Emergency bypass**, tests |
| **Advanced** → **Console** | Docked refresh and the memory set aside per game; they work with no game open too |

What you change in **Advanced** works at once, but it is kept only after **Save to this game's profile**, which says
**Not saved** while something is pending. The main page tells you too, with a way to save it or to go back.

Defaults: x2, Performance preset, generated frames of at most 512 lines docked and 360 handheld, light form, less
ghosting, generated frame scaled once, flow 1/4, low latency on, upscaler and antialiasing off. Profiles saved earlier
keep the values they have; those with no height chosen take the new one.

### The app

**leaven_nx**, in the homebrew menu, does outside the games what the overlay does inside. What you change there starts
with the game.

| Page | What is in it |
|---|---|
| **Games** | Every setting of each game, explained, with a live example of what it does to the picture |
| **Community** | All the profiles that have been shared |
| **Your culture** | The frames generated in each game, as colonies of yeast that grow |
| **Prepare LSFG shaders** | Needed once, and again with another `Lossless.dll` |
| **Update** | Installs the published version. It also looks for a new one when the app opens, and only tells you |
| **Plugin** | Turns the plugin on or off for every game |
| **Language**, **Help** | The language of the app and the overlay, what to do when something fails, **Safe start** and SaltyNX's log |

### Community profiles

With a game open, the overlay's main page tells what others measured in it, such as **30 + 30 fps, Verified**. Open
**Community**, choose one and press **Use this profile**. Yours is kept, and you can go back to it.

| Label | What it means |
|---|---|
| **Verified** | leaven_nx's authors have checked it |
| **Unverified** | It works for who shared it, and nobody else has checked it yet |
| **Very old** | Five or more versions have come out since it was made or checked: it may not go well with yours |

**Share my settings** measures 10 seconds of the game and sends its name, its settings, the frame rate, the plugin's
time, the GPU's clock and leaven_nx's version. Nothing about you or your console, and you write nothing. It is public
from then on, in the branch [`community`](https://github.com/lemasterxar5/leaven_nx/tree/community).

The overlay looks for profiles when you open it over a game. To stop it, turn off **Look by itself** in **Community**.

### More than 60 Hz in the dock

With the console docked and **no game open**, go to **Advanced** → **Docked refresh (up to 120 Hz)** → **Try 120 Hz**.
If the picture is fine, press ZL + ZR within 10 seconds. From then on pick it under **Unlocked: set now**, with a game
open too. On an OLED model, 120 Hz in the dock also needs [sys-dock](https://github.com/masagrator/sys-dock).

### When memory is short

If the panel says **Not enough memory**, go to **Advanced** → **Memory**:

1. Move the **memory bar**. It works while the game runs, but the first time you have to save the profile and restart.
   Go up slowly: taking too much can close the game. **Auto** leaves everything as it was.
2. If that is not enough, **Set aside for this game** takes memory before the game starts. **Plugin asks for** says how
   much is missing.
3. If the game then closes on start, turn on **Take it from the running game**. Only games that map memory while they
   run allow it; the others say **Not in this game**.

If a game no longer starts, lower its memory with no game open in **Advanced** → **Memory set aside per game**.

### Troubleshooting

| Problem | What to do |
|---|---|
| **The plugin is not in this game** | SaltyNX or the plugin did not load: check `/SaltySD/plugins/leaven_nx.elf` and restart the console |
| **Restart the game to start generating** | The game started with Frame Generation off: close it and open it again |
| `no shader cache` | Prepare the shaders and restart the game |
| **leaven_nx cannot read this Lossless.dll**, in the app | It is a version leaven_nx does not know: use 3.2.2 |
| **Nothing to upscale** | The game stretches its own picture first, or its whole window is smaller than the screen. It is not a fault |
| **leaven_nx stays out of this game** | Safe start: the game closed as it opened. Change a setting, or choose **Try again at its next start** |
| `too few window textures` | Save the profile and restart the game. Check that it does not have `window_textures = off`; if the dump says `not enough memory`, see above |
| Stutter | Lower the height in **Image quality** (512 → 480 → 360) |
| Wrong picture | Turn off **Light form** and the **Upscaler**. **Emergency bypass** turns everything off at once |
| The game crashes | Lower or remove its memory, then delete `/SaltySD/plugins/leaven_nx/profiles/<title id>/`. If it goes on, add its title id to `/SaltySD/exceptions.txt`. The steps are in the package's `README.txt` |
| No game starts | Delete `/SaltySD/plugins/leaven_nx.elf` |

Dumps go to `/switch/leaven_nx/`. The log is `/SaltySD/leaven_nx.log`, only for games with Frame Generation on and while
SaltyNX's log is on: turn it on in the app, **Help** → **Report a problem**, and off again afterwards.

## Building

You need devkitPro (devkitA64, libnx, deko3d, switch-curl, switch-zlib and switch-mbedtls; devkitARM only for SaltyNX),
CMake ≥ 3.22, Ninja, bison, flex, and Python 3 with the `mako` module (the template engine, not the upscaler). The
first configuration downloads dependencies.

On Windows, use devkitPro's msys2 shell:

```sh
export DEVKITPRO=/opt/devkitpro
cmake --preset switch-release            # add -DLSFG_BUILD_SALTYNX=ON to include the project's SaltyNX
cmake --build --preset switch-release
cmake --build --preset switch-release --target sd-package
```

If it fails with "the mako module is not available", `python-mako` is installed for another version of Python. Set its
path before configuring, for example `export PYTHONPATH=/usr/lib/python3.14/site-packages`.

PC tests, with a C++20 compiler: `cmake --preset host-debug && cmake --build build/host-debug && ctest --test-dir
build/host-debug`. Those of the service that receives the shared profiles, in `service/share`, need Node:
`node --test service/share/tests/index.test.mjs`.

Only `uam-bridge` and `stb` in `third_party/` are needed to build, and they are in the repository; the rest are reference
clones that git ignores. The project's path may contain spaces.

## What has been verified

- **On the PC**: the 19 tests pass, and the 5 of the sharing service.
- **On the console**: the plugin loads and frames are generated. The light form and
  the recorded command lists have run in Sonic Frontiers: about
  32 minutes, close to 30 real fps shown as 60, with one short pause when the GPU fell behind. They have also run in
  Sonic Colors: Ultimate, docked at 120 Hz: about 20 minutes, 60 real fps shown as 120. Mako and the edge smoothing have
  been used many times, with no glitches. FXAA and SMAA work, and so does the upscaler without Frame Generation: in Slime
  Rancher, it and SMAA together take around 4 ms of GPU a frame. Updating from the app works. With 0.1.6, Slime Rancher
  in the dock, generating at 720 lines: 30 + 30 fps with no late frame, 1.3 ms of GPU for each real one, and a start of
  0.24 s.
- **Not tried on a console yet**: sharing a new profile, Safe start in a game that closes, and a `Lossless.dll` 3.3.

Every test is in `docs/progress.md`, and the optimizations in `docs/optimizations.md` and `docs/optimizaciones-gpu.md`
(the project's notes are in Spanish).

## Credits and license

GPL-3.0-or-later. Full details in `THIRD_PARTY_NOTICES.md`. `third_party/uam-bridge` keeps its GPL-2.0-or-later license.

- **PalindromicBreadLoaf**: [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) and lsfg-deko3d, the base.
- **ChanseyIsTheBest**: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), the LSFG
  and Mako optimizations and the light form.
- **StevensND, Bánh Mì and the contributors of nfsmw-nx**: the reader for `Lossless.dll` 3.3, through renut.
- **NaGaa95**: Cemu-nx.
- **lemasterxar5**: the low latency mode.
- **eugeniosegala**: [MAKO](https://github.com/eugeniosegala/MAKO).
- **AMD**: [FidelityFX Super Resolution 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR).
- **Jorge Jimenez and others**: [SMAA](https://github.com/iryoku/smaa).
- **Sean Barrett and others**: [stb](https://github.com/nothings/stb), the app's text and pictures.
- **masagrator**: [SaltyNX](https://github.com/masagrator/SaltyNX) and the docked refresh unlock method from
  [FPSLocker](https://github.com/masagrator/FPSLocker).
- **ppkantorski**: [libultrahand](https://github.com/ppkantorski/libultrahand), the overlay's interface.

Lossless Scaling belongs to its authors; leaven_nx includes neither `Lossless.dll` nor its shader cache.
