#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-app.sh - builds, tests and packs an Office System tool of one's own, from its Lisa Pascal source,
# on the PC: no Workshop, no serial transfer, no exec files and no LisaEm.
#
#   tools/lisa/lisa-app.sh [-c lisa-app.conf] build|floppy|test|all [--update-ref]
#
#   build     the units compiled and linked with the Lisa Pascal cross compiler (as lisa-lpcc.sh does for Aurora68's
#             own tools), in seconds: OUT/NAME.OBJ. Stops at the first error, with the compiler's own words
#   floppy    OUT/NAME.dc42: the program put on a copy of the last release's floppy (FLOPPY_TEMPLATE), which brings
#             the tool's phrase file and icon. The program is padded to the length the template gave it: on a
#             floppy image lisaput.py replaces a file only by one of the same length
#   test      the floppy put in the drive of a Lisa running the stock Office System in lisarun (lisa-software.sh: the
#             icon duplicated and carried to the hard disk, as a person does it), the tool then opened, and its screen
#             compared with a reference (REF, a PBM). The first run, or --update-ref, makes the reference
#   all       the three, in that order
#
# The config is a shell file in the app's folder (default ./lisa-app.conf), relative paths taken from there:
#
#   NAME="1000 Miles"            what the desktop shows; also the floppy's name
#   TOOL=202                     the tool's number (its files are {T202}Obj ...)
#   PREFIX=MILES                 the Lisa folder the units are in: MILES/LOGIC.TEXT, from src/MILES-LOGIC.TEXT
#   SRC=src                      the folder of NAME-UNIT.TEXT files
#   UNITS="LOGIC ICONS ..."      compile order: a unit before those that use it, the main program last
#   LINK="MAIN GLOBALS ..."      link order: the main program first. IOSPASLIB and SYS1LIB follow by themselves
#   FLOPPY_TEMPLATE=dist/x.dc42  a floppy of the same tool already made (it has the phrase file and the icon)
#   REF=tests/lisa/opened.pbm    the reference screen
#   MAXDIFF=0                    how many pixels may differ from it (a game's random hand, a clock: raise it, or
#                                keep to a region with REGION="x0 y0 x1 y1", in pixels)
#
# Environment: LISA_HOME (the one-command build's folder, ~/Documents/aurora68-work/lisa-home: out/libs, out/kernel,
# out/office, roms), LPCC (a checkout of the cross compiler; build/lpcc by tools/lisa/lisa-lpcc-get.sh), OUT
# (build/lisa-app in the app's folder).
#
# Backstory (20 December 2026). The owner built apps (1000 Miles, Lisa Store, AI Chat) by starting LisaEm, running
# the Workshop, sending the source over a serial line, compiling there, then another LisaEm to see it and a third
# step to make the floppy. Tried on 1000 Miles: the cross compiler built all seven units with no error, the 25,436
# bytes of code are the same, byte for byte, as the Workshop's; in lisarun the tool opens and plays; and from the
# floppy on the stock Office System its screen is the Workshop's pixel for pixel. Not done: the phrase file
# (the Lisa's Alert tool) and the icon are the template's.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
py="python3 -I"

conf=lisa-app.conf
if [ "$1" = -c ]; then conf=$2; shift 2; fi
cmd=$1; shift || true
update=
[ "$1" = --update-ref ] && update=1
case $cmd in build|floppy|test|all) ;; *) sed -n '/^#   tools/,/^#   all /p' "$0" | sed 's/^# *//' >&2; exit 2 ;; esac
[ -f "$conf" ] || { echo "lisa-app: no $conf" >&2; exit 2; }
appdir=$(cd "$(dirname "$conf")" && pwd)
cd "$appdir"
# shellcheck disable=SC1090
. "$appdir/$(basename "$conf")"
: "${NAME:?}" "${TOOL:?}" "${PREFIX:?}" "${UNITS:?}" "${LINK:?}"
SRC=${SRC:-src}
MAXDIFF=${MAXDIFF:-0}
LISA_HOME=${LISA_HOME:-$HOME/Documents/aurora68-work/lisa-home}
OUT=${OUT:-$appdir/build/lisa-app}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
slug=$(printf %s "$NAME" | tr -c 'A-Za-z0-9\n' '-' | tr 'A-Z' 'a-z')

do_build() {
    lpcc=${LPCC:-$(sh "$here/lisa-lpcc-get.sh")}
    libs=$LISA_HOME/out/libs
    psys=$LISA_HOME/out/kernel/psyscall.obj
    for f in Intrinsic.Lib Sys1Lib.Obj IOSPasLib.Obj SysCall.Obj PRLib.Obj; do
        [ -f "$libs/$f" ] || { echo "lisa-app: no $libs/$f (LISA_HOME= the one-command build's folder)" >&2; exit 2; }
    done
    [ -f "$psys" ] || { echo "lisa-app: no $psys" >&2; exit 2; }
    w=$OUT/work
    rm -rf "$w"
    mkdir -p "$w/boot" "$w/$PREFIX" "$w/OBJECT"
    cp "$libs/Intrinsic.Lib" "$libs/Sys1Lib.Obj" "$libs/SysCall.Obj" "$libs/PRLib.Obj" "$w/boot/"
    cp "$libs/IOSPasLib.Obj" "$w/boot/iospaslib.obj"
    cp "$psys" "$w/OBJECT/PSYSCALL.OBJ"
    LISA_BOOT=$w/boot
    export LISA_BOOT
    for u in $UNITS; do
        cp "$appdir/$SRC/$PREFIX-$u.TEXT" "$w/$PREFIX/$u.TEXT" || exit 2
    done
    for u in $UNITS; do
        (cd "$w" && $py "$lpcc/pascal/lpc.py" "$PREFIX/$u" '' "$PREFIX/$u" < /dev/null > "$u.log" 2>&1) || true
        if ! grep -q 'no errors found' "$w/$u.log"; then
            tail -20 "$w/$u.log" >&2
            echo "lisa-app: $PREFIX/$u was not compiled ($w/$u.log)" >&2
            exit 1
        fi
    done
    parts=
    for u in $LINK; do parts="$parts $PREFIX/$u"; done
    rm -f "$OUT/$PREFIX.OBJ"
    # shellcheck disable=SC2086 # $parts: names without spaces
    (cd "$w" && $py "$lpcc/linker/lisalinker.py" -o "$OUT/$PREFIX.OBJ" $parts IOSPASLIB SYS1LIB < /dev/null > link.log 2>&1) || true
    [ -s "$OUT/$PREFIX.OBJ" ] || { tail -20 "$w/link.log" >&2; echo "lisa-app: not linked ($w/link.log)" >&2; exit 1; }
    g=$(sed -n 's/.*main globals \([0-9]*\), unit globals \([0-9]*\).*/\1 \2/p' "$w/link.log")
    set -- $g
    if [ $# -eq 2 ] && [ $(($1 + $2)) -gt 32768 ]; then
        rm -f "$OUT/$PREFIX.OBJ"
        echo "lisa-app: $(($1 + $2)) bytes of globals: A5 reaches 32,768" >&2
        exit 1
    fi
    big=$(awk '$1 == "segment" { n = 0; for (i = 2; i < NF; i++) if ($(i + 1) == "bytes,") n = $i
                                 if (n > 32767) print $2, n }' "$w/link.log")
    [ -z "$big" ] || { rm -f "$OUT/$PREFIX.OBJ"; echo "lisa-app: a code segment past the 32,767 bytes Lisa OS loads: $big" >&2; exit 1; }
    echo "lisa-app: build: $UNITS: $(wc -c < "$OUT/$PREFIX.OBJ") bytes, globals ${g:+$(($1 + $2))}"
}

do_floppy() {
    [ -f "$OUT/$PREFIX.OBJ" ] || do_build
    [ -n "$FLOPPY_TEMPLATE" ] && [ -f "$appdir/$FLOPPY_TEMPLATE" ] || { echo "lisa-app: FLOPPY_TEMPLATE= is not a floppy" >&2; exit 2; }
    tmpl=$appdir/$FLOPPY_TEMPLATE
    want=$($py "$here/lisafs.py" "$tmpl" | awk -v n="{T$TOOL}Obj" 'tolower($NF) == tolower(n) { print $1 }')
    [ -n "$want" ] || { echo "lisa-app: $FLOPPY_TEMPLATE has no {T$TOOL}Obj" >&2; exit 2; }
    have=$(wc -c < "$OUT/$PREFIX.OBJ" | tr -d ' ')
    if [ "$have" -gt "$want" ]; then
        echo "lisa-app: the program is $have bytes and the template's room for it $want: the floppy needs a template with more room" >&2
        exit 1
    fi
    $py - "$OUT/$PREFIX.OBJ" "$OUT/padded.obj" "$want" << 'EOF'
import sys
d = open(sys.argv[1], 'rb').read()
open(sys.argv[2], 'wb').write(d + b'\0' * (int(sys.argv[3]) - len(d)))
EOF
    $py "$here/lisaput.py" "$tmpl" "$OUT/$slug.dc42" --replace "{T$TOOL}Obj=$OUT/padded.obj" > "$OUT/floppy.log" 2>&1 ||
        { cat "$OUT/floppy.log" >&2; exit 1; }
    $py "$here/lisafs.py" "$OUT/$slug.dc42" get "{T$TOOL}Obj" "$OUT/check.obj"
    cmp -s "$OUT/check.obj" "$OUT/padded.obj" || { echo "lisa-app: the floppy does not hold the program" >&2; exit 1; }
    echo "lisa-app: floppy: $OUT/$slug.dc42 ($(wc -c < "$OUT/$slug.dc42" | tr -d ' ') bytes; the program padded from $have to $want)"
}

do_test() {
    [ -f "$OUT/$slug.dc42" ] || do_floppy
    off=$LISA_HOME/out/office
    for f in lisa-profile.dc42 lisa-pm.bin installed-desktop.pbm; do
        [ -f "$off/$f" ] || { echo "lisa-app: no $off/$f: the stock Office System of the one-command build" >&2; exit 2; }
    done
    lisarun=$top/build/lisa/lisarun
    [ -x "$lisarun" ] || "$here/build.sh" > /dev/null 2>&1
    rm -rf "$OUT/stock" "$OUT/floppies"
    mkdir -p "$OUT/floppies"
    cp "$OUT/$slug.dc42" "$OUT/floppies/"
    # lisa-software.sh's own verdict reads the menu bar and takes a tool with a bar of its own (every game) for a
    # Lisa that went down: only the screen it leaves, OUT/stock/tN/opened.pbm, is used here
    "$here/lisa-software.sh" --roms "$LISA_HOME/roms" --profile "$off/lisa-profile.dc42" --pm "$off/lisa-pm.bin" \
        --desktop "$off/installed-desktop.pbm" --software "$OUT/floppies" --out "$OUT/stock" --one-by-one \
        > "$OUT/test.log" 2>&1 || true
    shot=$OUT/stock/t$TOOL/opened.pbm
    [ -f "$shot" ] || { tail -8 "$OUT/test.log" >&2; echo "lisa-app: test: the Lisa made no screen with the tool open ($OUT/test.log)" >&2; exit 1; }
    ref=$appdir/${REF:-tests/lisa/opened.pbm}
    if [ -n "$update" ] || [ ! -f "$ref" ]; then
        mkdir -p "$(dirname "$ref")"
        cp "$shot" "$ref"
        echo "lisa-app: test: reference screen made: $ref"
        $py "$here/lisa-app-png.py" "$shot" "$OUT/opened.png" 2> /dev/null || true
        return 0
    fi
    $py "$here/lisa-app-png.py" "$shot" "$OUT/opened.png" 2> /dev/null || true
    n=$($py "$here/lisa-app-png.py" --diff "$shot" "$ref" ${REGION:-})
    if [ "$n" -le "$MAXDIFF" ]; then
        echo "lisa-app: test: passed: $n pixels differ from $REF (at most $MAXDIFF); the screen: $OUT/opened.png"
    else
        echo "lisa-app: test: FAILED: $n pixels differ from $REF (at most $MAXDIFF); the screen: $OUT/opened.png" >&2
        exit 1
    fi
}

case $cmd in
build) do_build ;;
floppy) do_build; do_floppy ;;
test) do_build; do_floppy; do_test ;;
all) do_build; do_floppy; do_test ;;
esac
