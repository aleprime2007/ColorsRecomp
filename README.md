# Sonic Colors Recompiled

Sonic Colors Recompiled is a project that aims to port the original **Sonic Colors** from the Nintendo Wii to PC. It runs the game on **ModernGekko**, a Dolphin-derived runtime for static recompilations.

## Building
**NOTE 1:** To correctly build the project you need to get your original copy of Sonic Colors (SNCE8P) and extract its content into the `game` directory.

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

### Step 4: Run
```
tools/run_moderngekko.sh
```

or use the CMake target:

```
cmake --build build --target run-colors
```

Environment overrides for the runner script:

| Variable | Default | Meaning |
| --- | --- | --- |
| `MODERNGEKKO_VIDEO` | `Vulkan` | Graphics backend (`OGL`, `Null`, ...) |
| `MODERNGEKKO_GAME` | `./game` | Extracted game root |
| `MODERNGEKKO_USER` | `build/moderngekko-user` | ModernGekko user directory |
| `MODERNGEKKO_MODULE` | auto | Explicit `g*_recomp.so` path |
| `MODERNGEKKO_EXTRA` | empty | Extra runner arguments |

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

### Idle-loop skipping

A recompiled game runs its own OS scheduler. When every guest thread is
blocked — normally waiting for the next VI field or decrementer tick — the
kernel idle thread spins on `__OSReschedule`, and emulating that spin keeps the
host CPU core busy for no guest progress. The runtime points the core at the
idle loop's post-reschedule PC so `CoreTiming::Idle()` can fast-forward to the
next scheduled event instead. Sonic Colors (`SNCE8P`) is configured by default;
the batch dispatcher stops at the same PC so the chassis performs the skip.

| Variable | Default | Meaning |
| --- | --- | --- |
| `COLORS_IDLE_PC` | per-title (`SNCE8P`: `0x803EBF50`) | Idle-loop PC; `0` disables skipping, any other value overrides |
