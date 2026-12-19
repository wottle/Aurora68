#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-sys2lib.sh - builds the Lisa's second system library, SYS2LIB (the table editor LisaCalc,
# LisaGraph and LisaList draw their tables with, and the database underneath), from the owner's copy of Apple's
# source release with the cross compiler, with tools/lisa/edits/colour-calc.edits: negative numbers in red on
# Aurora68's screen (docs/28-lisa.md, section 88).
#
# Backstory (17 December 2026). The owner said "LisaCalc next". LisaCalc's cells are drawn by the table editor's
# shoCell in SYS2LIB, so the colour had to go there. The release has lost the exec files that compiled and linked
# this library too; what it keeps is the link map of Apple's build (the 16 objects in order, and in which of the
# library's 8 segments each routine went) and the exec file that assembled its three assembly files.
# tools/lisa/lisalib.py --library sys2lib reads those, puts the units in the order their USES clauses need, and
# works out the segment map from the objects and the link map. The cross compiler takes the compile-time
# variables SYS1LIB's units set (fSymOK) only from a unit's own object, so the 24 units of SYS1LIB that these
# use are compiled first for their interfaces (they are not linked). Built without the rules (--plain), six of
# the eight segments are, byte for byte, those of the SYS2LIB on the Office System's disks; TEcold and openclos
# differ by a few instructions and a routine's debugging name: the disks' library was built from slightly later
# source than the release's (in TEcold, a check in the routine that writes a table to the Clipboard). The
# library's segments call each other's routines at their addresses, so the rules, which make TEwork1 (where
# shoCell is) longer, change TESCROLL and TEcold too. The library that goes onto the disk is therefore the disk's
# own with only what the rules change (lisalib.py relink): TEwork1 and TESCROLL from the build with the rules (both
# are Apple's byte for byte without them), TEcold Apple's with its 23 calls into TEwork1 moved (the same move
# turns our plain build's TEcold into the one built with the rules exactly, or the build stops), the other five
# segments Apple's. The disk's library directory (INTRINSIC.LIB) is changed as the Workshop's IUManager would
# change it (lisalib.py iuinstall, which gives, byte for byte, the directory IUManager wrote for SYS1LIB in
# tools/lisa/lisa-syslib.sh).
#
#   tools/lisa/lisa-sys2lib.sh --lpcc DIR --libs DIR --src DIR --office FILE --out DIR [--plain]
#
# --src is the top of the release (the folder holding LISA_OS), --lpcc the cross compiler's checkout
# (tools/lisa/lisa-lpcc-get.sh), --libs the Workshop's libraries (tools/lisa/lisahost.py boot), --office an Office
# System ProFile (read, never written): its SYS2LIB.OBJ, INTRINSIC.LIB and SYSTEM.UNPACK. The results, in DIR:
# sys2lib.obj and intrinsic.lib, to go over the disk's files of those names (with --plain only the build without
# the rules is made, in DIR/plain, and compared):
#
#   python3 -I tools/lisa/lisaput.py lisa-profile.dc42 new-profile.dc42 --replace SYS2LIB.OBJ=DIR/sys2lib.obj \
#       INTRINSIC.LIB=DIR/intrinsic.lib
#
# and map.txt, the cross linker's map of the build with the rules. Like everything built from Apple's source, the
# results stay on the owner's computer.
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
    *) echo "lisa-sys2lib: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$src" ] || [ -z "$office" ] || [ -z "$out" ] || [ -z "$lpcc" ] || [ -z "$libs" ]; then
    sed -n '/^#   tools\/lisa\/lisa-sys2lib.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
fi
if [ ! -d "$src/LISA_OS/LIBS/LIBTE" ]; then
    echo "lisa-sys2lib: $src/LISA_OS/LIBS/LIBTE is missing: --src is the folder that holds LISA_OS" >&2
    exit 2
fi
py="python3 -I"
fs="$py $top/tools/lisa/lisafs.py"
host="$py $top/tools/lisa/lisahost.py"
lib="$py $top/tools/lisa/lisalib.py --library sys2lib"
obj="$py $top/tools/lisa/lisaobj.py"
for f in "$lpcc/pascal/lpc.py" "$libs/$(ls "$libs" 2> /dev/null | grep -i -x intrinsic.lib)"; do
    if [ ! -f "$f" ]; then
        echo "lisa-sys2lib: $f is not there: --lpcc is the cross compiler's checkout, --libs the Workshop's" >&2
        echo "  libraries (tools/lisa/lisahost.py boot)" >&2
        exit 2
    fi
done
mkdir -p "$out/office"
rm -f "$out/sys2lib.obj" "$out/intrinsic.lib" "$out/map.txt"
for name in SYS2LIB.OBJ INTRINSIC.LIB SYSTEM.UNPACK; do
    if ! $fs "$office" get "$name" "$out/office/$name" > /dev/null 2>&1; then
        echo "lisa-sys2lib: $office has no $name: --office is an Office System ProFile" >&2
        exit 2
    fi
done

# build MODE: the library from the release (MODE plain) or with the rules and the two calls (MODE colour), in
# $out/MODE: MODE/sys2lib.obj, MODE/map.txt
build() {
    mode=$1
    dir=$out/$mode
    edits=
    [ "$mode" = plain ] || edits="--edits $top/tools/lisa/edits/colour-calc.edits"
    mkdir -p "$dir"
    rm -f "$dir/sys2lib.obj" "$dir/map.txt"
    # shellcheck disable=SC2086 # $edits holds --edits FILE (a name without spaces)
    $lib prepare "$src" "$dir/src" $edits
    work=$dir/host
    if [ -d "$work" ]; then
        mkdir -p "$out/old"
        mv "$work" "$out/old/host-$mode.$(date +%s)"
    fi
    $host tree "$dir/src/list.txt" "$work" > /dev/null
    mkdir -p "$work/LIB"
    [ "$mode" = plain ] || cp "$top/tools/lisa/lisacalc/a68te.text" "$work/LIBTE/A68TE.TEXT"
    # the plan's assembly lines name a segment, which the cross compiler's make does not take
    {
        sed 's/^assemb \([^ ]*\) \([^ ]*\) .*/asm \1 \2/' "$dir/src/plan.txt"
        [ "$mode" = plain ] || echo 'asm LIBTE/A68TE LIBTE/A68TE'
    } > "$dir/plan.txt"
    echo "lisa-sys2lib: $mode: compiling $(grep -c '^comp' "$dir/plan.txt") units and assembling" \
        "$(grep -c '^asm' "$dir/plan.txt") files with the cross compiler (the logs in $work/logs)"
    if ! $host make "$lpcc" "$boot" "$work" "$dir/plan.txt" "$dir/missing.txt" > /dev/null ||
            [ -s "$dir/missing.txt" ]; then
        echo "lisa-sys2lib: not made: $(awk '{print $3}' "$dir/missing.txt" | tr '\n' ' ')(the logs in $work/logs)" >&2
        exit 1
    fi
    # each assembled file in the segment the release's exec file gave it, as the Workshop's ChangeSeg did
    {
        grep '^assemb' "$dir/src/plan.txt" | awk '{print $3, $4}'
        [ "$mode" = plain ] || echo 'LIBTE/A68TE TEwork1'
    } | while read -r object segment; do
        [ "$segment" = - ] && continue
        mv "$work/$object.OBJ" "$work/$object.ASM"
        $obj chseg "$work/$object.ASM" "$work/$object.OBJ" "$segment" 2> /dev/null ||
            $obj chseg "$work/$object.ASM" "$work/$object.OBJ" "$segment" all
    done
    inputs=$(cat "$dir/src/inputs.txt")
    [ "$mode" = plain ] || inputs="$inputs LIBTE/A68TE"
    # shellcheck disable=SC2086 # $inputs holds Lisa names (without spaces)
    maps=$($lib segmaps "$src" $(for o in $inputs; do echo "$work/$o.OBJ"; done) | awk '{printf "-s %s=%s ", $1, $2}')
    # shellcheck disable=SC2086 # $maps and $inputs hold options and names without spaces
    if ! $host link "$lpcc" "$boot" "$work" LIB/SYS2LIB -i --iulib "$out/office/INTRINSIC.LIB" $maps \
            -m LIB/MAP.TXT $inputs IOSPASLIB SYS1LIB > "$dir/link.log" 2>&1; then
        tail -n 5 "$dir/link.log" >&2
        echo "lisa-sys2lib: the link did not succeed (the log in $dir/link.log)" >&2
        exit 1
    fi
    cp "$work/LIB/SYS2LIB.OBJ" "$dir/sys2lib.obj"
    cp "$work/LIB/MAP.TXT" "$dir/map.txt"
    $obj code "$dir/sys2lib.obj" | sort > "$dir/code.txt"
    same=$(grep -c -x -F -f "$out/code-office.txt" "$dir/code.txt" || true)
    echo "lisa-sys2lib: $mode: $same of $(wc -l < "$dir/code.txt" | tr -d ' ') segments hold, byte for byte, the code" \
        "of SYS2LIB on the ProFile ($(grep -v -x -F -f "$out/code-office.txt" "$dir/code.txt" | awk '{print $1}' |
        tr '\n' ' ')differ)"
}

boot=$out/boot
mkdir -p "$boot"
rm -f "$boot"/*
cp "$libs"/* "$boot/"
$obj code "$out/office/SYS2LIB.OBJ" "$out/office/SYSTEM.UNPACK" | sort > "$out/code-office.txt"
build plain
if [ "$plain" = 1 ]; then
    exit 0
fi
build colour

# programs reach TEwork1 through its jump vector: the entries the disk's programs know keep their places, the two
# calls come after them
awk '/^segment .TEwork1/ {f = 1; next} /^segment/ {f = 0} f && $1 == "entry" {print $2}' "$out/plain/map.txt" \
    > "$out/plain/vector.txt"
awk '/^segment .TEwork1/ {f = 1; next} /^segment/ {f = 0} f && $1 == "entry" {print $2}' "$out/colour/map.txt" \
    > "$out/colour/vector.txt"
if ! grep -v '^ZA68TE' "$out/colour/vector.txt" | cmp -s - "$out/plain/vector.txt" ||
        [ "$(tail -n 2 "$out/colour/vector.txt" | grep -c '^ZA68TE')" != 2 ]; then
    echo "lisa-sys2lib: TEwork1's jump vector does not begin with the entries it had ($out/*/vector.txt)" >&2
    exit 1
fi
$lib relink "$out/office/SYS2LIB.OBJ" "$out/office/SYSTEM.UNPACK" "$out/plain/sys2lib.obj" "$out/plain/map.txt" \
    "$out/colour/sys2lib.obj" "$out/colour/map.txt" "$out/sys2lib.obj"
$lib iuinstall "$out/office/INTRINSIC.LIB" "$out/sys2lib.obj" "$out/intrinsic.lib"
cp "$out/colour/map.txt" "$out/map.txt"
echo "lisa-sys2lib: done: $out/sys2lib.obj ($(wc -c < "$out/sys2lib.obj" | tr -d ' ') bytes) and $out/intrinsic.lib"
