#!/usr/bin/env bash
# ref_shots.sh - a fixed set of Mac oracle screenshots, reproducible from env
# alone (made for the upstream 1.1.0 merge).
#
# Every view runs a COPY of the binary in its own scratch root (the engine's
# root is the exe's real directory), so build-mac's midas.ini, saves and device
# records are never touched. Always muted: SDL's dummy audio driver, volumes 0.
# Fixed tick, seed 1, no render thread: two runs of one binary give the same
# pixels, so before/after shots can be compared byte for byte.
#
# Usage: scripts/port/ref_shots.sh <out dir> [view ...]      (default: all views)
# Env:   BIN (build-mac/ProjectMidas), GE_ROM, ASSETS (build-mac: the converted
#        sidecars and gamecontrollerdb), LAYER (build-mac/headless/xbla),
#        PACKS (work/texturepacks/extract), SAVE (an eeprom.bin to start from),
#        EXTRA_DISPLAY, EXTRA_VIDEO (more ini lines, "key=value\n"), EXTRA_ENV,
#        PHASE (172), KEEP=1 keeps the scratch roots.
# The boot submits 170-172 graphics tasks in its first 180 frames depending on
# wall-clock timing, which shifts a level view by a swap or two. A level view is
# retaken (at most 12 times) until that count is PHASE (any = take the first); the count is printed.
# Across game versions the idle head sway draws from a random stream that differs, which turns the
# camera by up to half a degree: EXTRA_DISPLAY='head_roll=0\n' takes it out of both.
# GE_HIDPI=0: the SDL3 build asks for a high-density drawable, 1.0.3 did not.
# Out:   <view>/shot_*.png, <view>/engine.log, <view>/command.txt, <view>/midas.ini
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build-mac/ProjectMidas}"
ROM="${GE_ROM:-$HOME/dev/GoldenEye-Decomp-ios/engine/data/ge007.ntsc-final.z64}"
ASSETS="${ASSETS:-$ROOT/build-mac}"
LAYER="${LAYER:-$ROOT/build-mac/headless/xbla}"
PACKS="${PACKS:-$ROOT/work/texturepacks/extract}"
PACK=GoldenEye-007-HD-master
PHASE="${PHASE:-172}"

[ $# -ge 1 ] || { sed -n '2,28p' "$0"; exit 2; }
mkdir -p "$1"; OUT="$(cd "$1" && pwd)"; shift
[ -x "$BIN" ] && [ -f "$ROM" ] || { echo "ref_shots: missing $BIN or $ROM" >&2; exit 2; }
WORK="$(mktemp -d "${TMPDIR:-/tmp}/midas-ref.XXXXXX")"
trap '[ "${KEEP:-0}" = 1 ] || rm -rf "$WORK"' EXIT
fail=0

# view <name> <xbla 0|1> <pack 0|1> <swaps a-b> <GE_FRAMES> <env...>
view() {
    local name="$1" xbla="$2" pack="$3" range="$4" frames="$5"; shift 5
    [ -z "$WANT" ] || case " $WANT " in *" $name "*) ;; *) return ;; esac
    local r="$WORK/$name" o="$OUT/$name" f rc try phase
    mkdir -p "$r/Data/Saves" "$o"
    rm -f "$o"/shot_*.png
    cp "$BIN" "$r/ProjectMidas"
    for f in pccg-ntsc-final pcmodels-ntsc-final pcconvert.stamp; do ln -s "$ASSETS/Data/$f" "$r/Data/$f"; done
    for f in gamecontrollerdb.txt gamecontrollerdefault.txt midas_ini_help.txt; do ln -s "$ASSETS/$f" "$r/$f"; done
    ln -s "$LAYER" "$r/xbla"
    [ -z "${SAVE:-}" ] || cp "$SAVE" "$r/Data/Saves/eeprom.bin"
    {
        printf '[display]\nmusic_volume=0\nsfx_volume=0\nfullscreen=0\nvsync=0\nmaxfps=30\n%b[video]\nXblaModels=%s\n' "${EXTRA_DISPLAY:-}${XD:-}" "$xbla"
        printf '%b' "${EXTRA_VIDEO:-}"
        if [ "$pack" = 1 ]; then
            ln -s "$PACKS" "$r/texturepacks"
            printf 'TexturePack=%s\n' "$PACK"
        fi
    } >"$r/midas.ini"
    cp "$r/midas.ini" "$o/midas.ini"
    set -- SDL_AUDIODRIVER=dummy SDL_AUDIO_DRIVER=dummy GE_HIDPI=0 GE_NOMSGBOX=1 GE_NOINPUT=1 GE_WINDOW=1280x720 GE_FIXEDTICK=1 \
        GE_SEED=1 GE_RENDERTHREAD=0 GE_SHOTRANGE="$range" GE_FRAMES="$frames" "$@" ${EXTRA_ENV:-}
    printf 'env GE_ROM=<rom> %s ./ProjectMidas\n' "$*" >"$o/command.txt"
    for try in $(seq 12); do
        rm -f "$r"/shot_*.bmp
        (cd "$r" && env GE_ROM="$ROM" "$@" timeout -s KILL 240 ./ProjectMidas >"$o/engine.log" 2>&1)
        rc=$?
        phase=$(sed -n 's/^ge: frame 180 | gfx tasks submitted \([0-9]*\).*/\1/p' "$o/engine.log" | head -1)
        case "$*" in *GE_STAGE=*) [ "$PHASE" = any ] || [ "$phase" = "$PHASE" ] && break ;; *) break ;; esac
    done
    for f in "$r"/shot_*.bmp; do
        [ -f "$f" ] && magick "$f" "$o/$(basename "$f" .bmp).png"
    done
    f=$(ls "$o"/shot_*.png 2>/dev/null | wc -l | tr -d ' ')
    printf '%-15s rc %d, %d shots, %d GL error lines, phase %s (take %d)\n' "$name" "$rc" "$f" \
        "$(grep -aci 'gl error' "$o/engine.log")" "$phase" "$try"
    if [ "$rc" -ne 0 ] || [ "$f" -eq 0 ]; then fail=1; fi
    [ "${KEEP:-0}" = 1 ] || rm -rf "$r"
}

WANT="$*"
D="GE_STAGE=dam GE_SKIPINTRO=1"
DOCK="GE_CHEATS=invuln,invis GE_SPAWNXYZ=775,-556,-5427,180,-10"
R92="GE_SPAWNXYZ=770,-700,-3630,272.3,18 GE_AUTOFIRE=700"          # shoots out a lamp at swap ~959
FAC="GE_STAGE=facility GE_SKIPINTRO=1 GE_SPAWNXYZ=815,-425,956,0 GE_AUTOFIRE=600"
WATCH="GE_AUTOSTART=1 GE_AUTOSTART_AFTER=840 GE_AUTOSTART_UNTIL=849"
#    name          xbla pack swaps    frames env
view title         0 0 300-300   400
view menu-files    0 0 700-700   800  GE_MENU=files
view menu-select   0 0 700-700   800  GE_MENU=select
view menu-options  0 0 700-700   800  GE_MENU=options
view menu-missions 0 0 700-700   800  GE_MENU=imissions               # with SAVE=: the folder's progress
view dam-start     0 0 500-502   600  $D
view dam-dock      0 0 700-720   800  $D $DOCK
view dam-watch     0 0 1150-1150 1250 $D $WATCH
view facility      0 0 595-625   700  $FAC
view dam-start-xbla 1 0 500-502  600  $D
view dam-dock-xbla 1 0 700-720   800  $D $DOCK
view dam-lamp-xbla 1 0 945-975   1050 $D $R92 GE_HDMSTATS=1
view dam-watch-xbla 1 0 1150-1150 1250 $D $WATCH
view facility-xbla 1 0 595-625   700  $FAC
view dam-start-hd  0 1 500-502   600  $D
# extprobe.c: a quad through our opcodes themselves (4 = depth bias + tile offset, 6 = character light)
view probe-4       0 0 500-502   600  $D GE_EXT_PROBE=4
view probe-6       0 0 500-502   600  $D GE_EXT_PROBE=6
# 1.1.0: one view for each renderer feature the first set does not reach. Only taken when named.
[ -n "$WANT" ] || exit $fail
PHASE=any   # other stages load at other counts, and these views stand still
S5="GE_SKIPINTRO=1 GE_CHEATS=invuln,invis"
view runway        0 0 500-502   600  GE_STAGE=runway $S5 GE_SPAWNXYZ=7301,-456,-9000,180,40   # sky dome
view runway-xbla   1 0 500-502   600  GE_STAGE=runway $S5 GE_SPAWNXYZ=7301,-456,-9000,180,40
view surface       0 0 500-502   600  GE_STAGE=surface $S5                                      # trees, sky dome
view surface-xbla  1 0 500-502   600  GE_STAGE=surface $S5
view frigate       0 0 500-502   600  GE_STAGE=frigate $S5                                      # railings
view frigate-xbla  1 0 500-502   600  GE_STAGE=frigate $S5
view jungle        0 0 500-502   600  GE_STAGE=jungle $S5                                       # foliage
view jungle-xbla   1 0 500-502   600  GE_STAGE=jungle $S5
view control       0 0 500-502   600  GE_STAGE=control $S5                                      # glass
view control-xbla  1 0 500-502   600  GE_STAGE=control $S5
view depot         0 0 500-502   600  GE_STAGE=depot $S5                                        # fences
view depot-xbla    1 0 500-502   600  GE_STAGE=depot $S5
view caverns-xbla  1 0 500-502   600  GE_STAGE=caverns $S5                                      # water, gratings
view dam-line      0 0 500-502   600  $D GE_CHEATS=linemode
XD='upscale_2d=1\n' view menu-select-xbr 0 0 700-700 800 GE_MENU=select
XD='upscale_2d=1\n' view dam-start-xbr  0 0 500-502 600  $D
XD='n64_aa=1\nmsaa=4\n' view dam-n64aa 0 0 500-502 600  $D
XD='mipmaps=1\nfiltering=trilinear\nanisotropy=8\nmsaa=4\n' view facility-tri-xbla 1 0 595-597 700 $FAC
view facility-hd   0 1 595-597   700  $FAC
exit $fail
