#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-draw.sh - builds LisaDraw (APPS/APLD) from the owner's copy of Apple's source release with the
# cross compiler, with tools/lisa/edits/colour-draw.edits: shapes and text drawn in the colours LisaDraw's Color
# menus give them on Aurora68's screen, as Apple's colour printing drew them (docs/28-lisa.md, section 87).
#
# Backstory (17 December 2026). After LisaGraph (section 86) the owner was asked whether LisaDraw, which keeps a
# colour for every shape and gives it only to a printer, should be patched the same way, and said "Yes". LisaDraw
# is nineteen units of its own and one file of assembly, linked with the Workshop's libraries alone (no LisaCalc
# library as LisaGraph has), so this script is shorter than lisa-graph.sh: the units in the order of the release's
# build file (APLD/EXEC), linked in the order of its link list. Built without the rules (--plain), LisaDraw is the
# program on the LisaDraw disk of 1984 byte for byte, all sixteen segments, with no merges and no ordering modules.
#
#   tools/lisa/lisa-draw.sh --lpcc DIR --libs DIR --src DIR --out DIR [--office FILE] [--plain]
#
# --src is the top of the release (the folder holding APPS and LISA_OS), --lpcc the cross compiler's checkout
# (tools/lisa/lisa-lpcc-get.sh), --libs the Workshop's libraries (tools/lisa/lisahost.py boot), --office a ProFile
# with LisaDraw on it (read, never written): the program built is compared with it. The result, in DIR:
# lisadraw.obj and map.txt. It goes over LisaDraw's program on a ProFile that has LisaDraw:
#
#   python3 -I tools/lisa/lisaput.py lisa-profile.dc42 new-profile.dc42 --replace '{T4}obj=DIR/lisadraw.obj'
#
# Like everything built from Apple's source, the result stays on the owner's computer.
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
src= office= out= lpcc= libs= plain=0
while [ $# -gt 0 ]; do
    case "$1" in
    --src) src=$2; shift 2 ;;
    --office) office=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    --lpcc) lpcc=$2; shift 2 ;;
    --libs) libs=$2; shift 2 ;;
    --plain) plain=1; shift ;;
    *) echo "lisa-draw: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$src" ] || [ -z "$out" ] || [ -z "$lpcc" ] || [ -z "$libs" ]; then
    sed -n '/^#   tools\/lisa\/lisa-draw.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
fi
edits=
[ "$plain" = 1 ] || edits="--edits $top/tools/lisa/edits/colour-draw.edits"
# a file of the release by its folder and its name, whatever case the copy has it in
rel() {
    found=$(ls "$src/$1" 2> /dev/null | grep -i -x "$2" | head -n 1)
    [ -n "$found" ] && echo "$src/$1/$found"
}
syscall=$(rel LISA_OS/OS 'source-syscall\.text\.unix\.txt') || true
psyscall=$(rel LISA_OS/LIBS/LIBOS 'libos-psyscall\.text\.unix\.txt') || true
linkmap=$(rel 'LISA_OS/Linkmaps 3.0' 'linkmap-lisadraw\.text\.unix\.txt') || true
if [ -z "$(rel APPS/APLD 'apld-drw\.text\.unix\.txt')" ] || [ -z "$syscall" ] || [ -z "$psyscall" ]; then
    echo "lisa-draw: LisaDraw's source is missing: --src is the folder that holds APPS (APPS/APLD) and" >&2
    echo "  LISA_OS (OS/source-syscall, LIBS/LIBOS/libos-psyscall)" >&2
    exit 2
fi
py="python3 -I"
fs="$py $top/tools/lisa/lisafs.py"
host="$py $top/tools/lisa/lisahost.py"
for f in "$lpcc/pascal/lpc.py" "$libs/$(ls "$libs" 2> /dev/null | grep -i -x intrinsic.lib)"; do
    if [ ! -f "$f" ]; then
        echo "lisa-draw: $f is not there: --lpcc is the cross compiler's checkout, --libs the Workshop's" >&2
        echo "  libraries (tools/lisa/lisahost.py boot)" >&2
        exit 2
    fi
done
mkdir -p "$out/pick"
rm -f "$out/lisadraw.obj" "$out/map.txt" "$out"/pick/*.unix.txt
for f in "$src"/APPS/APLD/*.unix.txt; do
    case "$f" in
    *[Ss][Mm][Oo][Oo][Tt][Hh]*) ;;     # apld-smoothpoly is not part of the program
    *) cp "$f" "$out/pick/" ;;
    esac
done
cp "$syscall" "$psyscall" "$out/pick/"
# shellcheck disable=SC2086 # $edits holds an --edits FILE pair (a file name without spaces)
$py "$top/tools/lisa/lisasrc.py" prepare "$out/src" $edits "$out/pick"

work=$out/host
if [ -d "$work" ]; then
    mkdir -p "$out/old"
    mv "$work" "$out/old/host.$(date +%s)"
fi
$host tree "$out/src/list.txt" "$work" > /dev/null
[ "$plain" = 1 ] || cp "$top/tools/lisa/lisadraw/a68ld.text" "$work/APLD/A68LD.TEXT"

boot=$out/boot
mkdir -p "$boot"
rm -f "$boot"/*
cp "$libs"/* "$boot/"

# the units in the order of the release's own build file (APLD/EXEC)
{
    echo 'comp SOURCE/SYSCALL LIBOS/SYSCALL'
    echo 'comp SOURCE/SYSCALL OBJECT/SYSCALL'
    echo 'comp LIBOS/PSYSCALL LIBOS/PSYSCALL'
    echo 'asm APLD/68K APLD/68K'
    for u in HDR DMGR UTL TXT DAT DRW MNU SEL UOP DBX SCP SCR PRT FIO TRK CMD INT CTR MAIN; do
        echo "comp APLD/$u APLD/$u"
    done
    [ "$plain" = 1 ] || echo 'asm APLD/A68LD APLD/A68LD'
} > "$out/plan.txt"
echo "lisa-draw: compiling LisaDraw with the cross compiler (the logs in $work/logs)"
if ! $host make "$lpcc" "$boot" "$work" "$out/plan.txt" "$out/missing.txt" || [ -s "$out/missing.txt" ]; then
    echo "lisa-draw: not made: $(awk '{print $3}' "$out/missing.txt" | tr '\n' ' ')(the logs in $work/logs)" >&2
    exit 1
fi

asm=
[ "$plain" = 1 ] || asm=APLD/A68LD
# shellcheck disable=SC2086 # $asm holds a Lisa name without spaces
if ! $host link "$lpcc" "$boot" "$work" APLD/LISADRAW -m APLD/MAP.TXT APLD/68K APLD/DMGR APLD/CMD APLD/CTR \
        APLD/DAT APLD/DBX APLD/DRW APLD/FIO APLD/HDR APLD/INT APLD/MNU APLD/PRT APLD/SCR APLD/SCP APLD/SEL \
        APLD/TRK APLD/TXT APLD/UOP APLD/UTL APLD/MAIN $asm IOSPASLIB SYS1LIB IOSFPLIB SYS2LIB PRLIB \
        > "$out/link.log" 2>&1; then
    tail -n 5 "$out/link.log" >&2
    echo "lisa-draw: the link did not succeed (the log in $out/link.log)" >&2
    exit 1
fi
cp "$work/APLD/LISADRAW.OBJ" "$out/lisadraw.obj"
cp "$work/APLD/MAP.TXT" "$out/map.txt"

# beside Apple's LisaDraw, when the ProFile has it
if [ -n "$office" ] && $fs "$office" get '{T4}obj' "$out/lisadraw.apple" > /dev/null 2>&1 &&
        $fs "$office" get SYSTEM.UNPACK "$out/unpack.apple" > /dev/null 2>&1; then
    $py "$top/tools/lisa/lisaobj.py" code "$out/lisadraw.obj" > "$out/code-ours.txt"
    $py "$top/tools/lisa/lisaobj.py" code "$out/lisadraw.apple" "$out/unpack.apple" > "$out/code-apple.txt"
    same=$(grep -c -x -F -f "$out/code-apple.txt" "$out/code-ours.txt" || true)
    echo "lisa-draw: $same of $(wc -l < "$out/code-ours.txt" | tr -d ' ') segments hold, byte for byte," \
        "the code of LisaDraw on the ProFile"
    rm -f "$out/lisadraw.apple" "$out/unpack.apple"
fi
echo "lisa-draw: done: $out/lisadraw.obj ($(wc -c < "$out/lisadraw.obj" | tr -d ' ') bytes)"
