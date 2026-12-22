#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-app.sh - builds, tests and packs an Office System tool of one's own, from its Lisa Pascal source,
# on the PC: no Workshop, no serial transfer, no exec files and no LisaEm.
#
#   tools/lisa/lisa-app.sh [-c lisa-app.conf] build|phrase|floppy|test|all [--update-ref] [--floppy FILE]
#
#   build     the units compiled and linked with the Lisa Pascal cross compiler (as lisa-lpcc.sh does for Aurora68's
#             own tools), in seconds: OUT/NAME.OBJ. Stops at the first error, with the compiler's own words
#   phrase    the phrase file (menus, alerts, status text) made from PHRASE_SRC by the Workshop's own Alert tool, run
#             in lisarun on the Workshop's disk (seconds): OUT/tool.phrase. Its output is the Workshop's, byte for byte
#   floppy    OUT/NAME.dc42: the program (and the phrase file, when there is a PHRASE_SRC) put on a copy of the last
#             release's floppy (FLOPPY_TEMPLATE), which brings the icon, at whatever length they now are (lisaput.py
#             reallocates); the files DROP names ({Tn}VERSIONS and the like, a build disk's own data) are removed
#   test      the floppy put in the drive of a Lisa running the stock Office System in lisarun (lisa-software.sh: the
#             icon duplicated and carried to the hard disk, as a person does it), the tool then opened, and its screen
#             compared with a reference (REF, a PBM). The first run, or --update-ref, makes the reference; with
#             REF_FLOPPY (say the last Workshop-built release) a missing reference is made from that floppy first.
#             "test --floppy FILE" tests that floppy and builds nothing
#   all       build, phrase (when there is a PHRASE_SRC), floppy and test, in that order
#
# The config is a shell file in the app's folder (default ./lisa-app.conf), relative paths taken from there:
#
#   NAME="1000 Miles"            what the desktop shows; also the floppy's name
#   TOOL=202                     the tool's number (its files are {T202}Obj ...)
#   PREFIX=MILES                 the Lisa folder the units are in: MILES/LOGIC.TEXT, from src/MILES-LOGIC.TEXT
#   SRC=src                      the folder of NAME-UNIT.TEXT files
#   UNITS="LOGIC ICONS ..."      compile order. Left out: read from SRC/PREFIX-COMP.TEXT
#   LINK="MAIN GLOBALS ..."      link order, main program first. Left out: from SRC/PREFIX-LINK.TEXT
#   LIBS="IOSPASLIB SYS1LIB"     libraries after them. Left out: those PREFIX-LINK.TEXT names, else these two
#   DROP="VERSIONS TRACE"        files to take off the release floppy ({Tn}NAME for each)
#   REF_FLOPPY=dist/old.dc42     where a missing reference screen comes from
#   PHRASE_SRC=src/X-ALERTS.TEXT the phrase file's source (none: the template's phrase file is kept)
#   FLOPPY_TEMPLATE=dist/x.dc42  a floppy of the same tool already made (it has the icon, and the phrase file when
#                                there is no PHRASE_SRC)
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
update= given=
while [ $# -gt 0 ]; do
    case $1 in
    --update-ref) update=1; shift ;;
    --floppy) given=$2; shift 2 ;;
    *) echo "lisa-app: unknown option $1" >&2; exit 2 ;;
    esac
done
case $cmd in build|phrase|floppy|test|all) ;; *) sed -n '/^#   tools/,/^#   all /p' "$0" | sed 's/^# *//' >&2; exit 2 ;; esac
[ -f "$conf" ] || { echo "lisa-app: no $conf" >&2; exit 2; }
appdir=$(cd "$(dirname "$conf")" && pwd)
cd "$appdir"
# shellcheck disable=SC1090
. "$appdir/$(basename "$conf")"
: "${NAME:?}" "${TOOL:?}" "${PREFIX:?}"
SRC=${SRC:-src}
MAXDIFF=${MAXDIFF:-0}
LISA_HOME=${LISA_HOME:-$HOME/Documents/aurora68-work/lisa-home}
OUT=${OUT:-$appdir/build/lisa-app}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
slug=$(printf %s "$NAME" | tr -c 'A-Za-z0-9\n' '-' | tr 'A-Z' 'a-z')

exec_files() {   # UNITS, LINK and LIBS not in the config: from the app's own Workshop exec files
    comp=$appdir/$SRC/$PREFIX-COMP.TEXT
    link=$appdir/$SRC/$PREFIX-LINK.TEXT
    [ -n "$UNITS" ] || [ ! -f "$comp" ] || UNITS=$($py "$here/lisa-app-exec.py" comp "$comp" "$PREFIX")
    [ -n "$LINK" ] || [ ! -f "$link" ] || LINK=$($py "$here/lisa-app-exec.py" link "$link" "$PREFIX")
    [ -n "$LIBS" ] || [ ! -f "$link" ] || LIBS=$($py "$here/lisa-app-exec.py" libs "$link" "$PREFIX")
    LIBS=${LIBS:-IOSPASLIB SYS1LIB}
    [ -n "$UNITS" ] && [ -n "$LINK" ] || { echo "lisa-app: no UNITS/LINK in the config and none in $SRC/$PREFIX-COMP/LINK.TEXT" >&2; exit 2; }
}

do_build() {
    exec_files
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
    for l in $LIBS; do
        f=$(find "$libs" -maxdepth 1 -iname "$l.Obj" | head -n 1)
        [ -n "$f" ] || { echo "lisa-app: the library $l is not in $libs" >&2; exit 2; }
        [ -f "$w/boot/$(basename "$f")" ] || cp "$f" "$w/boot/"
    done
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
    (cd "$w" && $py "$lpcc/linker/lisalinker.py" -o "$OUT/$PREFIX.OBJ" $parts $LIBS < /dev/null > link.log 2>&1) || true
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
    echo "lisa-app: build: $UNITS + $LIBS: $(wc -c < "$OUT/$PREFIX.OBJ" | tr -d ' ') bytes, globals ${g:+$(($1 + $2))}"
}

do_phrase() {
    [ -n "$PHRASE_SRC" ] || { echo "lisa-app: no PHRASE_SRC in the config" >&2; exit 2; }
    wk=$LISA_HOME/out/workshop
    for f in workshop-profile.dc42 workshop-pm.bin; do
        [ -f "$wk/$f" ] || { echo "lisa-app: no $wk/$f: the Workshop of the one-command build" >&2; exit 2; }
    done
    ph=$OUT/phrase
    rm -rf "$ph"
    mkdir -p "$ph/shots"
    # the Alert tool is on the Workshop's ninth disk
    found=
    for d in "$LISA_HOME"/workshop/*.dc42; do
        if $py "$here/lisafs.py" "$d" get ALERT "$ph/alert.obj" > /dev/null 2>&1; then found=1; break; fi
    done
    [ -n "$found" ] || { echo "lisa-app: no ALERT program on the Workshop's disks in $LISA_HOME/workshop" >&2; exit 2; }
    $py "$here/lisatext.py" to-lisa "$appdir/$PHRASE_SRC" "$ph/alerts.text"
    $py "$here/lisaput.py" "$wk/workshop-profile.dc42" "$ph/wk.dc42" "ALERT=$ph/alert.obj" "$PREFIX/ALERTS.TEXT=$ph/alerts.text" \
        > "$ph/put.log" 2>&1 || { cat "$ph/put.log" >&2; exit 1; }
    cp "$wk/workshop-pm.bin" "$ph/wk-pm.bin"
    cat > "$ph/phrase.lsc" << EOF2
busy 300
idle 5 900
type R
idle 3 300
type ALERT\\n
idle 5 600
type $PREFIX/ALERTS.TEXT\\n
idle 5 600
type {T$TOOL}\\n
idle 8 1200
shot \${OUT}/phrase.pbm
end
EOF2
    lisarun=$top/build/lisa/lisarun
    [ -x "$lisarun" ] || "$here/build.sh" > /dev/null 2>&1
    rom() { for f in "$LISA_HOME/roms/$1"*; do [ -f "$f" ] && { echo "$f"; return; }; done; echo "lisa-app: no ROM $1 in $LISA_HOME/roms" >&2; exit 2; }
    OUT="$ph" "$lisarun" --hi "$(rom 341-0175)" --lo "$(rom 341-0176)" --io "$(rom 341-0290)" --prom "$(rom 342-0172)" \
        --profile "$ph/wk.dc42" --pm "$ph/wk-pm.bin" --date now --years real --speed 16 --script "$ph/phrase.lsc" \
        --screen "$ph/last.pbm" > "$ph/run.log" 2>&1 || { tail -5 "$ph/run.log" >&2; echo "lisa-app: the Workshop's run did not finish ($ph/run.log)" >&2; exit 1; }
    $py "$here/lisa-app-png.py" "$ph/phrase.pbm" "$ph/phrase.png" 2> /dev/null || true
    if ! $py "$here/lisafs.py" "$ph/wk.dc42" get "{T$TOOL}PHRASE" "$OUT/tool.phrase" 2> /dev/null; then
        echo "lisa-app: the Alert tool made no phrase file: what it said is in $ph/phrase.png" >&2
        exit 1
    fi
    echo "lisa-app: phrase: $PHRASE_SRC: $(wc -c < "$OUT/tool.phrase" | tr -d ' ') bytes (the Alert tool's words: $ph/phrase.png)"
}

do_floppy() {
    [ -f "$OUT/$PREFIX.OBJ" ] || do_build
    [ -n "$FLOPPY_TEMPLATE" ] && [ -f "$appdir/$FLOPPY_TEMPLATE" ] || { echo "lisa-app: FLOPPY_TEMPLATE= is not a floppy" >&2; exit 2; }
    tmpl=$appdir/$FLOPPY_TEMPLATE
    pairs="{T$TOOL}Obj=$OUT/$PREFIX.OBJ"
    if [ -n "$PHRASE_SRC" ]; then
        [ -f "$OUT/tool.phrase" ] || do_phrase
        pairs="$pairs {T$TOOL}PHRASE=$OUT/tool.phrase"
    fi
    dels=
    listing=$($py "$here/lisafs.py" "$tmpl")
    for d in $DROP; do
        if printf '%s\n' "$listing" | awk -v n="{T$TOOL}$d" 'tolower($NF) == tolower(n) { found = 1 } END { exit !found }'; then
            dels="$dels --delete {T$TOOL}$d"
        fi
    done
    # shellcheck disable=SC2086 # $pairs and $dels: words without spaces
    $py "$here/lisaput.py" "$tmpl" "$OUT/$slug.dc42" --replace $pairs $dels > "$OUT/floppy.log" 2>&1 ||
        { cat "$OUT/floppy.log" >&2; exit 1; }
    $py "$here/lisafs.py" "$OUT/$slug.dc42" get "{T$TOOL}Obj" "$OUT/check.obj"
    cmp -s "$OUT/check.obj" "$OUT/$PREFIX.OBJ" || { echo "lisa-app: the floppy does not hold the program" >&2; exit 1; }
    echo "lisa-app: floppy: $OUT/$slug.dc42${dels:+ (removed:$(printf %s "$dels" | sed 's/ --delete//g'))}"
}

run_stock() {    # FLOPPY: installed on the stock Office System and opened; the screen's path is left in $shot
    off=$LISA_HOME/out/office
    for f in lisa-profile.dc42 lisa-pm.bin installed-desktop.pbm; do
        [ -f "$off/$f" ] || { echo "lisa-app: no $off/$f: the stock Office System of the one-command build" >&2; exit 2; }
    done
    lisarun=$top/build/lisa/lisarun
    [ -x "$lisarun" ] || "$here/build.sh" > /dev/null 2>&1
    rm -rf "$OUT/stock" "$OUT/floppies"
    mkdir -p "$OUT/floppies"
    cp "$1" "$OUT/floppies/"
    "$here/lisa-software.sh" --roms "$LISA_HOME/roms" --profile "$off/lisa-profile.dc42" --pm "$off/lisa-pm.bin" \
        --desktop "$off/installed-desktop.pbm" --software "$OUT/floppies" --out "$OUT/stock" --one-by-one --any-menu \
        > "$OUT/test.log" 2>&1 || true
    shot=$OUT/stock/t$TOOL/opened.pbm
    [ -f "$shot" ] || { tail -8 "$OUT/test.log" >&2; echo "lisa-app: test: the Lisa made no screen with the tool open ($OUT/test.log)" >&2; exit 1; }
    if grep -q "IS LEFT OUT" "$OUT/test.log"; then
        $py "$here/lisa-app-png.py" "$shot" "$OUT/opened.png" 2> /dev/null || true
        echo "lisa-app: test: FAILED: the tool did not open, or the Lisa failed ($OUT/test.log, $OUT/opened.png)" >&2
        exit 1
    fi
}

make_ref() {     # the last screen becomes the reference
    mkdir -p "$(dirname "$ref")"
    cp "$shot" "$ref"
    echo "lisa-app: test: reference screen made: $ref"
}

do_test() {      # [FLOPPY]
    ref=$appdir/${REF:-tests/lisa/opened.pbm}
    if [ -z "$1" ] && [ ! -f "$ref" ] && [ -z "$update" ] && [ -n "$REF_FLOPPY" ]; then
        run_stock "$appdir/$REF_FLOPPY"
        make_ref
    fi
    run_stock "${1:-$OUT/$slug.dc42}"
    $py "$here/lisa-app-png.py" "$shot" "$OUT/opened.png" 2> /dev/null || true
    if [ -n "$update" ] || [ ! -f "$ref" ]; then
        make_ref
        return 0
    fi
    n=$($py "$here/lisa-app-png.py" --diff "$shot" "$ref" ${REGION:-})
    if [ "$n" -le "$MAXDIFF" ]; then
        echo "lisa-app: test: passed: $n pixels differ from ${REF:-tests/lisa/opened.pbm} (at most $MAXDIFF); the screen: $OUT/opened.png"
    else
        echo "lisa-app: test: FAILED: $n pixels differ from ${REF:-tests/lisa/opened.pbm} (at most $MAXDIFF); the screen: $OUT/opened.png" >&2
        exit 1
    fi
}

case $cmd in
build) do_build ;;
phrase) do_phrase ;;
floppy) rm -f "$OUT/tool.phrase"; do_build; do_floppy ;;
test) if [ -n "$given" ]; then
          case $given in /*) ;; *) given=$appdir/$given ;; esac
          [ -f "$given" ] || { echo "lisa-app: no floppy $given" >&2; exit 2; }
          do_test "$given"
      else
          rm -f "$OUT/tool.phrase"; do_build; do_floppy; do_test
      fi ;;
all) rm -f "$OUT/tool.phrase"; do_build; do_floppy; do_test ;;
esac
