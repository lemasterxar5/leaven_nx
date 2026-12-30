# leaven_nx

Lossless Scaling frame generation (LSFG) for NVN games on the Nintendo Switch, with a spatial upscaler and docked
refresh rates above 60 Hz. It is a SaltyNX plugin plus its own overlay, `leaven_nx.ovl`. It neither includes nor needs
FPSLocker: install that separately if you want its FPS limiter.

> **Status: experimental.** It generates frames on a real console in the ten games of the [table](#games) below. Most
> were measured with earlier builds; read [What has been verified](#what-has-been-verified) before you rely on it.

## Features

- **Frame Generation (x2)**: one generated frame after each real one, so what you see is twice the real frame rate,
  whatever that is (30 → 60, 50 → 100). To see more than 60 fps the display has to run above 60 Hz.
- **Status panel**: the overlay's main page shows the frame rate (real + generated), the resolutions, the GPU time and
  memory the plugin takes, and the console's clocks and GPU load.
- **Light form** (on by default): the generated frame costs about half the GPU time, and the image changes slightly. In
  Sonic Frontiers, at 1152x648 and 768 MHz, it went from about 2.7 ms to 1.4 ms (different scenes and RAM clocks).
- **Memory saving** (on by default): the generated frame is stored at its own size and scaled once, which needs less
  memory and GPU time when it is smaller than the window.
- **Memory bar**: sets how many MB the generator may take while the game runs. It is made as tall as fits.
- **More than 60 Hz in the dock**: any refresh rate from 70 to 120 Hz, with any cable or display. Each new one is tried
  for 10 seconds and goes back unless you confirm it with ZL + ZR. The plugin never changes the refresh by itself.
- **Upscaler** (off by default): Mako or AMD FSR 1, for games that render below the output, with optional edge
  smoothing for games without antialiasing. **Mako has shown image glitches on the console**, and neither FSR 1 nor the
  edge smoothing has been seen running there yet.
- **Per-game profiles** in `SaltySD/plugins/leaven_nx/profiles/<title id>/profile.ini`, written by the overlay.

## Games

These games have been seen generating frames on a console. **Shown** is real plus generated, as read from the plugin's
own dumps; how much a game reaches depends on the scene and on the console's clocks, and several of these runs were
overclocked.

| Game | Title ID | Real fps | Shown fps | What it needs |
|---|---|---|---|---|
| Sonic Colors: Ultimate | `010040E0116B8000` | 51-60 | 103-120 | Leave **Generate at once** off: it broke the scenery and crashed the game once |
| Super Mario Odyssey | `0100000000010000` | 48-59 | 96-119 | [Its profile](docs/perfiles-de-prueba/0100000000010000/profile.ini): shared window, 12 MB set aside, the rest asked of the game. Never set aside more |
| Splatoon 2 | `0100F8F0000A2000` | 40-60 | 80-120 | `window_textures = shared`, `reserve_mb = 18`, **Scale generated frame once** on, upscaler off |
| Burnout Paradise Remastered | `0100DBF01000A000` | 35-57 | 70-110 | Nothing special; **Room for two frames** is worth trying |
| Sifu | `01007B5017A12000` | 41-51 | 83-101 | 80 MB set aside |
| The Legend of Zelda: Tears of the Kingdom | `0100F2C0115B6000` | 28-30 | 57-60 | [Its profile](docs/perfiles-de-prueba/0100F2C0115B6000/profile.ini): shared window, memory taken from the running game. It crashes if any is set aside before it starts |
| Sonic Frontiers | `01004AD014BF0000` | 28-30 | 57-60 | Memory bar at 28 MB. The only one seen with the light form so far |
| Dragon Ball: Sparking! Zero | `010035F022078000` | 30 | 60 | 80 MB set aside, already in [its profile](profiles/010035F022078000/profile.ini) |
| Pokémon Legends: Arceus | `01001F5010DFA000` | 29 | 58 | Stuttered when last tried (2026-12-20); not retried since the fixes |
| Batman: Arkham City | `01003F00163CE000` | 30 | 59 | Dropped frames when last tried (2026-12-20); not retried since the fixes |

Not confirmed:

| Game | Title ID | State |
|---|---|---|
| Pokémon Scarlet | `0100A3D008C5C000` | Generated, but at only 10 real fps (2026-12-22); not retried |
| Hyrule Warriors: Age of Calamity | `01002B00111A2000` | There is a [test profile](docs/perfiles-de-prueba/01002B00111A2000/profile.ini); no result yet |
| GRID Autosport | `0100DC800A602000` | Set up on a console; never measured |
| Xenoblade Chronicles 2 | `0100E95004038000` | Not tried |
| Paper Mario: The Thousand-Year Door | `0100ECD018EBE000` | Not tried |
| Any other NVN game | | The plugin loads; try it |
| Vulkan and OpenGL games | | Not supported: NVN only |

## Installation

You need Atmosphère, Ultrahand (or Tesla) and your own copy of Lossless Scaling.

1. Back up `atmosphere/` and `SaltySD/` from the microSD card. If the package includes SaltyNX it replaces yours,
   `SaltySD/exceptions.txt` too.
2. Build the package (see [Building](#building)) and copy what is in `build/switch-release/sd-package/` to the root of
   the card:
   - `SaltySD/plugins/leaven_nx.elf`: the plugin. It loads in every game and generates nothing until you turn it on.
   - `SaltySD/plugins/leaven_nx/profiles/`: profiles. Copying them replaces those of the same games on the card.
   - `switch/.overlays/leaven_nx.ovl`: the overlay. It can live next to `FPSLocker.ovl`.
   - `switch/leaven_nx/prepare.nro`: prepares the shaders.
   - `switch/leaven_nx/test-pattern.nro`: a test app, not needed to play.
   - With `-DLSFG_BUILD_SALTYNX=ON`, also `atmosphere/` and the project's SaltyNX, without the docked refresh limit.
     Otherwise the SaltyNX you already have is used.
3. Copy **your** `Lossless.dll` to `/switch/leaven_nx/Lossless.dll`. This repository does not include it.
4. Restart the console.
5. **Prepare the shaders** (required, once): open the homebrew menu, preferably with full memory (hold R while opening
   a game), and run **Prepare LSFG shaders**. Wait for `8 of 8 configurations prepared` and press +. They are kept in
   `/switch/leaven_nx/cache/`.

**Coming from the version called "lsfg switch"?** Before copying anything, delete `SaltySD/plugins/lsfg-switch.elf` and
`switch/.overlays/lsfg switch.ovl` (games would load both plugins), and rename the folders
`SaltySD/plugins/lsfg-switch` and `switch/lsfg-switch` to `leaven_nx`. That keeps your profiles, `Lossless.dll` and the
shaders already prepared.

## Usage

1. Open the game. If it was open while you prepared the shaders, close it first: they are read when it starts.
2. Open **leaven_nx** in the overlay menu and turn on **Frame Generation**. It is saved to the game's profile.
3. The first time, restart the game.

### The overlay

| Page | What is in it |
|---|---|
| Main page | The status panel, **Frame Generation**, **Upscaler** and **Advanced** |
| **Upscaler** | Mode, filter, sharpness, flat areas, edge smoothing. One set for docked and handheld, saved by itself |
| **Advanced** → **Image quality** | Height of the generated frame, preset, flow scale, **Light form**, **Scale generated frame once** |
| **Advanced** → **Pacing and latency** | Steady pace, low latency, frames in flight, and what makes some games wait less |
| **Advanced** → **Memory** | The memory bar, and the memory set aside from the next start |
| **Advanced** → **Optimizations** | Those that leave the image as it is |
| **Advanced** → **Troubleshooting** | Full status, **Save a dump now**, **Emergency bypass**, tests |
| **Advanced** → **Console** | Docked refresh and the memory set aside per game; they work with no game open too |

What you change in **Advanced** works at once, but it is kept only after **Save to this game's profile**, which says
**Not saved** while something is pending.

Defaults: x2, Performance preset, light form, generated frame scaled once, flow 1/4, at most 720 lines, low latency on,
upscaler off. Profiles saved earlier keep the values they have.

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
| `too few window textures` | Save the profile and restart the game. Check that it does not have `window_textures = off`; if the dump says `not enough memory`, see above |
| Stutter | Lower the height in **Image quality** (720 → 540 → 480) |
| Wrong picture | Turn off **Light form** and the **Upscaler**. **Emergency bypass** turns everything off at once |
| The game does not start | Delete `/SaltySD/plugins/leaven_nx.elf` |

The log is `/SaltySD/leaven_nx.log`, only for games with Frame Generation on. Dumps go to `/switch/leaven_nx/`.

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
build/host-debug`.

Only `uam-bridge` in `third_party/` is needed to build, and it is in the repository; the rest are reference clones that
git ignores. The project's path may contain spaces.

## What has been verified

- **On the PC**: the 12 tests pass, and the overlay's pages run against a simulated game.
- **On the console**: the plugin loads, and frames are generated in the ten games of the first table. The light form and
  the recorded command lists have run in Sonic Frontiers: about
  32 minutes, close to 30 real fps shown as 60, with one short pause when the GPU fell behind.
- **Not verified yet**: the light form in the other games, **Scale generated frame once** as the default, the new
  overlay pages, FSR 1, edge smoothing, and what each optimization gains on its own (`docs/perf.md`).

Every test is in `docs/progress.md`, and the optimizations in `docs/optimizations.md` and `docs/optimizaciones-gpu.md`
(the project's notes are in Spanish).

## Credits and license

GPL-3.0-or-later. Full details in `THIRD_PARTY_NOTICES.md`. `third_party/uam-bridge` keeps its GPL-2.0-or-later license.

- **PalindromicBreadLoaf**: [lsfg-nx](https://github.com/PalindromicBreadLoaf/lsfg-nx) and lsfg-deko3d, the base.
- **ChanseyIsTheBest**: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), the LSFG
  and Mako optimizations and the light form.
- **NaGaa95**: Cemu-nx.
- **lemasterxar5**: the low latency mode.
- **eugeniosegala**: [MAKO](https://github.com/eugeniosegala/MAKO).
- **AMD**: [FidelityFX Super Resolution 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR).
- **masagrator**: [SaltyNX](https://github.com/masagrator/SaltyNX) and the docked refresh unlock method from
  [FPSLocker](https://github.com/masagrator/FPSLocker). **masagrator has given permission to use the frame limiter and
  the 120 Hz unlock in this project.**
- **ppkantorski**: [libultrahand](https://github.com/ppkantorski/libultrahand), the overlay's interface.

Lossless Scaling belongs to its authors; leaven_nx includes neither `Lossless.dll` nor its shader cache.
