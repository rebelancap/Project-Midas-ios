#!/bin/bash
# bootstrap-deps.sh - recreate the gitignored dependencies under work/: ANGLE as
# SYMLINKS into sibling projects (nothing is copied)
# and SDL3 as real dirs, built here by scripts/build-sdl3.sh when missing.
#
# Adapted from GoldenEye-Decomp-ios scripts/bootstrap-deps.sh (round 9a,
# docs/port-ios/16-round9a-ios-engine.md). Round 30 (Phase 5) adds the donor's
# visionOS links and xcframework step (GoldenEye-Decomp-ios round 37a, D-340/
# D-341; docs/port-ios/40-round30-visionos.md). They are OPTIONAL: a machine
# without the xrOS sources still gets the iOS links, with a reason printed.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
mkdir -p work
link() { [ -e "$2" ] || { echo "MISSING source: $2" >&2; exit 1; }; ln -sfn "$2" "work/$1"; echo "work/$1 -> $2"; }
link angle-include        "$HOME/dev/realrtcw-ios/work/angle/include"
link angle-ios-simulator  "$HOME/dev/realrtcw-ios/work/angle/out/ios-arm64-simulator"
link angle-ios-device     "$HOME/dev/realrtcw-ios/work/angle/out/ios-arm64-device"
# SDL3 (since 1.1.0). Only the slices that are missing are built (about 15 s each;
# the tarball is fetched once). The SDL2 links of 1.0.3 (work/deps-{iphoneos,
# iphonesimulator,xros,xrsimulator}) are neither made nor touched here any more.
sdl3() {
	local s need=()
	for s in "$@"; do
		[ -f "work/deps-sdl3-$s/lib/libSDL3.a" ] || need+=("$s")
	done
	[ ${#need[@]} -eq 0 ] && { echo "SDL3 present: $*"; return 0; }
	scripts/build-sdl3.sh "${need[@]}"
}
sdl3 macosx iphoneos iphonesimulator
# visionOS (round 30). ANGLE xrOS slices from the same checkout (minos 26.0).
vision_deps() {
	local src
	for src in "$HOME/dev/realrtcw-ios/work/angle/out/visionos-arm64-simulator" \
	           "$HOME/dev/realrtcw-ios/work/angle/out/visionos-arm64-device"; do
		[ -e "$src" ] || { echo "no xrOS ANGLE slice at $src"; return 1; }
	done
	return 0
}
if reason="$(vision_deps)"; then
	link angle-visionos-simulator "$HOME/dev/realrtcw-ios/work/angle/out/visionos-arm64-simulator"
	link angle-visionos-device    "$HOME/dev/realrtcw-ios/work/angle/out/visionos-arm64-device"
	sdl3 xros xrsimulator || echo "visionOS deps: build-sdl3.sh failed" >&2
	# Its OWN xcframework pair (D-341): work/angle-xcframeworks (iOS) is shared
	# with every worktree's iOS build and is never rewritten from here.
	if [ ! -d work/angle-xcframeworks-visionos/libEGL.xcframework ]; then
		scripts/make-angle-xcframeworks.sh visionos \
			|| echo "visionOS deps: make-angle-xcframeworks.sh visionos failed" >&2
	fi
else
	echo "visionOS deps skipped: $reason" >&2
fi
cat > work/deps-PROVENANCE.md <<'EOP'
# work/ dependencies - provenance

All created by `scripts/bootstrap-deps.sh`, and every one is safe to delete
(rerun the script to restore it). The ANGLE entries are SYMLINKS into sibling
projects (the same sources as ~/dev/GoldenEye-Decomp-ios); SDL3 is built here
(last section).

- `angle-include` -> ~/dev/realrtcw-ios/work/angle/include (ANGLE EGL/GLES
  headers; the 18 GB ANGLE checkout keeps its own PROVENANCE there).
- `angle-ios-simulator`, `angle-ios-device` -> that checkout's
  `out/ios-arm64-{simulator,device}` (libEGL.framework + libGLESv2.framework,
  Metal backend).

zlib comes from the iOS SDK (`usr/lib/libz.tbd`); nothing is searched for on
the host.

visionOS (round 30, Phase 5; optional, skipped with a reason if absent):
- `angle-visionos-{simulator,device}` -> the same ANGLE checkout's
  `out/visionos-arm64-*` (platform 12 / 11, minos 26.0).
- `angle-xcframeworks-visionos/` is a real dir, built locally by
  `scripts/make-angle-xcframeworks.sh visionos` (small wrappers around the
  two slices above); safe to delete.

SDL2 2.32.8, 1.0.3 and older ONLY (nothing on the 1.1.0 tree reads it, and only
the bootstrap-deps.sh of those versions makes the links):
- `deps-iphonesimulator`, `deps-iphoneos` -> ~/dev/dhewm3-ios/work/deps-*
  (minos 15.0).
- `deps-{xrsimulator,xros}` -> ~/dev/perfect-dark-ios/work/deps-* (PD's
  visionos-compat.patch, platform 12 / 11, minos 26.0). Rebuild recipe if PD's
  copy goes away: `scripts/build-sdl2-visionos.sh` of 1.0.3.
EOP
# The file was just rewritten from scratch: put build-sdl3.sh's section back.
scripts/build-sdl3.sh provenance
echo OK
