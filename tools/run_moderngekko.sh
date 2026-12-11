#!/usr/bin/env sh
# Run Sonic Colors on the ModernGekko runtime with the per-game module built
# by the top-level CMake project.
#
#   tools/run_moderngekko.sh [build-dir]
#
# Environment:
#   MODERNGEKKO_VIDEO   graphics backend (default: Vulkan; try OGL/Null)
#   MODERNGEKKO_GAME    game root passed to --game (default: <repo>/game)
#   MODERNGEKKO_USER    ColorsRecomp user directory (default: <build>/ColorsRecomp-user)
#   MODERNGEKKO_MODULE  explicit module path (default: module beside the runner)
#   MODERNGEKKO_EXTRA   extra runner arguments (word-split) appended
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD=${1:-"$ROOT/build"}

EXE="$BUILD/moderngekko-build/ColorsRecomp"
MODULE=${MODERNGEKKO_MODULE:-}
if [ -z "$MODULE" ]; then
    MODULE=$(ls "$BUILD"/moderngekko-build/g*_recomp.so 2>/dev/null | head -n 1 || true)
fi
if [ -z "$MODULE" ]; then
    MODULE=$(ls "$BUILD"/modules/g*_recomp.so 2>/dev/null | head -n 1 || true)
fi
USERDIR=${MODERNGEKKO_USER:-"$BUILD/ColorsRecomp-user"}
GAME=${MODERNGEKKO_GAME:-"$ROOT/game"}
VIDEO=${MODERNGEKKO_VIDEO:-Vulkan}

if [ ! -x "$EXE" ]; then
    echo "error: $EXE not found." >&2
    echo "build it with: cmake --build '$BUILD' --target colors_recomp" >&2
    exit 1
fi
if [ -z "$MODULE" ] || [ ! -f "$MODULE" ]; then
    echo "error: no g*_recomp module found under $BUILD." >&2
    echo "build it with: cmake --build '$BUILD' --target colors_recomp" >&2
    exit 1
fi
if [ ! -d "$GAME" ]; then
    echo "error: game root '$GAME' not found (set MODERNGEKKO_GAME)." >&2
    exit 1
fi

mkdir -p "$USERDIR"

# The runner accepts an explicit module path through STATICRECOMP_MODULE (the
# same override RecompCore used), so the module does not have to be copied into
# <user-dir>/StaticRecompModules/.
# shellcheck disable=SC2086
exec env STATICRECOMP_MODULE="$MODULE" \
    "$EXE" \
    --game "$GAME" \
    --user-dir "$USERDIR" \
    --graphics "$VIDEO" \
    ${MODERNGEKKO_EXTRA:-}
