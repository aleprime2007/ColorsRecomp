![Colors Recompiled Logo](resources/logo.png)

---

Colors Recompiled is a project that aims to port the original **Sonic Colors** from the Nintendo Wii to PC. It runs the game on [ModernGekko](https://github.com/ExpansionPak/ModernGekko), a Dolphin-derived runtime for static recompilations.

## Installation

### Step 1: Dump the game

To install the game you must dump your own copy of Sonic Colors from a Nintendo Wii or using a Hitachi's BluRay Drive connected to a PC. Check the [Dolphin's Ripping Games Guide](https://dolphin-emu.org/docs/guides/ripping-games/) and follow the steps.

#### Compatible versions

- Sonic Colors NTSC-U (USA)
- Sonic Colours PAL (Europe)
- Sonic Colors NTSC-J (Japan)

### Step 2: Download the executable

Download the latest release of the Colors Recompiled executable [here](https://github.com/aleprime2007/ColorsRecomp/releases/latest).

### Step 3: Install the game

Install the dumped file of the game in your PC.

| System | Shell | Command |
| --- | --- | --- |
| Windows | Command Prompt (`cmd.exe`) | `C:\path\to\ColorsRecomp\ColorsRecomp.exe --install C:\path\to\game` |
| Linux | Terminal (`bash`) | `/path/to/ColorsRecomp-x86_64.AppImage --install /path/to/game` |

The game installer extracts the game by default in `%APPDATA%\ColorsRecomp\Game` on Windows and `~/.local/share/ColorsRecomp/Game` on Linux.

**NOTE 1:** .rvz, .iso, .wbfs, .wia, .gcz, .ciso and .nfs are the supported formats.

**NOTE 2:** Once installed the game you can delete the dumped game file.

## Main Features

### 1. Support for 4K

- The renderer follows the window’s actual backbuffer size and renders at high internal resolutions, so the game can be displayed at 4K.
- Resolution scaling is configured through the video settings (`resolution_scale`) and is independent of the game’s original 640×480 internal UI layout.

### 2. 60 FPS

- Enables the game’s 60 FPS mode via its Action Replay patch so gameplay and rendering can run at 60 frames per second instead of the original 30 FPS cap.
- Works alongside the runtime’s delta-time pacing so gameplay speed stays correct at higher or variable host frame rates.

### 3. Delta-time pacing for variable frame rates

- Measures the real VI field interval and feeds it into the game’s timestep divisor (`0x808F2D90`).
- At 60 FPS the game advances its normal 1/60 s step; at other frame rates the guest dt scales with wall time so simulation speed stays at 100%.
- Smooths short-term timing jitter while following sustained frame-rate changes immediately.
- Audio and SFD movie playback use a continuous wall-time clock anchored to the same field timing, avoiding bursts or stutter.
- Can be disabled with `COLORS_DELTA_TIME=0`; tracing is available with `COLORS_DELTA_TIME_TRACE=1`.

### 4. Widescreen Support (Extremely Experimental)

- Uses Dolphin’s widescreen hack together with a centered 16:9 UI/HUD canvas transform for non-4:3 output.
- The 4:3 UI design is stretched to a 16:9 layout, then uniformly scaled and centered on the actual output screen; full-screen backgrounds keep covering the whole frame.
- Includes handling for queued UI quads, text glyphs, custom UI image widgets, OverFrame EF particles, the loading-screen 3D planet scene, and full-frame result backgrounds.
- Controlled by widescreen_hack in config.ini; module-side UI layout can be disabled separately with `COLORS_WIDESCREEN_HLE=0`.

### 5. Graphics Mods and Custom Texture Loading

- Both are enabled by default and live in the user directory (`%APPDATA%\ColorsRecomp` on Windows, `~/.local/share/ColorsRecomp` on Linux).
- `Load/GraphicMods/` holds Dolphin graphics mod JSON files, searched recursively.
- `Load/Textures/` holds custom/HD textures, searched recursively.
- An optional `SNCE8P` (or applicable game-ID) subfolder may be used, but assets can also be placed directly in the folders; the legacy layout still works.
- Texture hashes are derived from Sonic Colors itself, so packs made for other games do not match.

### 6. Dynamic Input Textures (controller button prompts)

- Dolphin dynamic input texture packs are loaded from `Load/DynamicInputTextures/` recursively.
- At boot, they are expanded into a generated folder under `Load/Textures/`, so the same `custom_textures` switch controls both custom textures and dynamic input prompts.
- Supports the optional game-ID subfolder layout as well.

### 7. Anti-Aliasing (MSAA and SSAA)

- Supports multisample anti-aliasing (MSAA) and supersampling anti-aliasing (SSAA) through the video configuration (`anti_aliasing`).
- The runtime parses the selected anti-aliasing mode, sets the corresponding MSAA sample count and SSAA flag, and reports the active mode in the log.

## Default paths

All paths below are relative to the ColorsRecomp user directory (`%APPDATA%\ColorsRecomp` on Windows, `~/.local/share/ColorsRecomp` on Linux). The user directory can be overridden with `--user-dir` or `MODERNGEKKO_USER`.

| Purpose | Windows | Linux | Contents |
| --- | --- | --- | --- |
| User directory | `%APPDATA%\ColorsRecomp` | `~/.local/share/ColorsRecomp` | Root for configuration, saves, screenshots, and loadable assets. |
| Installed game | `%APPDATA%\ColorsRecomp\Game` | `~/.local/share/ColorsRecomp/Game` | Extracted game files created by `--install`. |
| Main configuration | `%APPDATA%\ColorsRecomp\config.ini` | `~/.local/share/ColorsRecomp/config.ini` | Runtime and frontend settings (see the table below). |
| Default game pointer | `%APPDATA%\ColorsRecomp\default-game.txt` | `~/.local/share/ColorsRecomp/default-game.txt` | Optional path to the installed game root, written by the installer and used when `--game` is not given. |
| Game saves | `%APPDATA%\ColorsRecomp\Save` | `~/.local/share/ColorsRecomp/Save` | Sonic Colors save data. Legacy saves are migrated here automatically. |
| Screenshots | `%APPDATA%\ColorsRecomp\ScreenShots` | `~/.local/share/ColorsRecomp/ScreenShots` | In-game screenshots (`F10`), saved as timestamped PNG files. |
| Save states | `%APPDATA%\ColorsRecomp\StateSaves` | `~/.local/share/ColorsRecomp/StateSaves` | Save states managed by the runtime and launcher. |
| Graphics mods | `%APPDATA%\ColorsRecomp\Load\GraphicMods` | `~/.local/share/ColorsRecomp/Load/GraphicMods` | Dolphin graphics mod JSON files, searched recursively. |
| Custom textures | `%APPDATA%\ColorsRecomp\Load\Textures` | `~/.local/share/ColorsRecomp/Load/Textures` | Custom/HD textures, searched recursively; generated dynamic input textures are also placed here. |
| Dynamic input textures | `%APPDATA%\ColorsRecomp\Load\DynamicInputTextures` | `~/.local/share/ColorsRecomp/Load/DynamicInputTextures` | Dolphin dynamic input texture packs (controller button prompts), searched recursively. |

## Configuration file (`config.ini`)

The configuration file lives at `<user directory>/config.ini`. Missing files are created with the defaults below. Boolean values accept `true`/`false`, `yes`/`no`, `on`/`off`, or `1`/`0`.

| Section | Key | Default | Description |
| --- | --- | --- | --- |
| `[Video]` | `graphics_backend` | `Vulkan` on Linux; `Direct3D` on Windows; `Metal` on Apple silicon; `OpenGL` on Intel macOS | Graphics backend. Accepts `Vulkan`, `OpenGL`/`OGL`, and platform-specific `Direct3D`/`D3D`, `Direct3D12`/`D3D12`, or `Metal`.  |
| `[Video]` | `resolution_scale` | `1` | Internal resolution multiplier from `0.5` to `2.0`; accepts fractions (`0.8`) or percentages (`80%`). |
| `[Video]` | `fullscreen` | `true` | Open the game in fullscreen at startup. |
| `[Video]` | `vsync` | `true` | Enable vertical synchronization. |
| `[Video]` | `widescreen_hack` | `false` | Enable the experimental widescreen hack and UI layout. |
| `[Video]` | `60fps` | `true` | Enable the 60 FPS patch. `enable_60fps` is accepted as an alias. |
| `[Video]` | `anti_aliasing` | `None` | Anti-aliasing mode: `None`, `MSAAx2`/`MSAAx4`/`MSAAx8`, or `SSAAx2`/`SSAAx4`/`SSAAx8`. |
| `[Video]` | `graphics_mods` | `true` | Enable graphics mods from `Load/GraphicMods/`. `enable_graphics_mods` is accepted as an alias. |
| `[Video]` | `custom_textures` | `true` | Enable custom textures and dynamic input textures. `enable_custom_textures` and `texture_loading` are accepted as aliases. |
| `[Input]` | `controller1`–`controller4` | *(empty)* | SDL controller device names for players 1–4. The legacy `controller` key is also accepted for a single controller. |
| `[Debug]` | `show_stats` | `false` | Show the performance statistics overlay (also toggled in-game with `F12`). |
| `[Debug]` | `show_fps_in_title` | `false` | Show the current FPS in the window title. |
| `[Netplay]` | `nickname` | `Player` | Netplay player name (1–30 characters). |
| `[Netplay]` | `address` | `127.0.0.1` | Netplay host address (IPv4 address or hostname). |
| `[Netplay]` | `port` | `2626` | Netplay port (`1`–`65535`). |
| `[Netplay]` | `buffer` | `auto` | Netplay input buffer: `auto` or a frame count from `1` to `20`. |

## Keyboard Bindings

| GameCube Controller | Keyboard |
| --- | -- |
| Button A                    | X         |
| Button B                     | Z          |
| Button X                      | C           |
| Button Y                        | V            |
| Button Z                                | D             |
| Left Joystick Up                                        | Arrow Up              |
| Left Joystick Down                                                        | Arrow Down                      |
| Left Joystick Left                                                                          | Arrow Left                                |
| Left Joystick Right                                                                                            | Arrow Light                                          |

## Hotkeys

| Key | Action |
| --- | -|
| F10    | Take ScreenShot       |
| F11       | Toggle Fullscreen                      |
| F12          | Show/Hide Stats                                       |

## Building

**NOTE 1:** To correctly build the project you need to get your original copy of Sonic Colors (NTSC-U `SNCE8P`, PAL `SNCP8P`, or NTSC-J `SNCJ8P`) and extract its content into the `game` directory. The executable is identical across regions, so one module build supports all three disc IDs.

**NOTE 2:** This project was built to work on Linux based OS. However, it's possible to build on Windows using Windows Subsystem for Linux (WSL).

### Step 0: Install Dependencies
- Debian:
`sudo apt update && sudo apt install git python cmake ninja-build`
- Fedora:
`sudo dnf install git python cmake ninja-build`
- Arch Linux:
`sudo pacman -S git python cmake ninja`

### Step 1: Clone the Repository
```
git clone --recursive https://github.com/aleprime2007/ColorsRecomp
cd ColorsRecomp
```

If you already cloned without submodules, initialize them:
```
git submodule update --init --recursive
git -C vendor/dolphin submodule update --init --recursive
```

The runtime sources are part of this repository; `vendor/dolphin` is the
Dolphin/RecompCore checkout that supplies the chassis, GXRuntime and the
module template.

### Step 2: Recompile `game/sys/main.dol`
The `recompiled/` tree is generated output and is not tracked by Git. Recreate it (or refresh it after changing the game or DolRecomp) with the bundled DolRecomp:

```
cd vendor/dolphin/DolRecomp
cmake -S . -B build
cmake --build build
build/dolrecomp ../../../game/sys/main.dol SNCE8P ../../../recompiled
cd ../../..
```

The build expects `recompiled/generated/generated.h`, `generated_smc.txt` and `chunks/*.c`.

### Step 3: Build
```
cmake -S . -B build -G Ninja
cmake --build build -j
```

This builds two things with bounded inner parallelism (so an unbounded `-j`
does not OOM the machine):

- **ModernGekko** in `build/moderngekko-build/` (the runner and its runtime),
- the per-game static-recomp module `gSNCE8P_recomp.so` in
  `build/module-build/`, copied next to the runner and into `build/modules/`.

The regional disc IDs are configured by `MODERNGEKKO_REQUIRED_DISK_ID_NTSCU`
(`SNCE8P`), `MODERNGEKKO_REQUIRED_DISK_ID_PAL` (`SNCP8P`) and
`MODERNGEKKO_REQUIRED_DISK_ID_NTSCJ` (`SNCJ8P`) in `CMakeLists.txt`. A module
built for any of these regions is accepted for the other two.

### Step 4: Run
```
build/moderngekko-build/ColorsRecomp
```

Press **Alt+Enter** to toggle fullscreen and **Esc** to quit. The launcher's
"Start in fullscreen" checkbox (or `fullscreen=true` in `config.ini`) opens the
game fullscreen directly.

Environment overrides for the runner script:

| Variable | Meaning |
| --- | --- |
| `MODERNGEKKO_VIDEO` | Graphics backend (`OGL`, `Null`, ...) |
| `MODERNGEKKO_GAME` | Extracted game root |
| `MODERNGEKKO_USER` | ColorsRecomp user directory |
| `MODERNGEKKO_MODULE` | Explicit `g*_recomp.so` path |
| `MODERNGEKKO_EXTRA` | Extra runner arguments |

### Batched dispatch

The module runs several guest blocks per ModernGekko dispatch to amortise the
chassis' per-block verification, timing and exception polling. Batches stop
early at every boundary the chassis must observe: guest exceptions, MMU/MMIO
accesses, instruction fallbacks, cache operations and handled HLE calls.

| Variable | Default | Meaning |
| --- | --- | --- |
| `COLORS_BATCH_DISPATCH` | on | Set to `0` for exact one-block-per-dispatch behaviour |
| `COLORS_BATCH_CYCLES` | `64` | Stop a batch after roughly this many guest cycles |
| `COLORS_BATCH_BLOCKS` | `64` | Hard cap on blocks per dispatch |

Batching is disabled automatically for REL modules, dispatch tracing
(`STATICRECOMP_TRACE_FILE`), dispatch sampling
(`STATICRECOMP_DISPATCH_SAMPLES`) and lockstep verification
(`STATICRECOMP_LOCKSTEP`), which all assume one block per dispatch.
