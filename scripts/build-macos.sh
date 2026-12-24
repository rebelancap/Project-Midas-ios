#!/usr/bin/env bash
# build-macos.sh [video|headless] [-- extra cmake args]
#
# The Mac arm64 oracle (1.1.0; until then the two cmake lines of
# docs/port-ios/12 and 15, against Homebrew's SDL2).
#
#   scripts/build-macos.sh            -> build-mac/ProjectMidas           (SDL3 + desktop OpenGL)
#   scripts/build-macos.sh headless   -> build-mac/headless/ProjectMidas  (no SDL at all)
#
# BUILD=<dir> builds elsewhere, TYPE=<CMAKE_BUILD_TYPE> defaults to Debug.
#
# SDL3 is our own static 3.4.18 (work/deps-sdl3-macosx, scripts/build-sdl3.sh),
# the version the iOS and visionOS slices use, not whatever Homebrew has today.
# A static SDL does not bring its frameworks along, so they come from its own
# sdl3.pc.
#
# Running it: always muted, SDL_AUDIODRIVER=dummy SDL_AUDIO_DRIVER=dummy plus
# volumes 0 in build-mac/midas.ini (docs/port-ios/15 section 5).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

KIND=video
case "${1:-}" in video|headless) KIND="$1"; shift ;; esac
[ "${1:-}" = "--" ] && shift || true

ARGS=(-G Ninja "-DCMAKE_BUILD_TYPE=${TYPE:-Debug}")
if [ "$KIND" = headless ]; then
  BUILD="${BUILD:-build-mac/headless}"
  ARGS+=(-DGE_HEADLESS=ON -DGE_VIDEO=OFF)
else
  BUILD="${BUILD:-build-mac}"
  DEPS="$ROOT/work/deps-sdl3-macosx"
  test -f "$DEPS/lib/libSDL3.a" || { echo "FATAL: no $DEPS/lib/libSDL3.a (scripts/build-sdl3.sh macosx)" >&2; exit 1; }
  FRAMEWORKS="$(sed -n 's/^Libs:.*-lSDL3 *//p' "$DEPS/lib/pkgconfig/sdl3.pc")"
  [ -n "$FRAMEWORKS" ] || { echo "FATAL: no Libs: line in $DEPS/lib/pkgconfig/sdl3.pc" >&2; exit 1; }
  ARGS+=(-DGE_VIDEO=ON
         "-DSDL3_INCLUDE_DIR=$DEPS/include"
         "-DSDL3_LIBRARY=$DEPS/lib/libSDL3.a"
         "-DCMAKE_EXE_LINKER_FLAGS=$FRAMEWORKS")
fi

cmake -S . -B "$BUILD" "${ARGS[@]}" "$@"
cmake --build "$BUILD" -j"$(sysctl -n hw.ncpu)"
test -x "$BUILD/ProjectMidas" || { echo "FATAL: no $BUILD/ProjectMidas" >&2; exit 1; }
echo "oracle OK -> $BUILD/ProjectMidas"
