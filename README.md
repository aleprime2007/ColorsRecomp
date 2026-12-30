![Colors Recompiled Logo](resources/logo.png)

---

Colors Recompiled is a project that aims to port the original **Sonic Colors** from the Nintendo Wii to PC. It runs the game on [ModernGekko](https://github.com/ExpansionPak/ModernGekko), a Dolphin-derived runtime for static recompilations.

## Installation

### Step 1: Dump the game

To install the game you must dump your own copy of Sonic Colors from a Nintendo Wii. You can use the NTSC-U (USA), PAL (Europe) or NTSC-J (Japan) version of the game.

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

- **Support for 4K**
- **60 FPS**
- **Delta-time pacing for variable frame rates**
- **Widescreen Support (Extremely Experimental)**
- **Graphics Mods and Custom Texture Loading**
- **Dynamic Input Textures (controller button prompts)**
- **Anti-Aliasing (MSAA and SSAA)**


### Graphics Mods, Textures and Input Prompts

Graphics mods, custom textures and dynamic input textures are enabled by
default. Everything lives in the user directory (`%APPDATA%\ColorsRecomp` on
Windows, `~/.local/share/ColorsRecomp` on Linux):

| Path | Contents |
| --- | --- |
| `Load/GraphicMods/` | Graphics mods (Dolphin graphics mod JSON files, searched recursively) |
| `Load/Textures/` | Custom/HD textures for Sonic Colors (searched recursively) |
| `Load/DynamicInputTextures/` | Dolphin dynamic input texture packs (button prompts, searched recursively) |

The game-ID subfolder (`Load/Textures/SNCE8P/`, `Load/GraphicMods/SNCE8P/`,
`Load/DynamicInputTextures/SNCE8P/`) is optional: assets can be placed directly
in the directories above, and the legacy subfolder layout still loads.

Dynamic input textures are expanded at boot into `Load/Textures/<generated
folder name>/`, so the same `custom_textures` switch controls both.

Texture names are derived from the game's own hashes, so packs built for other
games (for example Sonic Generations) do not match Sonic Colors. Use a
Colors-specific pack, or dump and upscale this game's textures.

### Delta-time pacing

With the 60 FPS patch enabled, the runtime measures the real VI field interval
and feeds it back into the game's step-length divisor (`0x808F2D90`). At 60 FPS
this is the normal 1/60 s step. The game step scales with wall time both below
and above 60 FPS, so simulation speed stays at 100% even when the host runs at
higher frame rates. Short-term timing jitter is smoothed, while sustained frame
rate changes are followed immediately. The HLE audio/movie clock uses a
continuous wall-time tick clock anchored to the same field timing, keeping audio
playback and SFD movies in real time without bursts or stutter.

Disable with `COLORS_DELTA_TIME=0`; `COLORS_DELTA_TIME_TRACE=1` logs the
measured raw field time, smoothed step, divisor, and resulting guest `dt`.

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
