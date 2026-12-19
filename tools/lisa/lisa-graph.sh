#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-graph.sh - builds LisaGraph (Business Graphics, APPS/APBG) from the owner's copy of Apple's
# source release with the cross compiler, with tools/lisa/edits/colour-graph.edits: bars, areas and pie slices
# filled in their colours on Aurora68's screen as Apple's colour printing filled them (docs/28-lisa.md, section 86).
#
# Backstory (16 December 2026). The owner asked to "see about patching some of the existing office Apps to have
# colour. LisaGraph being the obvious candidate". LisaGraph is five units of its own linked with LCORBGLIB, the
# intrinsic library it shares with LisaCalc. The library file the Office System installs has no interfaces in it
# (as with the Office's other libraries, only the Workshop's copies carry them), so ten of LisaCalc's units are
# compiled first for their interfaces (with three small units of the OS, as for the Desktop Manager); the cross
# compiler takes a unit's interface from its own object when no library file for it is on the boot volume. They
# are then linked as LCORBGLIB, an intrinsic library, with the segment and unit numbers of the Office's
# INTRINSIC.LIB and the release's sixteen segments (37 of the objects' segments moved into them, found from the
# release's link map, linkmap-lcorbglib): each comes out the length that map gives it. LisaGraph is linked against
# that library and the Workshop's others; at run time it uses the Office's own LCORBGLIB, as Apple's LisaGraph does.
# Built without the rules (--plain), and with BGLineSc merged into BGStacke and the segments put in the order of
# the release's link (modules of one RTS each, never linked, as lisa-filer.sh does), the program is Apple's
# LisaGraph on the LisaGraph disk of 1984 byte for byte, all ten segments. The Office's LCORBGLIB itself is a later
# build than the release's (each segment is a few hundred bytes longer); only its interface is used here.
#
#   tools/lisa/lisa-graph.sh --lpcc DIR --libs DIR --src DIR --office FILE --out DIR [--plain]
#
# --src is the top of the release (the folder holding APPS and LISA_OS), --lpcc the cross compiler's checkout
# (tools/lisa/lisa-lpcc-get.sh), --libs the Workshop's libraries (tools/lisa/lisahost.py boot), --office a ProFile
# with the Office System on it (read, never written): its INTRINSIC.LIB gives the numbers, and when LisaGraph is on
# it ({T2}obj) the program built is compared with it. The result, in DIR: lisagraph.obj and map.txt. It goes over
# LisaGraph's program on a ProFile that has LisaGraph:
#
#   python3 -I tools/lisa/lisaput.py lisa-profile.dc42 new-profile.dc42 --replace '{T2}obj=DIR/lisagraph.obj'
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
    *) echo "lisa-graph: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$src" ] || [ -z "$out" ] || [ -z "$lpcc" ] || [ -z "$libs" ] || [ -z "$office" ]; then
    sed -n '/^#   tools\/lisa\/lisa-graph.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
fi
edits=
[ "$plain" = 1 ] || edits="--edits $top/tools/lisa/edits/colour-graph.edits"
# a file of the release by its folder and its name, whatever case the copy has it in
rel() {
    found=$(ls "$src/$1" 2> /dev/null | grep -i -x "$2" | head -n 1)
    [ -n "$found" ] && echo "$src/$1/$found"
}
syscall=$(rel LISA_OS/OS 'source-syscall\.text\.unix\.txt') || true
psyscall=$(rel LISA_OS/LIBS/LIBOS 'libos-psyscall\.text\.unix\.txt') || true
filercomm=$(rel LISA_OS/LIBS/LIBFC 'libfc-filercomm\.text\.unix\.txt') || true
linkmap=$(rel 'LISA_OS/Linkmaps 3.0' 'linkmap-lcorbglib\.text\.unix\.txt') || true
if [ -z "$(rel APPS/APBG 'apbg-ttl\.text\.unix\.txt')" ] || [ -z "$(rel APPS/APLC 'aplc-mm-um\.text\.unix\.txt')" ] ||
        [ -z "$syscall" ] || [ -z "$psyscall" ] || [ -z "$filercomm" ]; then
    echo "lisa-graph: LisaGraph's source is missing: --src is the folder that holds APPS (APPS/APBG, APPS/APLC) and" >&2
    echo "  LISA_OS (OS/source-syscall, LIBS/LIBOS/libos-psyscall, LIBS/LIBFC/libfc-filercomm)" >&2
    exit 2
fi
py="python3 -I"
fs="$py $top/tools/lisa/lisafs.py"
host="$py $top/tools/lisa/lisahost.py"
for f in "$office" "$lpcc/pascal/lpc.py" "$libs/$(ls "$libs" 2> /dev/null | grep -i -x intrinsic.lib)"; do
    if [ ! -f "$f" ]; then
        echo "lisa-graph: $f is not there: --office is an Office System ProFile, --lpcc the cross compiler's checkout," >&2
        echo "  --libs the Workshop's libraries (tools/lisa/lisahost.py boot)" >&2
        exit 2
    fi
done
mkdir -p "$out/pick"
rm -f "$out/lisagraph.obj" "$out/map.txt" "$out"/pick/*.unix.txt
cp "$src"/APPS/APBG/apbg-*.unix.txt "$src"/APPS/APLC/aplc-*.unix.txt "$syscall" "$psyscall" "$filercomm" "$out/pick/"
# shellcheck disable=SC2086 # $edits holds an --edits FILE pair (a file name without spaces)
$py "$top/tools/lisa/lisasrc.py" prepare "$out/src" $edits "$out/pick"

work=$out/host
if [ -d "$work" ]; then
    mkdir -p "$out/old"
    mv "$work" "$out/old/host.$(date +%s)"
fi
$host tree "$out/src/list.txt" "$work" > /dev/null
# the release's names aplc/mm/... hold a folder, which the prepared names write as APLC/MM-...
mkdir -p "$work/APLC/MM"
for f in "$work"/APLC/MM-*.TEXT; do
    mv "$f" "$work/APLC/MM/${f##*/MM-}"
done
cp "$top/tools/lisa/lisagraph/a68bg.text" "$work/APBG/A68BG.TEXT"

# the boot volumes: the Workshop's libraries, and for the links the Office's INTRINSIC.LIB and our LCORBGLIB
boot=$out/boot
mkdir -p "$boot"
rm -f "$boot"/*
cp "$libs"/* "$boot/"
rm -f "$boot"/[Ll][Cc][Oo][Rr][Bb][Gg][Ll][Ii][Bb].[Oo][Bb][Jj]
$fs "$office" get INTRINSIC.LIB "$out/office-intrinsic.lib" > /dev/null

cat > "$out/plan.txt" << 'EOF2'
comp SOURCE/SYSCALL LIBOS/SYSCALL
comp SOURCE/SYSCALL OBJECT/SYSCALL
comp LIBOS/PSYSCALL LIBOS/PSYSCALL
comp APLC/MM/BGENV APLC/MM/BGENV
comp APLC/MM/UM APLC/MM/MATMGR
comp APLC/MM/INIT APLC/MM/PARSE
comp APLC/MM/CALC APLC/MM/CALC
comp APLC/MM/STUBS APLC/MM/STUBS
asm APLC/MM/LCASM APLC/MM/LCASM
comp APLC/FEGLOBALS APLC/FEGLOBALS
comp APLC/COMGR APLC/COMGR
comp APLC/TEEXEC APLC/TEEXEC
comp APLC/LCFEXEC APLC/LCFEXEC
comp APBG/GRAF2D APBG/GRAF2D
comp APBG/TTL APBG/TTL
comp APBG/BG1A APBG/BG1A
comp APBG/BG1 APBG/BG1
comp APBG/BG APBG/BG
asm APBG/A68BG APBG/A68BG
EOF2
echo "lisa-graph: compiling LisaGraph and the units of LisaCalc it uses with the cross compiler (the logs in $work/logs)"
if ! $host make "$lpcc" "$boot" "$work" "$out/plan.txt" "$out/missing.txt" || [ -s "$out/missing.txt" ]; then
    echo "lisa-graph: not made: $(awk '{print $3}' "$out/missing.txt" | tr '\n' ' ')(the logs in $work/logs)" >&2
    exit 1
fi

# LCORBGLIB, an intrinsic library: the objects' segments moved into the release's sixteen, as its link map has them
moves="Circling=debug2 FindDiBo=debug2 PrintDiB=debug2 StatusDi=debug2 funcHint=debug2 specialD=debug2"
moves="$moves showForm=debug2 LCcalcul=LCspecif LCmatMgr=LCspecif LCstatmg=LCspecif LCfexec=LCspecif"
moves="$moves calcBusi=LCxCalcs calcExtr=LCxCalcs calcLook=LCxCalcs calcRoun=LCxCalcs dateCalc=LCxCalcs"
moves="$moves calculat=matMgrSe fexec2=matMgrSe x80forma=matMgrSe compile=LCBG1res decompil=LCBG1res"
moves="$moves fexec=LCBG1res statmgr=LCBG1res ActDeAct=LCBG2res RWscrapC=LCBG2res DiSeg=specialC"
moves="$moves ColWidth=specialC undoCode=CutPaste scrapCod=CutPaste AlertPro=NEWSEG2 Scrollin=NEWSEG2"
moves="$moves attribut=NEWSEG2 pBreakCo=NEWSEG1 TxtCutPa=NEWSEG1 growCode=LCdebug splitCod=LCdebug FontChan=LCdebug"
args=
for m in $moves; do
    args="$args -s $m"
done
# shellcheck disable=SC2086 # $args holds -s OLD=NEW pairs
if ! $host link "$lpcc" "$boot" "$work" LCORBGLIB -i $args --iulib "$out/office-intrinsic.lib" -m LCMAP.TXT \
        APLC/MM/BGENV APLC/MM/MATMGR APLC/MM/PARSE APLC/MM/CALC APLC/MM/STUBS APLC/MM/LCASM APLC/FEGLOBALS \
        APLC/COMGR APLC/TEEXEC APLC/LCFEXEC IOSPASLIB IOSFPLIB SYS1LIB SYS2LIB PRLIB > "$out/lclink.log" 2>&1; then
    tail -n 5 "$out/lclink.log" >&2
    echo "lisa-graph: LCORBGLIB was not linked (the log in $out/lclink.log)" >&2
    exit 1
fi
if [ -n "$linkmap" ]; then
    $py - "$work/LCMAP.TXT" "$linkmap" << 'EOF'
import re, sys
ours = dict(re.findall(r"^segment '([^']*)' MMU \d+ \$[0-9A-F]+ (\d+) bytes", open(sys.argv[1]).read(), re.M))
apple = dict(re.findall(r'Linking segment: (\S+)\s+file \(JT\) seg:\s+\d+ size:\s+(\d+)',
                        open(sys.argv[2], encoding='latin-1').read()))
if ours != apple:
    sys.exit('lisa-graph: LCORBGLIB\'s segments are not those of the release\'s link map: %s' %
             sorted(set(ours.items()) ^ set(apple.items())))
print('lisa-graph: LCORBGLIB\'s %d segments have the lengths the release\'s link map gives them' % len(ours))
EOF
fi
cp "$work/LCORBGLIB.OBJ" "$boot/LCORBGLIB.OBJ"
cp "$out/office-intrinsic.lib" "$boot/$(ls "$boot" | grep -i -x intrinsic.lib)"

# LisaGraph: BGLineSc merged into BGStacke (the release's +M), the segments numbered in the release's order
for o in GRAF2D TTL BG1A BG1 BG; do
    $py "$top/tools/lisa/lisaobj.py" merge "$work/APBG/$o.OBJ" "$work/APBG/$o.new" BGLineSc=BGStacke > /dev/null
    mv "$work/APBG/$o.new" "$work/APBG/$o.OBJ"
done
mkdir -p "$work/ORDER"
n=0 order=
for seg in BGStacke BGInit BGPie BGAxis BGArea BGscroll BGprint BGCutPas BGTypeSt; do
    n=$((n + 1))
    printf '        .PROC   A68ORD%d\n        RTS\n        .END\n' "$n" > "$work/ORDER/O$n.TEXT"
    $host assemble "$lpcc" "$boot" "$work" "ORDER/O$n" "ORDER/O$n" > /dev/null
    $py "$top/tools/lisa/lisaobj.py" chseg "$work/ORDER/O$n.OBJ" "$work/ORDER/O$n.new" "$seg" > /dev/null
    mv "$work/ORDER/O$n.new" "$work/ORDER/O$n.OBJ"
    order="$order ORDER/O$n"
done
asm=
[ "$plain" = 1 ] || asm=APBG/A68BG
# shellcheck disable=SC2086 # $order and $asm hold Lisa names without spaces
if ! $host link "$lpcc" "$boot" "$work" APBG/LISAGRAPH -m APBG/MAP.TXT $order APBG/GRAF2D APBG/TTL APBG/BG1A \
        APBG/BG1 APBG/BG $asm LCORBGLIB IOSPASLIB IOSFPLIB SYS1LIB SYS2LIB PRLIB > "$out/link.log" 2>&1; then
    tail -n 5 "$out/link.log" >&2
    echo "lisa-graph: the link did not succeed (the log in $out/link.log)" >&2
    exit 1
fi
cp "$work/APBG/LISAGRAPH.OBJ" "$out/lisagraph.obj"
cp "$work/APBG/MAP.TXT" "$out/map.txt"

# beside Apple's LisaGraph, when the ProFile has it
if $fs "$office" get '{T2}obj' "$out/lisagraph.apple" > /dev/null 2>&1 &&
        $fs "$office" get SYSTEM.UNPACK "$out/unpack.apple" > /dev/null 2>&1; then
    $py "$top/tools/lisa/lisaobj.py" code "$out/lisagraph.obj" > "$out/code-ours.txt"
    $py "$top/tools/lisa/lisaobj.py" code "$out/lisagraph.apple" "$out/unpack.apple" > "$out/code-apple.txt"
    same=$(grep -c -x -F -f "$out/code-apple.txt" "$out/code-ours.txt" || true)
    echo "lisa-graph: $same of $(wc -l < "$out/code-ours.txt" | tr -d ' ') segments hold, byte for byte, the code of LisaGraph on the ProFile"
    rm -f "$out/lisagraph.apple" "$out/unpack.apple"
fi
echo "lisa-graph: done: $out/lisagraph.obj ($(wc -c < "$out/lisagraph.obj" | tr -d ' ') bytes)"
