#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-filer.sh - builds the Lisa Office System's Desktop Manager (the program that is the desktop:
# the disks' windows, the icons, the menus above them) from the owner's copy of Apple's source release on the
# Lisa Workshop in lisarun, the second of the Office System's programs built from source (docs/28-lisa.md,
# section 45).
#
# Backstory (15 December 2026): with the kernel, the drivers and the first system library built for a larger
# screen (section 41) the owner found that a window could not be dragged below a certain point and that
# windows did not open where they had been left. The Window Manager's part of that was two numbers in the
# library. The rest was in the Desktop Manager, which was still Apple's program from the disks and holds the
# screen's size as two constants: it cuts every window it has moved to 720 by 364. Its source is in the
# release (APPS/APDM); what it needs of the libraries is their interfaces, which the Workshop's own copies
# carry, and three small units that are in no library, which are compiled first.
#
#   tools/lisa/lisa-filer.sh --roms DIR --src DIR --build FILE --pm FILE --out DIR [--desktop] [--store] [--office FILE] [--speed N]
#
# --src is the top of the release (the folder holding APPS and LISA_OS). --build is a Workshop ProFile with the
# release's exec files that compile and assemble on it, as the library's build leaves one (lib-profile.dc42 from
# tools/lisa/lisa-syslib.sh; the Workshop on Apple's own kernel) and --pm the parameter memory beside it
# (lib-pm.bin); both are copied, never written. --office is an Office System ProFile, read for a comparison
# with the Desktop Manager on it (of the program built as the release has it, so not with --desktop) and never
# written.
#
# The result, in DIR: filer.obj, the Desktop Manager, and map.txt, the Linker's listing. It goes over the
# Office System's own on a ProFile:
#
#   python3 -I tools/lisa/lisaput.py lisa-profile.dc42 new-profile.dc42 --replace 'shell.Office System=DIR/filer.obj'
#
# Without --desktop the program is built as the release has it, a check of the build itself: each segment must
# have the length the release's own link map gives it. (The program on the Office System 3.0 disks is a
# somewhat later build than the release's source, as the kernel on them is: seven of its sixteen segments are
# the release's byte for byte and nine are a few bytes longer or shorter.) With --desktop it is built with
# tools/lisa/edits/desktop-filer.edits and takes the screen's size from LisaGraf. Like everything built from
# Apple's source, the result stays on the owner's computer.
#
# With --store (15 December 2026) it is built with the owner's Office System 3.2 additions as well: the
# Desktop Manager answers FilerComm's fcDupIcon (copy a tool from a diskette, as Duplicate does) and fcMakeTool
# (install, or update, a Lisa Store bundle with no diskette at all), which Apple's FilerComm declares and its
# Desktop Manager never answered. The additions are new code, in tools/lisa/apdm (the files the Desk includes),
# and three dozen lines of tools/lisa/edits/lisastore.edits that call them (tools/lisa/lisa-store-sync.sh makes
# both from the owner's working copy).
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
roms= src= build= pm= office= out= speed=16 desktop=0 store=0
while [ $# -gt 0 ]; do
    case "$1" in
    --roms) roms=$2; shift 2 ;;
    --src) src=$2; shift 2 ;;
    --build) build=$2; shift 2 ;;
    --pm) pm=$2; shift 2 ;;
    --office) office=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    --speed) speed=$2; shift 2 ;;
    --desktop) desktop=1; shift ;;
    --store) store=1; shift ;;
    *) echo "lisa-filer: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$roms" ] || [ -z "$src" ] || [ -z "$build" ] || [ -z "$pm" ] || [ -z "$out" ]; then
    sed -n '/^#   tools\/lisa\/lisa-filer.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
fi
edits="--edits $top/tools/lisa/edits/filer.edits"
[ "$desktop" = 0 ] || edits="$edits --edits $top/tools/lisa/edits/desktop-filer.edits"
[ "$store" = 0 ] || edits="$edits --edits $top/tools/lisa/edits/lisastore.edits"
# a file of the release by its folder and its name, whatever case the copy has it in
rel() {
    found=$(ls "$src/$1" 2> /dev/null | grep -i -x "$2" | head -n 1)
    [ -n "$found" ] && echo "$src/$1/$found"
}
syscall=$(rel LISA_OS/OS 'source-syscall\.text\.unix\.txt') || true
psyscall=$(rel LISA_OS/LIBS/LIBOS 'libos-psyscall\.text\.unix\.txt') || true
ppaslibc=$(rel LISA_OS/LIBS/LIBPL 'libpl-ppaslibc\.text\.unix\.txt') || true
linkmap=$(rel 'LISA_OS/Linkmaps 3.0' 'linkmap-filer\.text\.unix\.txt') || true
if [ -z "$(rel APPS/APDM 'apdm-desk\.text\.unix\.txt')" ] || [ -z "$syscall" ] || [ -z "$psyscall" ] || [ -z "$ppaslibc" ]; then
    echo "lisa-filer: the Desktop Manager's source is missing: --src is the folder that holds APPS (APPS/APDM) and" >&2
    echo "  LISA_OS (OS/source-syscall, LIBS/LIBOS/libos-psyscall, LIBS/LIBPL/libpl-ppaslibc)" >&2
    exit 2
fi
for f in "$build" "$pm" ${office:+"$office"}; do
    if [ ! -f "$f" ]; then
        echo "lisa-filer: $f is not there" >&2
        exit 2
    fi
done
rom() {
    found=$(ls "$roms" 2> /dev/null | grep -i -E "$1" | sort | tail -1)
    [ -n "$found" ] && echo "$roms/$found"
}
hi=$(rom '341-?0175') || true
lo=$(rom '341-?0176') || true
io=$(rom '341-?0290') || true
prom=$(rom '342-?0172') || true
if [ -z "$hi" ] || [ -z "$lo" ] || [ -z "$io" ] || [ -z "$prom" ]; then
    echo "lisa-filer: the ROMs 341-0175, 341-0176, 341-0290 and 342-0172 are needed in $roms" >&2
    exit 2
fi
lisarun=$top/build/lisa/lisarun
if [ ! -x "$lisarun" ] || [ "$lisarun" -ot "$top/tools/lisa/lisascript.c" ] ||
        [ "$lisarun" -ot "$top/tools/lisa/lisarun.c" ]; then
    sh "$top/tools/lisa/build.sh" "$top/build/lisa" > /dev/null
fi
py="python3 -I"
fs="$py $top/tools/lisa/lisafs.py"
mkdir -p "$out/shots" "$out/pick"
rm -f "$out/filer.obj" "$out/map.txt"

# 1. the Desktop Manager's source and the three units', under their Lisa names and with our rules, on a copy of
#    the build's ProFile
rm -f "$out"/pick/*.unix.txt
cp "$src"/APPS/APDM/*.unix.txt "$syscall" "$psyscall" "$ppaslibc" "$out/pick/"
[ "$store" = 0 ] || cp "$top"/tools/lisa/apdm/APDM-*.TEXT.unix.txt "$out/pick/"
# shellcheck disable=SC2086 # $edits holds --edits FILE pairs (file names without spaces)
$py "$top/tools/lisa/lisasrc.py" prepare "$out/src" $edits "$out/pick"
$fs "$build" > "$out/build-files.txt"
for name in BUILD/COMP.TEXT BUILD/ASSEMB.TEXT Intrinsic.Lib iospaslib.obj Sys1Lib.Obj PRLib.Obj Sys2Lib.Obj; do
    if ! grep -q -i " $name\$" "$out/build-files.txt"; then
        echo "lisa-filer: $build has no $name: --build is the ProFile the library's build left (lib-profile.dc42)" >&2
        exit 2
    fi
done
# a source the build's ProFile holds already (the library's build leaves the privileged calls there) stays
while IFS= read -r line; do
    name=${line%%	*}
    grep -q -i " $name\$" "$out/build-files.txt" || echo "$line"
done < "$out/src/list.txt" > "$out/src/filer.txt"
$py "$top/tools/lisa/lisaput.py" "$build" "$out/filer-profile.dc42" --list "$out/src/filer.txt" | tail -1
cp "$pm" "$out/filer-pm.bin"

# 2. compile, assemble and link
echo "lisa-filer: compiling and linking the Desktop Manager (the log in $out/filer.log)"
if ! OUT="$out/shots" "$lisarun" --hi "$hi" --lo "$lo" --io "$io" --prom "$prom" \
        --profile "$out/filer-profile.dc42" --pm "$out/filer-pm.bin" --date now --speed "$speed" \
        --script "$top/tools/lisa/scripts/filer-build.lsc" --screen "$out/filer.pbm" > "$out/filer.log" 2>&1; then
    tail -n 3 "$out/filer.log" >&2
    echo "lisa-filer: the run did not finish; the screens are in $out/shots and $out/filer.pbm" >&2
    exit 1
fi
$fs "$out/filer-profile.dc42" | awk '{print toupper($NF)}' > "$out/filer-files.txt"
missing=
for name in LIBOS/SYSCALL OBJECT/SYSCALL LIBOS/PSYSCALL LIBPL/PPASLIBC APDM/GLOBALS APDM/TIME APDM/ENTRY APDM/CAT \
        APDM/DOC APDM/VOL APDM/DESK APDM/ASM APDM/FILER; do
    grep -q -x "$name.OBJ" "$out/filer-files.txt" || missing="$missing $name"
done
if [ -n "$missing" ]; then
    echo "lisa-filer: not made:$missing; what the Workshop said is on the screens in $out/shots" >&2
    exit 1
fi
$fs "$out/filer-profile.dc42" get APDM/FILER.OBJ "$out/filer.obj"
$fs "$out/filer-profile.dc42" get APDM/MAP.TEXT "$out/map.text"
$py "$top/tools/lisa/lisatext.py" from-lisa "$out/map.text" "$out/map.txt" > /dev/null
rm -f "$out/map.text"

# 3. the segments' lengths beside the ones the release's own link map gives: the same, built as the release
#    has it; with our rules, the ones that hold a changed routine or a call of one are a few bytes longer
if [ -n "$linkmap" ]; then
    changed=$desktop
    [ "$store" = 0 ] || changed=1
    $py - "$out/map.txt" "$linkmap" "$changed" << 'EOF'
import re
import sys


def sizes(path):
    text = open(path, 'rb').read().decode('mac_roman').replace('\r', '\n')
    return [(m.group(1) or '(none)', int(m.group(2))) for m in
            re.finditer(r'Linking segment:[ \t]*(\S*)[ \t]+file.*?size:\s*(\d+)', text)]


ours, theirs = sizes(sys.argv[1]), sizes(sys.argv[2])
if [name for name, size in ours] != [name for name, size in theirs]:
    sys.exit('lisa-filer: the segments are not the ones of the release\'s link map, or not in its order')
other = ['%s (%+d)' % (name, size - there) for (name, size), (_, there) in zip(ours, theirs) if size != there]
count = sum(1 for name, size in ours if size)
if not other:
    print('lisa-filer: each of the %d segments has the length the release\'s own link map gives it' % count)
elif sys.argv[3] == '1':
    print('lisa-filer: %d segments; longer than in the release\'s link map by our changes: %s'
          % (count, ', '.join(other)))
else:
    sys.exit('lisa-filer: built as the release has it, these segments are not of the length its link map gives: %s'
             % ', '.join(other))
EOF
else
    echo "lisa-filer: the release's link map for the Desktop Manager is not in $src: the segments were not compared"
fi

# 4. built as the release has it: beside the Desktop Manager on an Office System's disk (Apple's is packed, so
#    through the system's unpacking table). With our rules every segment differs, by the two routines added
if [ -n "$office" ] && [ "$desktop" = 0 ] && [ "$store" = 0 ]; then
    $fs "$office" get 'shell.Office System' "$out/shell.apple"
    $fs "$office" get system.unpack "$out/unpack.apple"
    $py "$top/tools/lisa/lisaobj.py" code "$out/filer.obj" > "$out/code-ours.txt"
    $py "$top/tools/lisa/lisaobj.py" code "$out/shell.apple" "$out/unpack.apple" > "$out/code-office.txt"
    same=$(grep -c -x -F -f "$out/code-office.txt" "$out/code-ours.txt" || true)
    echo "lisa-filer: $same of $(wc -l < "$out/code-ours.txt" | tr -d ' ') segments hold, byte for byte, the code of the Desktop Manager on the Office System's disk"
    rm -f "$out/shell.apple" "$out/unpack.apple"
fi
echo "lisa-filer: done: $out/filer.obj ($(wc -c < "$out/filer.obj" | tr -d ' ') bytes)"
