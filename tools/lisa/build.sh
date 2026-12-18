#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/build.sh — builds lisarun, the Lisa board on the host (docs/28-lisa.md), into a build folder.
#
# Backstory (13 December 2026): the Lisa mode was brought up on the host first; this builds it with the
# host's cc, generating Musashi's opcode tables (m68kops.c/.h) with its own m68kmake.
#   tools/lisa/build.sh [BUILD_DIR]        (default: build/lisa)
# (with lisascript.c, its script mode) and sonytest, the floppy drive's own test (BUILD_DIR/sonytest [IMAGE]), and datetest, the date mapping's.
# 14 December 2026: and profiletest, the ProFile's own pace (lisa_profile.h).
# The same day: and desktest, the larger screen's words (lisa_board.h, lisaSetDesktop).
# 15 December 2026: and cardtest, the host's own network card and LisaTCP's exchange call.
# 15 December 2026: and serialtest, Serial B's FujiNet and M: images.
# 15 December 2026: and colourtest, the colour plane.
# 15 December 2026: and slicetest, native calls taken in turns.
# 15 December 2026: and n68run, Riptide's LisaTCP.n68 on the board's 68000 for Riptide's LisaTCP tests.
# 16 December 2026: and patchtest, the changed-blocks push (lisa_patch.c; BUILD_DIR/patchtest [OLD NEW PATCH]).
# Then: BUILD_DIR/lisarun --hi 341-0175-H --lo 341-0176-H --io 341-0290-B --seconds 60 --screen out.pbm
#   tools/lisa/build.sh --if-old [BUILD_DIR]   only when lisarun is not there or is older than any of its sources
# (15 December 2026: the scripts that run lisarun looked only at lisarun.c and lisascript.c, and a board changed
# since, the colour plane's level 10, went on being run in its old form; every script now asks this way)
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
ifold=0
if [ "$1" = --if-old ]; then
    ifold=1
    shift
fi
out=${1:-$top/build/lisa}
src=$top/emu68/src/lisa
if [ "$ifold" = 1 ] && [ -x "$out/lisarun" ]; then
    old=0
    for f in "$src"/*.c "$src"/*.h "$src"/musashi/*.c "$src"/musashi/*.h "$top"/tools/lisa/*.c "$top"/tools/lisa/*.h "$0"; do
        if [ -f "$f" ] && [ "$out/lisarun" -ot "$f" ]; then
            old=1
            break
        fi
    done
    [ "$old" = 1 ] || exit 0
fi
cc=${CC:-cc}
mkdir -p "$out/gen"
$cc -O1 -w -o "$out/m68kmake" "$src/musashi/m68kmake.c"
"$out/m68kmake" "$out/gen" "$src/musashi/m68k_in.c" > /dev/null
flags="-O2 -g -std=gnu11 -I$src -I$src/musashi -I$out/gen"
for f in musashi/m68kcpu musashi/m68kdasm; do
    $cc $flags -w -c "$src/$f.c" -o "$out/$(basename $f).o"
done
$cc $flags -w -c "$out/gen/m68kops.c" -o "$out/m68kops.o"
for f in lisa_board lisa_mmu lisa_via lisa_cops lisa_date lisa_video lisa_fdc lisa_sony lisa_profile lisa_6504 lisa_scc; do
    $cc $flags -Wall -Wextra -Werror -c "$src/$f.c" -o "$out/$f.o"
done
$cc $flags -Wall -Wextra -Werror -I"$top/tools/lisa" -c "$top/tools/lisa/lisarun.c" -o "$out/lisarun.o"
$cc $flags -Wall -Wextra -Werror -c "$top/tools/lisa/lisascript.c" -o "$out/lisascript.o"
cd "$out"
$cc -o lisarun lisarun.o lisascript.o lisa_board.o lisa_mmu.o lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o \
    lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
$cc $flags -Wall -Wextra -Werror -o sonytest "$top/tools/lisa/sonytest.c" lisa_sony.o
$cc $flags -Wall -Wextra -Werror -o datetest "$top/tools/lisa/datetest.c" lisa_date.o
# the ProFile's own pace (lisaProfileMechanism)
$cc $flags -Wall -Wextra -Werror -o profiletest "$top/tools/lisa/profiletest.c" lisa_profile.o
# 16 December 2026: a few changed stretches of a disk image (lisa_patch.c, aurora68.py lisa put)
$cc $flags -Wall -Wextra -Werror -o patchtest "$top/tools/lisa/patchtest.c" "$src/lisa_patch.c"
# the script mode's blink rule (scripttest); it links the whole board, since lisascript.c drives one
$cc $flags -Wall -Wextra -Werror -I"$top/tools/lisa" -o scripttest "$top/tools/lisa/scripttest.c" lisascript.o lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# the larger screen's four words in I/O space (lisaSetDesktop); it too links the whole board
$cc $flags -Wall -Wextra -Werror -o desktest "$top/tools/lisa/desktest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 15 December 2026: the host's own network card and LisaTCP's exchange call (LISA_CALL_LTCP)
$cc $flags -Wall -Wextra -Werror -o cardtest "$top/tools/lisa/cardtest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 15 December 2026: Serial B's FujiNet (lisaSerialTick): bytes both ways through the host's card, and M: images
$cc $flags -Wall -Wextra -Werror -o serialtest "$top/tools/lisa/serialtest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 15 December 2026: the colour plane (LISA_CALL_COLOUR, lisaSetColour)
$cc $flags -Wall -Wextra -Werror -o colourtest "$top/tools/lisa/colourtest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 16 December 2026: LisaGraf reporting what it draws (LISA_CALL_COLOUR_DRAW, level 12)
$cc $flags -Wall -Wextra -Werror -o drawtest "$top/tools/lisa/drawtest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 15 December 2026: native calls taken in turns (lisa_board.c, nativeCall, LISA_NATIVE_SLICED)
$cc $flags -Wall -Wextra -Werror -o slicetest "$top/tools/lisa/slicetest.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
# 15 December 2026: LisaTCP's native provider on the board's 68000 (Riptide's LisaTCP.n68, its tests)
$cc $flags -Wall -Wextra -Werror -o n68run "$top/tools/lisa/n68run.c" lisa_board.o lisa_mmu.o \
    lisa_via.o lisa_cops.o lisa_date.o lisa_video.o lisa_fdc.o lisa_sony.o lisa_profile.o lisa_6504.o lisa_scc.o m68kcpu.o m68kops.o m68kdasm.o
echo "lisarun: $out/lisarun"
