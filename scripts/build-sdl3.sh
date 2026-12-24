#!/usr/bin/env bash
# build-sdl3.sh [all|provenance|fetch|macosx|iphoneos|iphonesimulator|xros|xrsimulator]...
#
# Static SDL3 for every Project Midas target. Upstream 1.1.0 pins SDL 3.4.18
# (origin/main .github/workflows/main.yml SDL3_VERSION / SDL3_SRC_SHA1); this
# builds the same release tarball, checked against the same sha1.
#
# Output: work/deps-sdl3-<sdk>/{lib/libSDL3.a,include/SDL3/*.h}. Real
# directories, separate from the SDL2 ones: work/deps-{iphoneos,iphonesimulator,
# xros,xrsimulator} are symlinks into sibling projects and are never written.
#
# The provenance section is (re)written into work/deps-PROVENANCE.md before
# anything is fetched, and on every run. bootstrap-deps.sh rewrites that file
# from scratch and then calls `build-sdl3.sh provenance` to put it back.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SDL_VERSION=3.4.18
SDL_TAG="release-$SDL_VERSION"
SDL_SHA1=847b04b4db4c1f8e4c8f55df90728a62f701adeb
SDL_COMMIT=829a65d769d935c4852f8159e964312c0957260a
SDL_URL="https://github.com/libsdl-org/SDL/releases/download/$SDL_TAG/SDL3-$SDL_VERSION.tar.gz"
WORK=work/sdl3
TARBALL="$WORK/SDL3-$SDL_VERSION.tar.gz"
SRC="$WORK/src"

provenance() {
  local f=work/deps-PROVENANCE.md
  mkdir -p work; touch "$f"
  if grep -q '^<!-- sdl3:begin -->$' "$f"; then
    sed -i '' '/^<!-- sdl3:begin -->$/,/^<!-- sdl3:end -->$/d' "$f"
  fi
  cat >> "$f" <<EOP
<!-- sdl3:begin -->

## SDL3 $SDL_VERSION (1.1.0, scripts/build-sdl3.sh)

- Source: $SDL_URL
  sha1 \`$SDL_SHA1\` (the value upstream Midas CI checks),
  git tag \`$SDL_TAG\` = commit \`$SDL_COMMIT\`
  of https://github.com/libsdl-org/SDL.git.
- \`sdl3/\`: the tarball, the patched source (\`src/\`) and the CMake build
  trees. \`deps-sdl3-{macosx,iphoneos,iphonesimulator,xros,xrsimulator}/\`:
  static libSDL3.a + headers. All real directories and all safe to delete.
- Local changes: every \`patches/sdl3/*.patch\`, in name order.
- Re-fetch and rebuild: \`scripts/build-sdl3.sh all\`.
<!-- sdl3:end -->
EOP
}

fetch() {
  mkdir -p "$WORK"
  [ -f "$TARBALL" ] || { curl -fL --retry 3 -o "$TARBALL.part" "$SDL_URL"; mv "$TARBALL.part" "$TARBALL"; }
  echo "$SDL_SHA1  $TARBALL" | shasum -a 1 -c - >/dev/null || { echo "FATAL: sha1 mismatch on $TARBALL" >&2; exit 1; }
  # Clean tree + patches every time: a half-applied tree is worse than a slow one.
  rm -rf "$SRC"; mkdir -p "$SRC"
  tar -xzf "$TARBALL" --strip-components=1 -C "$SRC"
  local p
  for p in patches/sdl3/*.patch; do
    [ -e "$p" ] || continue
    patch -d "$SRC" -p1 --fuzz=0 --no-backup-if-mismatch < "$p"
  done
}

build() {
  local sdk="$1" sysname="" min want extra=()
  # LC_BUILD_VERSION platforms: 1 macOS, 2 iOS, 7 iOS sim, 11 xrOS, 12 xrOS sim.
  # Floors: app/project.yml (iOS 15.0) and the ANGLE xrOS slices (26.0).
  case "$sdk" in
    macosx)          min=11.0; want=1 ;;
    iphoneos)        sysname=iOS; min=15.0; want=2 ;;
    iphonesimulator) sysname=iOS; min=15.0; want=7 ;;
    xros)            sysname=visionOS; min=26.0; want=11 ;;
    xrsimulator)     sysname=visionOS; min=26.0; want=12 ;;
    *) echo "unknown target $sdk" >&2; exit 1 ;;
  esac
  if [ -n "$sysname" ]; then
    # OPENGLES off: GL is ANGLE's. SDL's iOS GLES backend is EAGL, which would
    #   put OpenGLES.framework and its gl* symbols back in the link beside
    #   ANGLE's. SDL3 already forces it off on visionOS.
    # HIDAPI off: on iOS it is only the BLE Steam Controller, i.e. a
    #   CBCentralManager that kills an app without a Bluetooth usage string.
    #   Pads come through GCController. Also off on visionOS by SDL's choice.
    #   SDL_hid_* still link, as stubs that fail.
    # CAMERA, RENDER off: unused, and they pull in CoreMedia and CoreVideo.
    extra+=("-DCMAKE_SYSTEM_NAME=$sysname" -DSDL_OPENGLES=OFF -DSDL_HIDAPI=OFF
            -DSDL_CAMERA=OFF -DSDL_RENDER=OFF)
  fi
  local prefix="$ROOT/work/deps-sdl3-$sdk" bld="$WORK/build-$sdk"
  rm -rf "$bld" "$prefix"
  echo "== SDL3 $SDL_VERSION $sdk"
  cmake -S "$SRC" -B "$bld" -G Ninja ${extra[@]+"${extra[@]}"} \
    -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$min" -DCMAKE_BUILD_TYPE=Release \
    -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF \
    -DSDL_EXAMPLES=OFF -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    > "$bld.cfg.log" 2>&1 || { tail -30 "$bld.cfg.log" >&2; exit 1; }
  cmake --build "$bld" > "$bld.build.log" 2>&1 || { grep -E 'error|FAILED' "$bld.build.log" | head -40 >&2; exit 1; }
  cmake --install "$bld" >> "$bld.build.log" 2>&1

  # Check the Mach-O platform and floor of every object, not the SDK flags.
  local lib="$prefix/lib/libSDL3.a" got
  got="$(otool -l "$lib" | awk '/LC_BUILD_VERSION/{f=1} f&&/^ *platform /{p=$2} f&&/^ *minos /{print p, $2; f=0}' | sort -u)"
  [ "$got" = "$want $min" ] || { echo "FATAL: $lib is '$got', expected '$want $min'" >&2; exit 1; }
  echo "   OK $lib ($(stat -f %z "$lib") bytes, platform/minos $got)"
}

[ $# -gt 0 ] || set -- all
provenance
[ "$*" = provenance ] && exit 0
fetch
[ "$*" = fetch ] && exit 0
for t in "$@"; do
  case "$t" in
    all) for s in macosx iphoneos iphonesimulator xros xrsimulator; do build "$s"; done ;;
    fetch|provenance) ;;
    *) build "$t" ;;
  esac
done
