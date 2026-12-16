#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/build-lisa-os.sh - the one command: from the owner's ROMs, Apple's source release, the Lisa Workshop
# disks and the Lisa Office System disks to a ProFile image that starts the Office System on a Lisa OS kernel
# built from source, with a Clock built from source, on a PC (macOS or Linux). Everything is checked before
# anything is run, and all that is missing is listed at once.
#
# Backstory (14 December 2026): the three steps had each become a script that day (lisa-workshop.sh,
# lisa-osbuild.sh, lisa-install.sh), and the kernel built from source had just run the Office System for the
# first time (docs/28-lisa.md, section 22). This script is the command docs/29-lisa-source.md, section 3,
# designed: it checks, runs the three in order, puts the new kernel on the Office System's ProFile and starts it.
# Later that night the Office System's Clock was built from source as well (lisa-clock.sh), and became a step.
# The same day the owner asked for a Lisa application of Aurora68's own, showing the processor and the memory
# and setting the processor's speed, on the image: lisa-a68info.sh built it, and that became a step too. By
# the evening there were three such tools (the Mandelbrot set drawn by the 68000 or by the Pi's ARM, and a
# clock), and lisa-a68tools.sh builds them all in that step. That night the owner pointed at the Internet
# Archive's collection of Lisa software and asked for what makes sense of it to be on the image: the Office
# System's own applications, which Apple sold a disk each, and those others wrote for it. That is the seventh
# step (lisa-software.sh): the Office System, started from the new disk, copies them from their disks itself.
# On 15 December 2026 the owner, with the larger screen of --desktop, could not drag windows below a certain
# point: half of that was the Desktop Manager, Apple's program from the disks, which holds 720 by 364 as two
# constants. With --desktop it is now built from source as well (lisa-filer.sh), after the library.
# Later on 15 December 2026 the owner asked for the build to use the Lisa Pascal cross compiler for the kernel
# and the disk, and to install it when it is missing: the kernel, its drivers, the Clock and Aurora68's tools are
# now compiled, assembled and linked on this computer (tools/lisa/lisahost.py), the same files byte for byte as
# the Workshop makes, in well under a minute where the Workshop's install and runs took the longest part of the
# build; the Workshop is installed only for --desktop's library, whose last step is Apple's IUManager
# (docs/29-lisa-source.md, section 11). --compiler workshop builds as before.
#
# Later the same day the owner asked for the colour icons in the system itself: the Desktop Manager draws a
# tool's icon in its colours where the colour plane is offered (tools/lisa/edits/colour-icons.edits). With the
# cross compiler it is built from source by default, on this computer, in place of Apple's (--filer).
#
#   tools/lisa/build-lisa-os.sh --home DIR | --roms DIR --src DIR --workshop DIR --office DIR --out DIR [--software DIR|off] [--cpu 68020|68030] [--ram N] [--years stand-in|YYYY] [--osversion A.B.C] [--disk 10|15|16..127] [--bigdisk] [--desktop WxH[,tall]] [--store] [--tool off|LIST] [--names off] [--switches source] [--edits RULES]... [--speed N] [--fetch LIST] [--native-net FILE|off] [--no-open-check] [--compiler lpcc|workshop] [--lpcc DIR] [--filer colour|apple] [--check] [--fresh]
#
#   --roms DIR      the Lisa's ROMs, files with their part numbers in their names: 341-0175 and 341-0176 (the
#                   boot ROM), 341-0290 (the floppy controller's) and 342-0172 (the floppy state machine's PROM)
#   --src DIR       Apple's Lisa source release, unpacked: the folder that holds LISA_OS (or LISA_OS itself, or
#                   the folder above); or the release's .zip, which is then unpacked into OUT/source
#   --workshop DIR  Lisa Workshop 3.0 disks 1 to 6, DiskCopy 4.2 images, known by their volume names
#   --office DIR    Lisa Office System 3.0 disks 1 to 5, the same way (it may be the same folder)
#   --out DIR       where everything is made
#   --software DIR  a folder of applications' disks for the Office System (DiskCopy 4.2 images, known by what
#                   is on them, in the folder itself, in folders inside it or in zips, under any names):
#                   LisaWrite (two disks), LisaCalc, LisaDraw, LisaGraph, LisaList, LisaProject,
#                   LisaTerminal, and any other application for Office System 3. Each is copied to the new
#                   disk by the Office System itself, as a Lisa's owner did it, and Apple's protection ties
#                   it to this Lisa as it would on any (lisa-software.sh says what that means). A disk the
#                   Office System refuses is named and left out. Without the option, or with a folder that
#                   holds no such disk, the step is skipped and the build is as it was; off leaves it out
#                   whatever is there
#   --no-open-check the applications are copied and not then opened once each to see that they open: one start
#                   of the Lisa for the step instead of one and an opening for each (16 December 2026, the
#                   owner's choice); a copy that does not open is then found only on the Lisa itself
#   --cpu           a kernel for the 68020 or the 68030 only (the default runs on the 68000)
#   --ram           a kernel for the emulated machine with N MB, 3 to 128, and for that machine only (the default
#                   is the Lisa's 2 MB; no Lisa had more, and the hardware for it is Aurora68's own). From 16 MB
#                   the kernel is built with page numbers of 32 bits (tools/lisa/edits/mem128.edits)
#   --years         stand-in keeps Apple's years (1981 to 1995) and Apple's Clock; the default, real, reads the
#                   clock as 2021 to 2036 and builds the Clock to take those years. A year from 2022 to 2049
#                   builds for the sixteen years from that one, for the time after 2036: such a system
#                   counts its time stamps from 1929 and not 1901, so they last to 2065, and reads the dates
#                   another Lisa OS wrote 28 years late (the files on Apple's disks, of 1984, as 2012)
#   --disk          10 makes the Office System's ProFile a 10 MB one (the default is the 5 MB ProFile): about
#                   16,000 pages are free on it in place of 6,300, room for every application and for work.
#                   The image is 10,350,676 bytes in place of 5,175,380, and the Pi takes it the same way.
#                   15 makes it 30,000 blocks (14.6 MB, an image of 15,960,084 bytes): the most Apple's
#                   ProFile driver takes, a size no ProFile had. For a real Lisa stay with 5 or 10.
#                   16 to 127 (whole megabytes of 2,048 blocks; 100 is an image of 108,953,684 bytes) build
#                   the ProFile driver from source as well, with tools/lisa/edits/bigdisk.edits: it takes
#                   a drive of up to 262,136 blocks at its word, which is what a Lisa OS volume can hold.
#                   The driver goes on a copy of the Office System's first disk, whose system initialises
#                   the ProFile, and from there onto the ProFile. On a real Lisa such a disk needs a board
#                   in a ProFile's place that says it has that many blocks
#   --bigdisk       builds and installs that driver whatever the size of the disk made here: for a Lisa
#                   that will have such a drive as a second disk
#   --desktop       a system that takes a larger screen than the Lisa's 720 by 364 when the machine offers
#                   one, and is as it was when it does not: the kernel and drivers are built with
#                   tools/lisa/edits/desktop.edits, the first system library (LisaGraf, the windows, the
#                   menus) from source with tools/lisa/edits/desktop-lib.edits and the Desktop Manager (the
#                   desktop itself, the disk's shell.Office System, which otherwise keeps every window it has
#                   moved within 720 by 364) with tools/lisa/edits/desktop-filer.edits, as two more steps at
#                   the end.
#                   WxH is the size the finished disk is started with once, for a picture, and the size in
#                   the words for cmdline.txt (lisa.screen=); the system itself takes whatever is offered: W
#                   a multiple of 16 from 736 to 2048, H from 365 to 1536, W/8 x H at most 195,584 bytes.
#                   1024x768 has square pixels, which the Lisa's letters and pictures were not drawn for
#                   (they come out wide and low); 1024x512,tall says the pixels are the Lisa's shape, half
#                   as tall again as wide, and the Pi shows it as 1024 by 768 (1920x720,tall fills a 1920 by
#                   1080 monitor, 16 December 2026). No Lisa has such a screen:
#                   it is Aurora68's. Not for the Workshop, whose console writes 90 bytes to the line
#   --store         with --desktop: the Desktop Manager is built with the owner's Office System 3.2 additions
#                   (tools/lisa/lisa-filer.sh --store): it answers FilerComm's fcDupIcon and fcMakeTool, so
#                   Lisa Store copies a tool from a diskette, or installs or updates one it has fetched, with
#                   no diskette. Lisa Store itself goes on the disk as any application does (--software)
#   --osversion     a version of one's own for the kernel, A.B.C (A from 1 to 327, B and C one digit), in
#                   place of the release's 13.3.1; Aurora68's tool shows it
#   --tool          off leaves Aurora68's own tools out; the default builds them on the Workshop and puts
#                   them in the disk's window: Aurora68 (the processor, the memory, the speed), Mandelbrot (the
#                   68000 against the Pi's ARM), Aurora68 Clock, Aurora68 Network (the network's settings
#                   and state, docs/28-lisa.md), Aurora68 Terminal (telnet, ping and lookup; 16 December
#                   2026) and Lagoon (network shares through the same card).
#                   A list of info, mand, clock, net, term, share and colour builds those (colour: Aurora68
#                   Colours, LisaGraf's colours through the colour plane, from 15 December 2026)
#   --names, --switches, --edits, --speed   as tools/lisa/lisa-osbuild.sh has them
#   --home DIR      one folder for everything, in place of the six options above: DIR/roms, DIR/src,
#                   DIR/workshop, DIR/office, DIR/software and DIR/out, each made if it is not there; and
#                   DIR/sources.txt, if there is one, as --fetch's list, and DIR/LisaTCP.n68 as --native-net's
#   --native-net    Riptide built for the Lisa's own 68000 (Riptide's make -f Makefile.lisa native),
#                   put on the finished disk as LisaTCP.n68: the network for LisaTCP's programs where the Pi
#                   offers no network card's exchange, or on a Lisa with no Pi at all (15 December 2026,
#                   docs/28-lisa.md, section 54). It is Riptide's, built by the owner; nothing of it is in
#                   this repository. off leaves it out
#   --fetch LIST    fetch what the check finds missing before anything else, from the addresses in the owner's
#                   own list (lisafetch.py says how the list is written), into the four folders above, and
#                   unpack the zips among them; a folder that is not there is made. The list's software
#                   lines are fetched into --software's folder, when there is one. No address is in this
#                   repository
#   --vsrom FILE    the owner's Lisa's own video state ROM (a dump of the chip on its CPU board, 256 bytes),
#                   which holds that Lisa's serial number: every run of the build is then that Lisa, and what
#                   Apple's Office System ties to a serial number (the applications it copies) is tied to the
#                   real machine's. For an image that is to go to a real Lisa (docs/30-lisa-patches.md,
#                   section 7); with it --cpu and --ram should be left alone, a real Lisa being a 68000
#                   with at most 2 MB. Without it the Lisa has the number lisarun and the Pi give it
#   --compiler      lpcc (the default) compiles, assembles and links on this computer with the Lisa Pascal
#                   cross compiler (TorZidan's LisaPascalCrossCompiler, GPL-3.0, Python 3.10 or later), fetched
#                   by tools/lisa/lisa-lpcc-get.sh into build/lpcc at the commit the build was checked with when
#                   it is not there (git is then needed), against the libraries on the owner's Workshop disks
#                   2, 4 and 6. workshop does it all on the Lisa Workshop in lisarun, as before: much slower,
#                   the same results
#   --lpcc DIR      a checkout of the cross compiler to use in place of build/lpcc (the owner's own, used as
#                   it is)
#   --filer         colour (the default with the cross compiler, when the source release has the Desktop
#                   Manager's source, APPS/APDM) builds the Desktop Manager from source on this computer with
#                   tools/lisa/edits/colour-icons.edits, so that the desktop draws Aurora68's tools' icons in
#                   their colours where the Pi offers the colour plane (black and white as before on a real
#                   Lisa), and puts it on the disk in place of Apple's. apple (the default with --compiler
#                   workshop) keeps the one on the Office System's disks, a somewhat later build than the
#                   source; the icons are then drawn in black. With --desktop the Desktop Manager is built
#                   from source either way, and colour adds the colours to it; the system library built
#                   for --desktop then also has tools/lisa/edits/colour-lib.edits, by which LisaGraf tells
#                   the colour plane what it draws (16 December 2026)
#   --check         only check that everything needed is there
#   --fresh         do every step again (a step whose results are in OUT, made with the same options and the
#                   same files, is otherwise not repeated)
#
# The results are OUT/lisa-profile.dc42 and OUT/lisa-pm.bin, the two files the Pi's card takes, and the words
# for cmdline.txt, printed at the end. OUT/workshop, OUT/kernel, OUT/office, OUT/clock, OUT/a68tools and
# OUT/software (and, with --desktop, OUT/syslib; OUT/filer with --desktop or --filer colour) hold each step's own files, logs and screens.
# Nothing of Apple's is in this repository, and
# nothing made here may be passed on: the ROMs, the source and the disks are the owner's, and what is built
# from them stays on the owner's computer.
# Needs a C compiler (for lisarun, which installs the Office System, copies the applications and starts the
# finished disk) and Python 3 (3.10 or later for the cross compiler, 3.6 with --compiler workshop), git the
# first time the cross compiler is fetched, and about 100 MB of disk (15 MB more with applications;
# with --disk above 15, five times the disk's size more);
# --fetch needs curl.
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
roms= src= workshop= office= software= out= cpu=68000 ram=2 years=real owntool=on names=on switches=release edits= speed= check=0 fresh=0 fetch= home= osversion= disk=5 vsrom= bigdisk=0 desktop= nativenet= compiler=lpcc lpccdir= filer= store=0 storeopt= noopen=
usage() {
    sed -n '/^#   tools\/lisa\/build-lisa-os.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
}
while [ $# -gt 0 ]; do
    case "$1" in
    --roms) roms=$2; shift 2 ;;
    --src) src=$2; shift 2 ;;
    --workshop) workshop=$2; shift 2 ;;
    --office) office=$2; shift 2 ;;
    --software) software=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    --cpu) cpu=$2; shift 2 ;;
    --ram) ram=$2; shift 2 ;;
    --years) years=$2; shift 2 ;;
    --osversion) osversion=$2; shift 2 ;;
    --disk) disk=$2; shift 2 ;;
    --bigdisk) bigdisk=1; shift ;;
    --desktop) desktop=$2; shift 2 ;;
    --store) store=1; shift ;;
    --vsrom) vsrom=$2; shift 2 ;;
    --tool) owntool=$2; shift 2 ;;
    --names) names=$2; shift 2 ;;
    --switches) switches=$2; shift 2 ;;
    --edits) edits="$edits --edits $2"; shift 2 ;;
    --speed) speed=$2; shift 2 ;;
    --check) check=1; shift ;;
    --fresh) fresh=1; shift ;;
    --fetch) fetch=$2; shift 2 ;;
    --home) home=$2; shift 2 ;;
    --native-net) nativenet=$2; shift 2 ;;
    --no-open-check) noopen=1; shift ;;
    --compiler) compiler=$2; shift 2 ;;
    --lpcc) lpccdir=$2; shift 2 ;;
    --filer) filer=$2; shift 2 ;;
    -h|--help) sed -n '3,100p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "build-lisa-os: unknown argument $1" >&2; usage ;;
    esac
done
if [ -n "$home" ]; then
    mkdir -p "$home"
    home=$(cd "$home" && pwd)
    [ -n "$roms" ] || roms=$home/roms
    [ -n "$src" ] || src=$home/src
    [ -n "$workshop" ] || workshop=$home/workshop
    [ -n "$office" ] || office=$home/office
    [ -n "$out" ] || out=$home/out
    [ -n "$nativenet" ] || [ ! -f "$home/LisaTCP.n68" ] || nativenet=$home/LisaTCP.n68
    if [ -z "$software" ]; then
        software=$home/software
        mkdir -p "$software"
    fi
    case "$src" in
    *.zip|*.ZIP) mkdir -p "$roms" "$workshop" "$office" ;;
    *) mkdir -p "$roms" "$src" "$workshop" "$office" ;;
    esac
    if [ -z "$fetch" ] && [ -f "$home/sources.txt" ]; then
        fetch=$home/sources.txt
    fi
fi
if [ -z "$roms" ] || [ -z "$src" ] || [ -z "$workshop" ] || [ -z "$office" ] || [ -z "$out" ]; then
    usage
fi

# ---- --fetch: the check is run once by itself to learn which of the four kinds are missing, and those are
# fetched from the owner's list (14 December 2026: the owner's first run on a Mac began with four empty folders)
if [ -n "$fetch" ]; then
    if [ ! -f "$fetch" ]; then
        echo "build-lisa-os: --fetch $fetch is not there (a text file of lines: KIND ADDRESS; see tools/lisa/lisafetch.py)" >&2
        exit 2
    fi
    for d in "$roms" "$workshop" "$office"; do
        mkdir -p "$d"
    done
    case "$src" in *.zip|*.ZIP) ;; *) mkdir -p "$src" ;; esac
    first=$(sh "$0" --roms "$roms" --src "$src" --workshop "$workshop" --office "$office" --out "$out" --check 2>&1 || true)
    kinds=
    ! echo "$first" | grep -q 'no ROM ' || kinds="$kinds roms"
    ! echo "$first" | grep -q -e 'does not hold Apple' -e 'source release is not whole' || kinds="$kinds src"
    ! echo "$first" | grep -q 'no Lisa Workshop' || kinds="$kinds workshop"
    ! echo "$first" | grep -q 'no Lisa Office System' || kinds="$kinds office"
    [ -z "$kinds" ] || echo "build-lisa-os: missing:$kinds; fetching from the list $fetch"
    # the applications' disks are no part of the check: those the list names and the folder lacks are fetched
    softopt=
    if [ -n "$software" ] && [ "$software" != off ] && grep -q '^[[:space:]]*software[[:space:]]' "$fetch"; then
        mkdir -p "$software"
        kinds="$kinds software"
        softopt=$software
    fi
    if [ -n "$kinds" ]; then
        python3 -I "$top/tools/lisa/lisafetch.py" "$fetch" --roms "$roms" --src "$src" --workshop "$workshop" \
            --office "$office" ${softopt:+--software "$softopt"} --only "$kinds" ||
            echo "build-lisa-os: not everything came; the check below says what is still missing" >&2
    fi
fi

# ---- the check: everything is looked at, and everything missing is said, before the first step
missing=0
miss() {
    echo "build-lisa-os: $*" >&2
    missing=1
}
case "$cpu" in 68000|68020|68030) ;; *) miss "--cpu is 68000, 68020 or 68030" ;; esac
{ [ "$ram" -ge 2 ] && [ "$ram" -le 128 ]; } 2> /dev/null || miss "--ram is 2 to 128 (MB)"
yearsfrom=2021 yearsto=2036
case "$years" in
real|stand-in) ;;
20[2-4][0-9])
    if [ "$years" -lt 2022 ]; then
        miss "--years $years: the sixteen years from 2021 are --years real; a year is 2022 to 2049"
    fi
    yearsfrom=$years yearsto=$((years + 15)) ;;
*) miss "--years is real, stand-in or the first of sixteen years, 2022 to 2049" ;;
esac
case "$disk" in
5|10|15) ;;
*) if [ "$disk" -ge 16 ] 2> /dev/null && [ "$disk" -le 127 ]; then
       bigdisk=1
   else
       miss "--disk is 5, 10, 15 or 16 to 127 (MB)"
   fi ;;
esac
[ "$store" = 0 ] || [ -n "$desktop" ] || miss "--store builds the Desktop Manager from source, which only --desktop does for now: give both"
if [ -n "$desktop" ]; then
    deskw=$(echo "$desktop" | sed -n -E 's/^([0-9]{3,4})x([0-9]{3,4})(,tall|,square)?$/\1/p')
    deskh=$(echo "$desktop" | sed -n -E 's/^([0-9]{3,4})x([0-9]{3,4})(,tall|,square)?$/\2/p')
    if [ -z "$deskw" ] || [ "$deskw" -lt 736 ] || [ "$deskw" -gt 2048 ] || [ $((deskw % 16)) != 0 ] ||
            [ "$deskh" -lt 365 ] || [ "$deskh" -gt 1536 ] || [ $((deskw / 8 * deskh)) -gt 195584 ]; then
        miss "--desktop is WxH or WxH,tall: W a multiple of 16 from 736 to 2048, H from 365 to 1536, W/8 x H at most 195584 (1024x768, 1024x512,tall, or 1920x720,tall for a 1920x1080 monitor)"
    fi
fi
if [ -n "$osversion" ] && ! echo "$osversion" | grep -q -x -E '([1-9][0-9]?|[12][0-9][0-9]|3[01][0-9]|32[0-7])\.[0-9]\.[0-9]'; then
    miss "--osversion is A.B.C: A from 1 to 327, B and C one digit each (the release is 13.3.1)"
fi
case "$owntool" in
on) owntool=info,mand,clock,net,term,share,colour ;;
off) ;;
*)
    for word in $(echo "$owntool" | tr ',' ' '); do
        case "$word" in info|mand|clock|net|term|share|colour) ;; *) miss "--tool is off, or a list of info, mand, clock, net, term, share and colour" ;; esac
    done ;;
esac
case "$names" in on|off) ;; *) miss "--names is on or off" ;; esac
case "$compiler" in lpcc|workshop) ;; *) miss "--compiler is lpcc or workshop" ;; esac
case "$filer" in ''|colour|apple) ;; *) miss "--filer is colour or apple" ;; esac
[ "$filer" != colour ] || [ "$compiler" = lpcc ] || [ -n "$desktop" ] ||
    miss "--filer colour builds the Desktop Manager with the cross compiler: not with --compiler workshop (unless with --desktop)"
case "$switches" in release|source) ;; *) miss "--switches is release or source" ;; esac

for tool in "${CC:-cc}" python3 awk sed grep cmp; do
    if ! command -v "$tool" > /dev/null 2>&1; then
        case "$tool" in
        python3) miss "python3 is needed (Python 3.6 or later; on macOS: xcode-select --install)" ;;
        awk|sed|grep|cmp) miss "$tool is needed (a standard Unix tool)" ;;
        *) miss "a C compiler is needed, to build lisarun ($tool is not there; on macOS: xcode-select --install, on Debian or Ubuntu: the build-essential package; or set CC)" ;;
        esac
    fi
done
py="python3 -I"
if command -v python3 > /dev/null 2>&1 &&
        ! $py -c 'import sys; sys.exit(sys.version_info < (3, 6))' 2> /dev/null; then
    miss "python3 is $($py -c 'import sys; print(sys.version.split()[0])' 2> /dev/null): 3.6 or later is needed"
fi
# the cross compiler: there already, or fetched by the first step (which needs git)
if [ "$compiler" = lpcc ] && command -v python3 > /dev/null 2>&1; then
    if ! $py -c 'import sys; sys.exit(sys.version_info < (3, 10))' 2> /dev/null; then
        miss "python3 is $($py -c 'import sys; print(sys.version.split()[0])' 2> /dev/null): the cross compiler needs 3.10 or later (or build with --compiler workshop)"
    elif [ -n "$lpccdir" ] && ! sh "$top/tools/lisa/lisa-lpcc-get.sh" --dir "$lpccdir" --check > /dev/null 2>&1; then
        miss "--lpcc $lpccdir is not a checkout of the cross compiler (pascal/lpc.py, assembler/assembler.py, linker/lisalinker.py)"
    elif [ -z "$lpccdir" ] && ! sh "$top/tools/lisa/lisa-lpcc-get.sh" --check > /dev/null 2>&1 &&
            ! command -v git > /dev/null 2>&1; then
        miss "git is needed to fetch the cross compiler into build/lpcc (or give --lpcc DIR, or build with --compiler workshop)"
    fi
fi

if [ ! -d "$roms" ]; then
    miss "--roms $roms is not a folder"
else
    for part in 341-0175 341-0176 341-0290 342-0172; do
        pattern=$(echo "$part" | sed 's/-/-?/')
        if ! ls "$roms" | grep -q -i -E "$pattern"; then
            case "$part" in
            341-0175) what="the boot ROM's high half" ;;
            341-0176) what="the boot ROM's low half" ;;
            341-0290) what="the floppy controller's ROM" ;;
            *) what="the floppy state machine's PROM" ;;
            esac
            miss "no ROM $part ($what) in $roms: a file with the part number in its name"
        fi
    done
fi

# the source: the folder that holds LISA_OS, however the owner pointed at it
unzip_src=
top_src=
case "$src" in
*.zip|*.ZIP)
    if [ ! -f "$src" ]; then
        miss "--src $src is not there"
    elif [ "$missing" = 0 ] && ! $py -m zipfile -l "$src" 2> /dev/null | grep -q 'LISA_OS/'; then
        miss "--src $src is not Apple's Lisa source release (no LISA_OS folder in it)"
    else
        unzip_src=$src
    fi ;;
*)
    for d in "$src" "$src/.." "$src"/*; do
        if [ -d "$d/LISA_OS/OS" ]; then
            top_src=$(cd "$d" && pwd)
            break
        fi
    done
    if [ -z "$top_src" ] && [ -d "$src" ]; then
        # the release's zip lying in the folder, as it was downloaded
        for z in "$src"/*.zip "$src"/*.ZIP; do
            if [ -f "$z" ] && $py -m zipfile -l "$z" 2> /dev/null | grep -q 'LISA_OS/'; then
                unzip_src=$z
                break
            fi
        done
    fi
    if [ -z "$top_src" ] && [ -n "$unzip_src" ]; then
        :
    elif [ -z "$top_src" ]; then
        miss "--src $src does not hold Apple's Lisa source release (a folder LISA_OS with OS, LIBS and BUILD in it, or the release's zip)"
    else
        for d in OS LIBS/LIBHW BUILD "OS exec files"; do
            [ -d "$top_src/LISA_OS/$d" ] || miss "the source release is not whole: $top_src/LISA_OS/$d is missing"
        done
        [ -f "$top_src/LISA_OS/OS exec files/BUILD-LINKLIST.TEXT.unix.txt" ] ||
            miss "the source release is not whole: the kernel's link list (OS exec files, BUILD-LINKLIST) is missing"
        [ "$years" != real ] || [ -f "$top_src/APPS/APCL/APCL-CLOCK.TEXT.unix.txt" ] ||
            miss "the source release is not whole: the Clock's source (APPS/APCL) is missing"
        [ -z "$desktop" ] || [ -f "$top_src/APPS/APDM/APDM-DESK.TEXT.unix.txt" ] ||
            miss "the source release is not whole: the Desktop Manager's source (APPS/APDM), which --desktop builds, is missing"
        [ "$filer" != colour ] || [ -f "$top_src/APPS/APDM/APDM-DESK.TEXT.unix.txt" ] ||
            miss "the source release is not whole: the Desktop Manager's source (APPS/APDM), which --filer colour builds, is missing"
    fi ;;
esac

# the disks, by the volume names on them, whatever the files are called
disks() {   # disks DIR PREFIX-PATTERN COUNT VARIABLE LABEL
    if [ ! -d "$1" ]; then
        miss "$1 is not a folder"
        return
    fi
    command -v python3 > /dev/null 2>&1 || return 0
    for f in "$1"/*; do
        [ -f "$f" ] || continue
        name=$($py "$top/tools/lisa/lisafs.py" "$f" 2> /dev/null | sed -n '1s/^volume "\(.*\)".*/\1/p')
        case "$name" in
        "$2 "[1-9]" 3."[0-9])
            n=${name#"$2" }
            n=${n%% *}
            eval "$4$n=\$f"
            eval "$4_version=\${name##* }" ;;
        esac
    done
    n=1
    while [ "$n" -le "$3" ]; do
        eval "d=\${$4$n:-}"
        [ -n "$d" ] || miss "no $5 disk $n in $1 (a DiskCopy 4.2 image of the volume \"$2 $n 3.0\")"
        n=$((n + 1))
    done
}
disks "$workshop" "Workshop Pascal" 6 WS "Lisa Workshop 3.0"
disks "$office" "Office System" 5 OF "Lisa Office System 3.0"
if [ "${WS_version:-3.0}" != 3.0 ]; then
    miss "the Workshop disks in $workshop are version $WS_version: the build's keystrokes are for Workshop 3.0"
fi
if [ "${OF_version:-3.0}" != 3.0 ]; then
    miss "the Office System disks in $office are version $OF_version: the kernel built from source takes the place of Office System 3.0's"
fi

# room for the ProFiles, the prepared source and the objects (OUT itself is made only once the check has passed)
where=$out
while [ ! -d "$where" ] && [ "$where" != "$(dirname "$where")" ]; do
    where=$(dirname "$where")
done
if [ ! -w "$where" ]; then
    miss "--out $out cannot be made: $where cannot be written"
else
    free=$(df -Pk "$where" | awk 'NR == 2 {print $4}')
    if [ -n "$free" ] && [ "$free" -lt 102400 ]; then
        miss "$where has $((free / 1024)) MB free: about 100 MB are needed"
    fi
fi
if [ "$missing" != 0 ]; then
    echo "build-lisa-os: nothing was run. What each thing is: docs/29-lisa-source.md, section 3." >&2
    [ -n "$fetch" ] || echo "build-lisa-os: with --fetch LIST (or a sources.txt in --home's folder) the missing files are fetched from the addresses in your list." >&2
    exit 2
fi
echo "build-lisa-os: the compiler, Python, the four ROMs, the source, Workshop disks 1 to 6 and Office System disks 1 to 5 are all there"
# the applications: wanted when a folder is named and holds an application's disk; never needed
softplan=
if [ -z "$software" ]; then
    softwhy="no folder of applications' disks was named (--software DIR, or DIR/software with --home)"
elif [ "$software" = off ]; then
    softwhy="left out (--software off)"
elif [ ! -d "$software" ]; then
    softwhy="$software is not a folder"
else
    mkdir -p "$out/software"
    softplan=$(sh "$top/tools/lisa/lisa-software.sh" --list "$software" --stage "$out/software/in" 2> /dev/null |
        grep '^tool' || true)
    softwhy="no application's disk for the Office System is in $software"
fi
if [ -n "$softplan" ]; then
    echo "build-lisa-os: applications to copy onto the disk, from $software: $(echo "$softplan" | cut -f 4 | tr '\n' ',' | sed 's/,$//; s/,/, /g')"
else
    echo "build-lisa-os: no applications will be copied onto the disk: $softwhy"
fi
# The Mandelbrot's ARM half wants a GCC for the 64-bit ARM. A run without one builds that tool for the 68000
# alone and said so only at the end of its step; the check says it now, before an hour's build (14 December
# 2026, when the owner asked for everything to be ready for a build on their own computer)
case ",$owntool," in
*,mand,*)
    armhere=$(sh "$top/tools/lisa/lisa-a68tools.sh" --arm-check)
    if [ "$armhere" = none ]; then
        echo "build-lisa-os: note: no GCC for the 64-bit ARM is here: the Mandelbrot tool will draw with the 68000 alone (on a Mac: brew install aarch64-elf-gcc; on Debian or Ubuntu: the gcc-aarch64-linux-gnu package)"
    else
        echo "build-lisa-os: the Mandelbrot tool's ARM half will be built with $armhere"
    fi ;;
esac
[ "$check" = 0 ] || exit 0

mkdir -p "$out"
out=$(cd "$out" && pwd)
case "$out" in
*" "*) echo "build-lisa-os: --out $out has a space in its path, which the steps cannot take" >&2; exit 2 ;;
esac
if [ -n "$unzip_src" ]; then
    if [ ! -d "$out/source" ] || [ "$fresh" = 1 ]; then
        echo "build-lisa-os: unpacking the source into $out/source"
        [ ! -d "$out/source" ] || mv "$out/source" "$out/source.old.$$"
        $py -m zipfile -e "$unzip_src" "$out/source" > /dev/null
    fi
    for d in "$out/source" "$out/source"/*; do
        if [ -d "$d/LISA_OS/OS" ]; then
            top_src=$d
            break
        fi
    done
    if [ -z "$top_src" ]; then
        echo "build-lisa-os: no LISA_OS/OS folder came out of $unzip_src" >&2
        exit 2
    fi
fi
# the Desktop Manager: built with the colours where it can be, unless asked otherwise
if [ -z "$filer" ]; then
    filer=apple
    [ "$compiler" != lpcc ] || [ ! -f "$top_src/APPS/APDM/APDM-DESK.TEXT.unix.txt" ] || filer=colour
fi

# the patches as they are published (tools/lisa/patches, ed scripts) are the rules the steps below change the
# source with: a tree where the two differ is not built from. On this copy of the release each script is then run
# and compared with what the rules give; a copy that is not the release's own files is said and the rules' own
# hashes decide, change by change, as before
$py "$top/tools/lisa/lisapatch.py" check > /dev/null || {
    echo "build-lisa-os: tools/lisa/patches is not in step with tools/lisa/edits (python3 tools/lisa/lisapatch.py export)" >&2
    exit 2
}
$py "$top/tools/lisa/lisapatch.py" check --src "$top_src" | sed -n '2s/^lisapatch: /build-lisa-os: the published patches: /p' || true
$py "$top/tools/lisa/lisapatch.py" check --src "$top_src" > /dev/null 2>&1 ||
    echo "build-lisa-os: note: this copy of the source is not file for file the one the published patches were made from; the rules' own checks decide"

# a step is not repeated when its results are there and were made from the same files with the same options:
# OUT/STEP/made.txt holds the line that says so
stamp() {   # stamp FILE... : sizes and dates of the step's inputs
    ls -l "$@" 2> /dev/null | awk '{print $5, $6, $7, $8}' | cksum | awk '{print $1}'
}
done_already() {   # done_already STEP LINE
    [ "$fresh" = 0 ] && [ -f "$out/$1/made.txt" ] && [ "$(cat "$out/$1/made.txt")" = "$2" ]
}
# a step whose output goes through a pipe (tee, sed) ends with the pipe's status, which is the last command's:
# the step's own is kept in a file by kept and looked at by passed, so that a step that failed stops the build
# and its made.txt is not written (15 December 2026: a kernel whose link list was missing came out as a
# Python error two steps later, and the step would have been skipped as done on the next run)
kept() {   # kept COMMAND... : runs it, its status into OUT/status.txt
    if "$@"; then echo 0 > "$out/status.txt"; else echo "$?" > "$out/status.txt"; fi
}
passed() {   # passed WHAT : stops the build when the step kept last did not succeed
    st=$(cat "$out/status.txt" 2> /dev/null || echo 1)
    rm -f "$out/status.txt"
    [ "$st" = 0 ] && return 0
    echo "build-lisa-os: $1 did not succeed (status $st). Stopped here." >&2
    exit 1
}
t=$top/tools/lisa
# ---- --vsrom (14 December 2026, for images that go to a real Lisa): lisarun takes the file from the
# environment in every step, and the two steps the others follow are done again when it changes
vsline=
if [ -n "$vsrom" ]; then
    [ -f "$vsrom" ] || { echo "build-lisa-os: --vsrom $vsrom: no such file" >&2; exit 2; }
    LISA_VSROM=$(cd "$(dirname "$vsrom")" && pwd)/$(basename "$vsrom")
    export LISA_VSROM
    vsline=" vsrom:$(cksum < "$LISA_VSROM" | awk '{print $1}')"
    echo "build-lisa-os: every step runs as the Lisa whose video state ROM is $vsrom"
    if [ "$cpu" != 68000 ] || [ "$ram" != 2 ]; then
        echo "build-lisa-os: note: a system built for --cpu $cpu --ram $ram does not start on a real Lisa"
    fi
else
    unset LISA_VSROM
fi
# ---- 1. the cross compiler and the Workshop's libraries from its disks; the Workshop itself on a 10 MB ProFile
#         only for --compiler workshop and for --desktop's library
lpcc= basis=
if [ "$compiler" = lpcc ]; then
    lpcc=$(sh "$t/lisa-lpcc-get.sh" ${lpccdir:+--dir "$lpccdir"})
    lpccrev=$(git -C "$lpcc" rev-parse HEAD 2> /dev/null ||
        stamp "$lpcc"/pascal/*.py "$lpcc"/assembler/*.py "$lpcc"/linker/*.py)
    line="libs $(stamp "$t/lisahost.py" "$t/lisafs.py" "$WS2" "$WS4" "$WS6")"
    if done_already libs "$line" && [ -f "$out/libs/Intrinsic.Lib" ]; then
        echo "build-lisa-os: 1 of 7: the cross compiler is in $lpcc; the Workshop's libraries are already in $out/libs"
    else
        echo "build-lisa-os: 1 of 7: the cross compiler is in $lpcc; the Workshop's libraries from its disks"
        mkdir -p "$out/libs"
        rm -f "$out/libs/made.txt"
        kept $py "$t/lisahost.py" boot "$out/libs" "$WS2" "$WS4" "$WS6" | sed 's/^lisahost: /  /'
        passed "taking the Workshop's libraries from its disks"
        echo "$line" > "$out/libs/made.txt"
    fi
    basis="lpcc $lpccrev $(cksum < "$out/libs/made.txt" | awk '{print $1}') $(stamp "$t/lisahost.py")"
fi
if [ "$compiler" = workshop ] || [ -n "$desktop" ]; then
    line="workshop$vsline $(stamp "$t/lisa-workshop.sh" "$t/scripts/install-workshop.lsc" "$roms"/* "$WS1" "$WS2" "$WS3" "$WS4" "$WS5" "$WS6")"
    if done_already workshop "$line" && [ -f "$out/workshop/workshop-profile.dc42" ]; then
        echo "build-lisa-os: ${lpcc:+for --desktop: }1 of 7: the Workshop's ProFile is already in $out/workshop"
    else
        echo "build-lisa-os: ${lpcc:+for --desktop: }1 of 7: installing the Lisa Workshop on a new ProFile"
        rm -f "$out/workshop/made.txt"
        sh "$top/tools/lisa/lisa-workshop.sh" --roms "$roms" --out "$out/workshop" --size 10 ${speed:+--speed "$speed"} \
            "$WS1" "$WS2" "$WS3" "$WS4" "$WS5" "$WS6"
        echo "$line" > "$out/workshop/made.txt"
    fi
    [ "$compiler" = lpcc ] || basis=$(cksum < "$out/workshop/made.txt" | awk '{print $1}')
fi

# ---- 2. the kernel and the low-level drivers, compiled, assembled and linked by the cross compiler or the Workshop
source=$(find "$top_src/LISA_OS/OS" "$top_src/LISA_OS/LIBS/LIBHW" "$top_src/LISA_OS/BUILD" \
    "$top_src/LISA_OS/OS exec files" -type f -exec ls -l {} + | awk '{print $5, $NF}' | cksum | awk '{print $1}')
bigopt= driver= deskopt=
if [ "$bigdisk" = 1 ]; then
    bigopt=--bigdisk driver=$out/kernel/system.cd_profile.obj
fi
[ -z "$desktop" ] || deskopt=--desktop
line="kernel $cpu $ram $years $names $switches$edits${osversion:+ os $osversion}${bigopt:+ bigdisk}${deskopt:+ desktop} $source $basis $(stamp \
    "$t/lisa-osbuild.sh" "$t/lisahost.py" "$t/lisasrc.py" "$t/lisaedit.py" "$t/lisatext.py" "$t/lisaput.py" "$t/lisafs.py" "$t/lisaobj.py" \
    "$t"/scripts/os-*.lsc "$t"/edits/years.edits "$t"/edits/cpu020.edits "$t"/edits/mem.edits \
    "$t"/edits/mem128.edits "$t"/edits/release.edits "$t"/edits/years-from.edits "$t"/edits/osversion.edits \
    "$t"/edits/bigdisk.edits "$t"/edits/desktop.edits)"
if done_already kernel "$line" && [ -f "$out/kernel/system.os.obj" ] && [ -f "$out/kernel/system.lld.obj" ] &&
        { [ -z "$driver" ] || [ -f "$driver" ]; }; then
    echo "build-lisa-os: 2 of 7: the kernel built from source is already in $out/kernel"
else
    mkdir -p "$out/kernel"
    rm -f "$out/kernel/made.txt"
    cpuopt=
    [ "$cpu" = 68000 ] || cpuopt="--cpu $cpu"
    [ "$ram" = 2 ] || cpuopt="$cpuopt --ram $ram"
    if [ "$compiler" = lpcc ]; then
        # (no boot test on the Workshop's disk here: the finished disk is started at the end)
        echo "build-lisa-os: 2 of 7: building the Lisa OS kernel from source with the cross compiler"
        # shellcheck disable=SC2086 # $edits and $cpuopt hold option pairs (file names without spaces)
        kept sh "$top/tools/lisa/lisa-osbuild.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" --out "$out/kernel" \
            --years "$years" --names "$names" --switches "$switches" $cpuopt $edits $bigopt $deskopt \
            ${osversion:+--osversion "$osversion"} | tee "$out/kernel/build.txt"
    else
        echo "build-lisa-os: 2 of 7: building the Lisa OS kernel from source on the Workshop (the longest step)"
        # shellcheck disable=SC2086 # $edits and $cpuopt hold option pairs (file names without spaces)
        kept sh "$top/tools/lisa/lisa-osbuild.sh" --roms "$roms" --src "$top_src" --profile "$out/workshop/workshop-profile.dc42" \
            --pm "$out/workshop/workshop-pm.bin" --out "$out/kernel" --years "$years" --names "$names" \
            --switches "$switches" $cpuopt $edits $bigopt $deskopt ${osversion:+--osversion "$osversion"} ${speed:+--speed "$speed"} |
            tee "$out/kernel/build.txt"
    fi
    passed "building the kernel"
    echo "$line" > "$out/kernel/made.txt"
fi
if ! $py "$top/tools/lisa/lisaobj.py" jumps "$out/kernel/system.os.obj" | grep -q -x "502 3a5f6007ce3344d9"; then
    echo "build-lisa-os: the kernel in $out/kernel is not laid out as Apple's 3.0 kernels (--switches source, or" >&2
    echo "  rules of one's own that add or remove routines): it runs the Workshop, on $out/kernel/os-profile.dc42," >&2
    echo "  but the Office System cannot run on it. Stopped here." >&2
    exit 1
fi

# ---- 3. the Office System on a ProFile of its own, with Apple's kernel as the disks have it
line="office $disk${driver:+ driver $(cksum < "$driver" | awk '{print $1}')}$vsline $(stamp "$t/lisa-install.sh" "$t/scripts/install-office-system.lsc" "$t/scripts/boot-desktop.lsc" "$roms"/* "$OF1" "$OF2" "$OF3" "$OF4" "$OF5")"
if done_already office "$line" && [ -f "$out/office/lisa-profile.dc42" ] && [ -f "$out/office/lisa-pm.bin" ]; then
    echo "build-lisa-os: 3 of 7: the Office System's ProFile is already in $out/office"
else
    echo "build-lisa-os: 3 of 7: installing the Lisa Office System on a new ProFile"
    rm -f "$out/office/made.txt"
    kept sh "$top/tools/lisa/lisa-install.sh" --roms "$roms" --out "$out/office" --size "$disk" ${speed:+--speed "$speed"} \
        ${driver:+--driver "$driver"} \
        "$OF1" "$OF2" "$OF3" "$OF4" "$OF5" | sed '/^lisa-install: done/,$d'
    passed "installing the Office System"
    echo "$line" > "$out/office/made.txt"
fi

# ---- 4. the Clock, the first of the Office System's programs built from source: its year field takes the
#         kernel's sixteen years (21 to 36 with --years real)
clock=
if [ "$years" != stand-in ]; then
    line="clock $compiler $years $(cksum < "$out/kernel/made.txt" | awk '{print $1}') $(cksum < "$out/office/made.txt" | awk '{print $1}') $(stamp \
        "$t/lisa-clock.sh" "$t/lisahost.py" "$t/scripts/clock-build.lsc" "$t"/edits/clock*.edits "$top_src"/APPS/APCL/*)"
    if done_already clock "$line" && [ -f "$out/clock/clock.obj" ] && [ -f "$out/clock/clock.phrase" ]; then
        echo "build-lisa-os: 4 of 7: the Clock built from source is already in $out/clock"
    else
        echo "build-lisa-os: 4 of 7: building the Office System's Clock from source, for this century's years"
        mkdir -p "$out/clock"
        rm -f "$out/clock/made.txt"
        if [ "$compiler" = lpcc ]; then
            sh "$top/tools/lisa/lisa-clock.sh" --lpcc "$lpcc" --libs "$out/libs" --psyscall "$out/kernel/psyscall.obj" \
                --src "$top_src" --office "$out/office/lisa-profile.dc42" --out "$out/clock" --years "$years"
        else
            sh "$top/tools/lisa/lisa-clock.sh" --roms "$roms" --src "$top_src" --build "$out/kernel/os-profile.dc42" \
                --pm "$out/kernel/os-pm.bin" --office "$out/office/lisa-profile.dc42" --out "$out/clock" \
                --years "$years" --cpu "$cpu" --ram "$ram" ${speed:+--speed "$speed"}
        fi
        rm -f "$out/clock/clock-profile.dc42"
        echo "$line" > "$out/clock/made.txt"
    fi
    clock="{T13}obj=$out/clock/clock.obj {T13}PHRASE=$out/clock/clock.phrase"
else
    echo "build-lisa-os: 4 of 7: the Clock stays Apple's (its years are the kernel's: 81 to 95)"
fi

# ---- 5. Aurora68's own tools for the Office System, built by the cross compiler (or the Workshop on the kernel
#         build's ProFile)
a68tools=
if [ "$owntool" != off ]; then
    line="a68tools $compiler $owntool $(cksum < "$out/kernel/made.txt" | awk '{print $1}') $(stamp \
        "$t/lisa-a68tools.sh" "$t/lisa-lpcc.sh" "$t/lisaicon.py" "$t/mkzones.py" "$t"/icons/* \
        "$t"/a68info/* "$t"/a68mand/* "$t"/a68clock/* "$t"/a68net/* "$t"/a68term/* "$t"/lisatcp/* "$t"/a68share/* "$t"/a68color/* "$t/lisatext.py" "$t/lisaarm.py" \
        "$top/sdk/native/a68arm.h" "$top/sdk/native/a68arm_rt.c" "$top/sdk/native/a68arm.ld" \
        "$top/sdk/native/mkblob.py") arm:$(sh "$t/lisa-a68tools.sh" --arm-check)"
    if done_already a68tools "$line" && [ -f "$out/a68tools/tools.txt" ]; then
        echo "build-lisa-os: 5 of 7: Aurora68's tools are already in $out/a68tools"
    else
        echo "build-lisa-os: 5 of 7: building Aurora68's tools for the Office System"
        mkdir -p "$out/a68tools"
        rm -f "$out/a68tools/made.txt"
        if [ "$compiler" = lpcc ]; then
            # the tools in the order lisa-a68tools.sh puts them in the desktop's list, whatever --tool's order
            wanted=
            for tool in info mand clock net term share colour; do
                case ",$owntool," in *",$tool,"*) wanted="$wanted $tool" ;; esac
            done
            # shellcheck disable=SC2086 # $wanted holds the tools' words
            sh "$top/tools/lisa/lisa-lpcc.sh" --lpcc "$lpcc" --libs "$out/libs" --psyscall "$out/kernel/psyscall.obj" \
                --out "$out/a68tools" $wanted
        else
            sh "$top/tools/lisa/lisa-a68tools.sh" --roms "$roms" --build "$out/kernel/os-profile.dc42" \
                --pm "$out/kernel/os-pm.bin" --out "$out/a68tools" --tools "$owntool" --cpu "$cpu" --ram "$ram" \
                ${speed:+--speed "$speed"}
        fi
        echo "$line" > "$out/a68tools/made.txt"
    fi
    a68tools=$out/a68tools/tools.txt
else
    echo "build-lisa-os: 5 of 7: Aurora68's tools are left out (--tool off)"
fi
# ---- and the Desktop Manager from source with the colour icons (15 December 2026), on this computer; with
#      --desktop it is built at the end, after the library
filerobj=
if [ "$filer" = colour ] && [ -z "$desktop" ]; then
    line="filer colour $lpccrev $(cksum < "$out/libs/made.txt" | awk '{print $1}') $(stamp "$t/lisa-filer.sh" "$t/lisahost.py" \
        "$t/lisasrc.py" "$t/lisaedit.py" "$t/lisaobj.py" "$t"/edits/filer.edits "$t"/edits/colour-icons.edits \
        "$t"/edits/shut-down.edits "$top_src"/APPS/APDM/*)"
    if done_already filer "$line" && [ -f "$out/filer/filer.obj" ]; then
        echo "build-lisa-os: 5 of 7: the Desktop Manager with the colour icons is already in $out/filer"
    else
        echo "build-lisa-os: 5 of 7: building the Desktop Manager with the colour icons"
        mkdir -p "$out/filer"
        rm -f "$out/filer/made.txt" "$out/filer/filer.obj"
        kept sh "$t/lisa-filer.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" --out "$out/filer" --colour \
            > "$out/filer/build.txt" 2>&1
        grep -e '^lisa-filer: [0-9]* segments' -e '^lisa-filer: each of' "$out/filer/build.txt" | sed 's/^lisa-filer: /  /' || true
        passed "building the Desktop Manager (its log: $out/filer/build.txt)"
        echo "$line" > "$out/filer/made.txt"
    fi
    filerobj=$out/filer/filer.obj
fi

# ---- 6. the new kernel, drivers and Clock over Apple's on a copy of the Office System's ProFile, and
#         Aurora68's tools beside them (as they were first made: the ones made now replace them at the end)
echo "build-lisa-os: 6 of 7: what was built onto the Office System's ProFile"
for f in lisa-profile.dc42 lisa-pm.bin; do
    [ ! -e "$out/$f" ] || mv "$out/$f" "$out/$f.old"
done
# shellcheck disable=SC2086 # $clock holds NAME=FILE pairs (OUT was checked for spaces)
$py "$top/tools/lisa/lisaput.py" "$out/office/lisa-profile.dc42" "$out/lisa-profile.dc42" \
    --replace "system.os=$out/kernel/system.os.obj" "SYSTEM.LLD=$out/kernel/system.lld.obj" \
    ${driver:+"SYSTEM.CD_PROFILE=$driver"} ${filerobj:+"shell.Office System=$filerobj"} $clock > "$out/put.log"
cp "$out/office/lisa-pm.bin" "$out/lisa-pm.bin"
$py "$top/tools/lisa/lisafs.py" "$out/lisa-profile.dc42" get system.os "$out/check.os"
if ! cmp -s "$out/check.os" "$out/kernel/system.os.obj"; then
    echo "build-lisa-os: the kernel on $out/lisa-profile.dc42 is not the one just built" >&2
    exit 1
fi
rm -f "$out/check.os"
# 16 December 2026, the evening: section 74 put the tools on only at the end, and the owner's next build stopped
# there with no disk: the desktop's list on a disk that has had ten applications copied to it is longer than the
# one page lisadesk.py writes. So the tools' entries go in here again, on the Office System's own disk, but from
# a copy of the tools kept as they were when this list of tools was first made (OUT/a68first), so that this disk,
# and the applications' step and the system library made from it, stay as they were while only a tool's program
# changes; the programs made now are put in place of those at the end (lisaput.py --replace keeps the entry,
# the label and the dates)
a68first=
if [ -n "$a68tools" ]; then
    list=$(while IFS="$(printf '\t')" read -r number object name; do
        printf '%s %s %s %s|' "$number" "$name" "$([ -e "${object%.obj}.icon" ] && echo icon)" \
            "$([ -e "${object%.obj}.zones" ] && echo zones)"
    done < "$a68tools")
    if [ ! -f "$out/a68first/list.txt" ] || [ "$(cat "$out/a68first/list.txt")" != "$list" ]; then
        mkdir -p "$out/a68first"
        : > "$out/a68first/tools.txt"
        while IFS="$(printf '\t')" read -r number object name; do
            base=$(basename "${object%.obj}")
            cp "$object" "$out/a68first/$base.obj"
            for ext in icon zones; do
                rm -f "${out:?}/a68first/$base.$ext"
                [ ! -e "${object%.obj}.$ext" ] || cp "${object%.obj}.$ext" "$out/a68first/$base.$ext"
            done
            printf '%s\t%s\t%s\n' "$number" "$out/a68first/$base.obj" "$name" >> "$out/a68first/tools.txt"
        done < "$a68tools"
        echo "$list" > "$out/a68first/list.txt"
    fi
    a68first=$out/a68first/tools.txt
    while IFS="$(printf '\t')" read -r number object name; do
        mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
        icon=
        [ ! -e "${object%.obj}.icon" ] || icon="{T$number}ICON=${object%.obj}.icon"
        zones=
        [ ! -e "${object%.obj}.zones" ] || zones="{T$number}zones=${object%.obj}.zones"
        $py "$top/tools/lisa/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.step2.dc42" \
            "{T$number}obj=$object" ${icon:+"$icon"} ${zones:+"$zones"} >> "$out/put.log"
        $py "$top/tools/lisa/lisadesk.py" "$out/lisa-profile.step2.dc42" "$out/lisa-profile.dc42" \
            --tool "$number" "$name" >> "$out/put.log"
        rm -f "$out/lisa-profile.step1.dc42" "$out/lisa-profile.step2.dc42"
    done < "$a68first"
fi

# ---- 7. the applications, copied from their disks by the Office System itself, running on the new kernel.
#         The step's results are kept with what they were made from: the five steps before it (step 6 only
#         puts their results together, the same way every time) and the disks
softnames= softleft=
if [ -n "$softplan" ]; then
    made=$(cat "$out/office/made.txt" "$out/kernel/made.txt" "$out/clock/made.txt" \
        ${filerobj:+"$out/filer/made.txt"} ${a68first:+"$out/a68first/list.txt"} 2> /dev/null |
        cksum | awk '{print $1}')
    # shellcheck disable=SC2046 # the disks' names have no spaces (lisa-software.sh copies those that do)
    line="software $cpu $ram $years $owntool $made${noopen:+ no-open-check} $(stamp "$t/lisa-software.sh" "$t/lisasoft.py" "$t/lisadesk.py" \
        "$t/lisafs.py" "$t/lisascript.c" $(echo "$softplan" | cut -f 5,6 | tr '\t' '\n' | grep -v '^-$'))"
    if done_already software "$line" && [ -f "$out/software/software-profile.dc42" ] &&
            [ -f "$out/software/software-pm.bin" ] && [ -f "$out/software/software.txt" ]; then
        echo "build-lisa-os: 7 of 7: the disk with the applications on it is already in $out/software"
    else
        echo "build-lisa-os: 7 of 7: the applications, copied from their disks by the Office System (a Lisa's run for each)"
        mkdir -p "$out/software"
        rm -f "$out/software/made.txt"
        softcpu=
        [ "$cpu" = 68000 ] || softcpu="--cpu $cpu"
        [ "$ram" = 2 ] || softcpu="$softcpu --ram $ram"
        # shellcheck disable=SC2086 # $softcpu holds option pairs
        sh "$top/tools/lisa/lisa-software.sh" --roms "$roms" --profile "$out/lisa-profile.dc42" \
            --pm "$out/lisa-pm.bin" --desktop "$out/office/installed-desktop.pbm" --software "$software" \
            --out "$out/software" --years "$years" $softcpu ${speed:+--speed "$speed"} \
            ${noopen:+--no-open-check}
        echo "$line" > "$out/software/made.txt"
    fi
    cp "$out/software/software-profile.dc42" "$out/lisa-profile.dc42"
    cp "$out/software/software-pm.bin" "$out/lisa-pm.bin"
    softnames=$(grep -e '^copied' -e '^there' "$out/software/software.txt" | cut -f 3 | tr '\n' ',' | sed 's/,$//; s/,/, /g')
    softleft=$(grep '^left' "$out/software/software.txt" | cut -f 2,3 | sed 's/\t/: /' || true)
    softaside=$(grep -c '^aside' "$out/software/software.txt" || true)
else
    echo "build-lisa-os: 7 of 7: no applications are copied: $softwhy"
fi

# ---- --desktop: the first system library built from source for the larger screen, in place of Apple's on
#      the finished disk (14 December 2026). After the applications, whose copying is told where it is by the
#      Lisa's own screen; the Office System is started on the new library, at the Lisa's own size, by the step
if [ -n "$desktop" ]; then
    # 16 December 2026: with the colours (--filer colour, the default with the cross compiler), LisaGraf tells
    # the colour plane what it draws (tools/lisa/edits/colour-lib.edits)
    colourlib=
    [ "$filer" != colour ] || colourlib=--colour
    line="syslib $cpu $ram $years $filer $(cksum < "$out/lisa-profile.dc42" | awk '{print $1}') $(cksum < "$out/kernel/made.txt" | awk '{print $1}') $(stamp \
        "$t/lisa-syslib.sh" "$t/lisalib.py" "$t/lisaedit.py" "$t/lisaobj.py" "$t/lisaput.py" "$t"/edits/desktop-lib.edits \
        "$t"/edits/colour-lib.edits)"
    if done_already syslib "$line" && [ -f "$out/syslib/office-profile.dc42" ] && [ -f "$out/syslib/office-pm.bin" ] &&
            [ -f "$out/syslib/lib-profile.dc42" ] && [ -f "$out/syslib/lib-pm.bin" ]; then
        echo "build-lisa-os: for --desktop: the system library built from source is already in $out/syslib"
    else
        echo "build-lisa-os: for --desktop: building the first system library from source on the Workshop"
        mkdir -p "$out/syslib"
        rm -f "$out/syslib/made.txt" "$out/syslib/office-profile.dc42"
        libcpu=
        [ "$cpu" = 68000 ] || libcpu="--cpu $cpu"
        [ "$ram" = 2 ] || libcpu="$libcpu --ram $ram"
        # shellcheck disable=SC2086 # $libcpu holds option pairs
        sh "$top/tools/lisa/lisa-syslib.sh" --roms "$roms" --src "$top_src" --profile "$out/workshop/workshop-profile.dc42" \
            --pm "$out/workshop/workshop-pm.bin" --out "$out/syslib" --desktop $colourlib --office "$out/lisa-profile.dc42" \
            --office-pm "$out/lisa-pm.bin" --years "$years" $libcpu ${speed:+--speed "$speed"} > "$out/syslib/build.txt"
        grep -e '^lisa-syslib: the library is' -e '^lisa-syslib: the Office System started' "$out/syslib/build.txt" |
            sed 's/^lisa-syslib: /  /'
        echo "$line" > "$out/syslib/made.txt"
    fi
    # ---- and the Desktop Manager built from source, in place of Apple's on the finished disk (15 December
    #      2026: the owner could not drag windows below a certain point on the larger screen, and Apple's
    #      Desktop Manager keeps every window it has moved within 720 by 364). Built on the Workshop's disk
    #      the library's build leaves, on Apple's own kernel; the two starts below are its test on this disk
    #      With the cross compiler (15 December 2026) it is built on this computer from the Workshop's libraries
    #      instead, the same program byte for byte, and with --filer colour the colour icons are added
    colouropt=
    [ "$filer" != colour ] || colouropt=--colour
    line="filer $compiler $filer $lpccrev $(cksum < "$out/syslib/made.txt" | awk '{print $1}') $(stamp "$t/lisa-filer.sh" "$t/scripts/filer-build.lsc" \
        "$t/lisasrc.py" "$t/lisaedit.py" "$t/lisaput.py" "$t/lisafs.py" "$t/lisatext.py" "$t/lisascript.c" "$t/lisahost.py" \
        "$t/lisaobj.py" "$t"/edits/filer.edits "$t"/edits/desktop-filer.edits "$t"/edits/colour-icons.edits "$t"/edits/shut-down.edits \
        "$top_src"/APPS/APDM/*)"
    if [ "$store" = 1 ]; then
        line="$line store $(stamp "$t"/edits/lisastore.edits "$t"/apdm/*)"
        storeopt=--store
    fi
    if done_already filer "$line" && [ -f "$out/filer/filer.obj" ]; then
        echo "build-lisa-os: for --desktop: the Desktop Manager built from source is already in $out/filer"
    else
        mkdir -p "$out/filer"
        rm -f "$out/filer/made.txt" "$out/filer/filer.obj"
        if [ "$compiler" = lpcc ]; then
            echo "build-lisa-os: for --desktop: building the Desktop Manager from source${colouropt:+ with the colour icons}"
            # shellcheck disable=SC2086 # $colouropt is one word or none
            kept sh "$top/tools/lisa/lisa-filer.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" --out "$out/filer" \
                --desktop $colouropt $storeopt > "$out/filer/build.txt" 2>&1
        else
            echo "build-lisa-os: for --desktop: building the Desktop Manager from source on the Workshop"
            # shellcheck disable=SC2086 # $colouropt is one word or none
            kept sh "$top/tools/lisa/lisa-filer.sh" --roms "$roms" --src "$top_src" --build "$out/syslib/lib-profile.dc42" \
                --pm "$out/syslib/lib-pm.bin" --out "$out/filer" --desktop $colouropt $storeopt ${speed:+--speed "$speed"} \
                > "$out/filer/build.txt" 2>&1
        fi
        passed "building the Desktop Manager (its log: $out/filer/build.txt)"
        grep -e '^lisa-filer: [0-9]* segments' -e '^lisa-filer: each of' "$out/filer/build.txt" | sed 's/^lisa-filer: /  /'
        echo "$line" > "$out/filer/made.txt"
    fi
    $py "$t/lisaput.py" "$out/syslib/office-profile.dc42" "$out/lisa-profile.dc42" \
        --replace "shell.Office System=$out/filer/filer.obj" > /dev/null
    cp "$out/syslib/office-pm.bin" "$out/lisa-pm.bin"
    # ---- and LisaGraph in colour (16 December 2026, docs/28-lisa.md section 86): when the applications' copying
    #      put LisaGraph on the disk ({T2}obj, a segment named BGInit in it), it is built from source with
    #      tools/lisa/edits/colour-graph.edits and put in place of Apple's; it fills in colour only with this library
    if [ "$filer" = colour ] && [ "$compiler" = lpcc ] && [ -f "$top_src/APPS/APBG/apbg-TTL.TEXT.unix.txt" ] &&
            $py "$t/lisafs.py" "$out/lisa-profile.dc42" get '{T2}obj' "$out/t2.obj" > /dev/null 2>&1 &&
            grep -a -q BGInit "$out/t2.obj"; then
        line="graph $lpccrev $(cksum < "$out/libs/made.txt" | awk '{print $1}') $(cksum < "$out/t2.obj" | awk '{print $1}') $(stamp \
            "$t/lisa-graph.sh" "$t/lisagraph/a68bg.text" "$t"/edits/colour-graph.edits "$t/lisasrc.py" "$t/lisaedit.py" \
            "$t/lisahost.py" "$t/lisaobj.py" "$t/lisafs.py" "$top_src"/APPS/APBG/*)"
        if done_already graph "$line" && [ -f "$out/graph/lisagraph.obj" ]; then
            echo "build-lisa-os: for --desktop: LisaGraph in colour is already in $out/graph"
        else
            echo "build-lisa-os: for --desktop: building LisaGraph from source, in colour"
            mkdir -p "$out/graph"
            rm -f "$out/graph/made.txt" "$out/graph/lisagraph.obj"
            kept sh "$t/lisa-graph.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" --office "$out/lisa-profile.dc42" \
                --out "$out/graph" > "$out/graph/build.txt" 2>&1
            passed "building LisaGraph (its log: $out/graph/build.txt)"
            grep "^lisa-graph: LCORBGLIB's" "$out/graph/build.txt" | sed 's/^lisa-graph: /  /' || true
            echo "$line" > "$out/graph/made.txt"
        fi
        mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
        $py "$t/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.dc42" \
            --replace "{T2}obj=$out/graph/lisagraph.obj" >> "$out/put.log"
        rm -f "$out/lisa-profile.step1.dc42"
    fi
    rm -f "$out/t2.obj"
    # ---- and LisaDraw in colour (17 December 2026, docs/28-lisa.md section 87): the same for LisaDraw ({T4}obj, a
    #      segment named Reshape in it), with tools/lisa/edits/colour-draw.edits
    if [ "$filer" = colour ] && [ "$compiler" = lpcc ] && [ -f "$top_src/APPS/APLD/APLD-DRW.TEXT.unix.txt" ] &&
            $py "$t/lisafs.py" "$out/lisa-profile.dc42" get '{T4}obj' "$out/t4.obj" > /dev/null 2>&1 &&
            grep -a -q Reshape "$out/t4.obj"; then
        line="draw $lpccrev $(cksum < "$out/libs/made.txt" | awk '{print $1}') $(cksum < "$out/t4.obj" | awk '{print $1}') $(stamp \
            "$t/lisa-draw.sh" "$t/lisadraw/a68ld.text" "$t"/edits/colour-draw.edits "$t/lisasrc.py" "$t/lisaedit.py" \
            "$t/lisahost.py" "$t/lisaobj.py" "$t/lisafs.py" "$top_src"/APPS/APLD/*)"
        if done_already draw "$line" && [ -f "$out/draw/lisadraw.obj" ]; then
            echo "build-lisa-os: for --desktop: LisaDraw in colour is already in $out/draw"
        else
            echo "build-lisa-os: for --desktop: building LisaDraw from source, in colour"
            mkdir -p "$out/draw"
            rm -f "$out/draw/made.txt" "$out/draw/lisadraw.obj"
            kept sh "$t/lisa-draw.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" --office "$out/lisa-profile.dc42" \
                --out "$out/draw" > "$out/draw/build.txt" 2>&1
            passed "building LisaDraw (its log: $out/draw/build.txt)"
            echo "$line" > "$out/draw/made.txt"
        fi
        mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
        $py "$t/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.dc42" \
            --replace "{T4}obj=$out/draw/lisadraw.obj" >> "$out/put.log"
        rm -f "$out/lisa-profile.step1.dc42"
    fi
    rm -f "$out/t4.obj"
    # ---- and the table editor in colour (17 December 2026, docs/28-lisa.md section 88): negative numbers in red in
    #      LisaCalc (and in LisaGraph's and LisaList's tables): SYS2LIB built from source with
    #      tools/lisa/edits/colour-calc.edits, put on the disk with its directory changed to match
    if [ "$filer" = colour ] && [ "$compiler" = lpcc ] &&
            [ -f "$top_src/LISA_OS/LIBS/LIBTE/LIBTE-SHOCELL.TEXT.unix.txt" ] &&
            $py "$t/lisafs.py" "$out/lisa-profile.dc42" get SYS2LIB.OBJ "$out/sys2lib.now" > /dev/null 2>&1 &&
            $py "$t/lisafs.py" "$out/lisa-profile.dc42" get INTRINSIC.LIB "$out/intrinsic.now" > /dev/null 2>&1; then
        line="calc $lpccrev $(cksum < "$out/libs/made.txt" | awk '{print $1}') $(cksum < "$out/sys2lib.now" | awk '{print $1}') $(cksum \
            < "$out/intrinsic.now" | awk '{print $1}') $(stamp "$t/lisa-sys2lib.sh" "$t/lisacalc/a68te.text" \
            "$t"/edits/colour-calc.edits "$t/lisalib.py" "$t/lisasrc.py" "$t/lisaedit.py" "$t/lisahost.py" "$t/lisaobj.py" \
            "$t/lisafs.py" "$top_src"/LISA_OS/LIBS/LIBTE/* "$top_src"/LISA_OS/LIBS/LIBDB/*)"
        if done_already calc "$line" && [ -f "$out/calc/sys2lib.obj" ] && [ -f "$out/calc/intrinsic.lib" ]; then
            echo "build-lisa-os: for --desktop: the table editor in colour is already in $out/calc"
        else
            echo "build-lisa-os: for --desktop: building the second system library (the table editor) from source, in colour"
            mkdir -p "$out/calc"
            rm -f "$out/calc/made.txt" "$out/calc/sys2lib.obj" "$out/calc/intrinsic.lib"
            kept sh "$t/lisa-sys2lib.sh" --lpcc "$lpcc" --libs "$out/libs" --src "$top_src" \
                --office "$out/lisa-profile.dc42" --out "$out/calc" > "$out/calc/build.txt" 2>&1
            passed "building SYS2LIB (its log: $out/calc/build.txt)"
            grep -e '^lisa-sys2lib: plain: [0-9]' -e '^lisalib: .*colour build' "$out/calc/build.txt" |
                sed -e 's/^lisa-sys2lib: plain: /  without the rules, /' -e 's/^lisalib: /  /' || true
            echo "$line" > "$out/calc/made.txt"
        fi
        mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
        $py "$t/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.dc42" \
            --replace "SYS2LIB.OBJ=$out/calc/sys2lib.obj" "INTRINSIC.LIB=$out/calc/intrinsic.lib" >> "$out/put.log"
        rm -f "$out/lisa-profile.step1.dc42"
    fi
    rm -f "$out/sys2lib.now" "$out/intrinsic.now"
fi

# ---- Aurora68's tools as they were made now, in place of those step 6 put on (16 December 2026): a change to a
#      tool leaves the applications' copying (7), the system library and the Desktop Manager as they were made
if [ -n "$a68tools" ]; then
    set --
    while IFS="$(printf '\t')" read -r number object name; do
        set -- "$@" "{T$number}obj=$object"
        [ ! -e "${object%.obj}.icon" ] || set -- "$@" "{T$number}ICON=${object%.obj}.icon"
        [ ! -e "${object%.obj}.zones" ] || set -- "$@" "{T$number}zones=${object%.obj}.zones"
    done < "$a68tools"
    mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
    $py "$t/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.dc42" --replace "$@" >> "$out/put.log"
    rm -f "$out/lisa-profile.step1.dc42"
    echo "build-lisa-os: Aurora68's tools on the disk are the ones just made"
fi

# ---- --native-net: Riptide for the Lisa's own 68000, last, so that every way the disk was made above has it
if [ -n "$nativenet" ] && [ "$nativenet" != off ]; then
    if [ ! -f "$nativenet" ] || [ "$(head -c 4 "$nativenet")" != L68N ]; then
        echo "build-lisa-os: --native-net $nativenet is not a LisaTCP.n68 (Riptide's make -f Makefile.lisa native)" >&2
        exit 1
    fi
    mv "$out/lisa-profile.dc42" "$out/lisa-profile.step1.dc42"
    $py "$t/lisaput.py" "$out/lisa-profile.step1.dc42" "$out/lisa-profile.dc42" "LisaTCP.n68=$nativenet" >> "$out/put.log"
    rm -f "$out/lisa-profile.step1.dc42"
    echo "build-lisa-os: LisaTCP.n68 is on the disk: LisaTCP's programs run Riptide themselves where no card answers"
fi

# ---- a start from the finished disk (on lisarun as its sources are now: with the cross compiler no step before
#      this one may have run it)
sh "$t/build.sh" --if-old "$top/build/lisa" > /dev/null
rom() {
    echo "$roms/$(ls "$roms" | grep -i -E "$1" | sort | tail -1)"
}
mkdir -p "$out/start"
cp "$out/office/installed-desktop.pbm" "$out/start/installed-desktop.pbm"
runopts="--years $years"
tokens="lisa.floppy=none"
[ "$years" = stand-in ] || tokens="$tokens lisa.years=$years"
if [ "$cpu" != 68000 ]; then
    runopts="$runopts --cpu $cpu --cpu-compat=loader"
    tokens="$tokens lisa.cpu=$cpu-loader"
fi
if [ "$ram" != 2 ]; then
    runopts="$runopts --ram $ram"
    tokens="$tokens lisa.ram=$ram"
fi
# shellcheck disable=SC2086 # $runopts holds options
if ! OUT="$out/start" "$top/build/lisa/lisarun" --hi "$(rom '341-?0175')" --lo "$(rom '341-?0176')" \
        --io "$(rom '341-?0290')" --prom "$(rom '342-?0172')" --profile "$out/lisa-profile.dc42" \
        --pm "$out/lisa-pm.bin" --date now --speed "${speed:-4}" $runopts \
        --script "$top/tools/lisa/scripts/boot-desktop.lsc" --screen "$out/start/last.pbm" > "$out/start/start.log" 2>&1; then
    grep "^lisarun: script\|^lisarun: the script" "$out/start/start.log" >&2 || true
    echo "build-lisa-os: the Office System did not reach its desktop on the new kernel; the screen is" >&2
    echo "  $out/start/last.pbm and the log $out/start/start.log" >&2
    exit 1
fi
grep "the clock at\|ProFile:" "$out/start/start.log" | sed 's/^lisarun: /  /'
# ---- and, with --desktop, once more with the larger screen on offer: the picture is of that size
if [ -n "$desktop" ]; then
    tokens="$tokens lisa.screen=$desktop"
    {
        echo 'busy 300'
        echo 'wait 60'
        echo 'idle 4 300'
        echo 'shot ${OUT}/boot-larger-desktop.pbm'
        echo 'power'
        echo 'off 300'
        echo 'end'
    } > "$out/start/desktop.lsc"
    rm -f "$out/start/boot-larger-desktop.pbm"
    # shellcheck disable=SC2086 # $runopts holds options
    if ! OUT="$out/start" "$top/build/lisa/lisarun" --hi "$(rom '341-?0175')" --lo "$(rom '341-?0176')" \
            --io "$(rom '341-?0290')" --prom "$(rom '342-?0172')" --profile "$out/lisa-profile.dc42" \
            --pm "$out/lisa-pm.bin" --date now --speed "${speed:-4}" $runopts --desktop "$desktop" \
            --script "$out/start/desktop.lsc" --screen "$out/start/last-larger.pbm" > "$out/start/start-larger.log" 2>&1 ||
            ! head -n 2 "$out/start/boot-larger-desktop.pbm" | grep -q -x "$deskw $deskh"; then
        echo "build-lisa-os: the Office System did not come up on a screen of $desktop; the screen is" >&2
        echo "  $out/start/last-larger.pbm and the log $out/start/start-larger.log" >&2
        exit 1
    fi
    runopts="$runopts --desktop $desktop"
fi
echo "build-lisa-os: done. The Office System started from the new disk on the kernel built from source, for the"
echo "  $cpu with $ram MB, and reached its desktop (the screen: $out/start/boot-desktop.pbm)."
[ -z "$clock" ] || echo "  The Clock on it is built from source too: its year field takes $((yearsfrom % 100)) to $((yearsto % 100)), for $yearsfrom to $yearsto."
[ "$yearsfrom" = 2021 ] || echo "  This system counts its time stamps from 1929 (to 2065): dates written by another Lisa OS read 28 years late."
[ -z "$osversion" ] || echo "  The kernel calls itself Lisa OS $osversion."
[ -z "$desktop" ] || echo "  It takes a larger screen when one is offered: started with $desktop, its desktop is $out/start/boot-larger-desktop.pbm."
[ -z "$desktop" ] || echo "  Its first system library and its Desktop Manager are built from source for that: windows go anywhere on it."
[ -z "$driver" ] || echo "  Its ProFile driver is built from source too, and takes a drive of up to 262,136 blocks (128 MB) at its word."
[ -z "$a68tools" ] || echo "  Aurora68's tools are in the disk's window: $(cut -f 3 "$a68tools" | tr '\n' ',' | sed 's/,$//; s/,/, /g')."
if [ -n "$softnames" ]; then
    echo "  The applications on it, copied by the Office System from their disks: $softnames."
    echo "  Apple's own are tied by Apple's protection to this Lisa's serial number, which is the Pi's too as long"
    echo "  as the card gives the Lisa no video state ROM of its own. The disks as the Lisa left them are in"
    echo "  $out/software/disks; the files in $software were not written."
fi
if [ -n "$softleft" ]; then
    echo "  NOT on it, though in $software:"
    echo "$softleft" | sed 's/^/    /'
fi
if [ "${softaside:-0}" -gt 0 ]; then
    echo "  $softaside more disks in $software were not for copying (other copies of the same tools, disks"
    echo "  a Lisa starts from, disks that are not the Office System's): $out/software/software.txt names each."
fi
echo
echo "  THE DISK IMAGE:  $out/lisa-profile.dc42"
echo "    (the Lisa's ProFile hard disk of $disk MB, $(wc -c < "$out/lisa-profile.dc42" | tr -d ' ') bytes), and beside it its settings,"
echo "                   $out/lisa-pm.bin"
echo "    (the Lisa's parameter memory). Both go together."
echo
echo "  For the Pi: copy those two files to the card's root, beside the ROMs, and add to cmdline.txt:"
echo "    $tokens"
# which kernel8.img such a disk needs: the things an older kernel does not have, the latest last. 15 December
# 2026: the colour was missing from this list, and the owner's Pi, with a kernel from before the colour plane
# and nothing here saying otherwise, showed this disk in black and white
kneed=
[ "$disk" -le 21 ] || kneed="git:e99c810 or later (older ones take a disk of up to 21 MB)"
[ -z "$desktop" ] || kneed="git:7b31d62 or later (older ones show 720 by 364)"
[ "$owntool" = off ] && [ "$filer" != colour ] ||
    kneed="git:03a3217 or later (older ones show Aurora68's tools and the desktop's icons in black and white)"
[ -z "$kneed" ] || echo "  The card's kernel8.img must be $kneed; the Aurora68 tool shows which it is."
echo "  On this computer lisarun has no window: it runs the Lisa for a time and saves its screen as a picture"
echo "  ($out/screen.pbm here, after two minutes of the Lisa's time):"
echo "    \"$top/build/lisa/lisarun\" --hi \"$(rom '341-?0175')\" --lo \"$(rom '341-?0176')\" \\"
echo "      --io \"$(rom '341-?0290')\" --prom \"$(rom '342-?0172')\" \\"
echo "      --profile \"$out/lisa-profile.dc42\" --pm \"$out/lisa-pm.bin\" --date now $runopts \\"
echo "      --seconds 120 --screen \"$out/screen.pbm\""
echo "  These files hold Apple's software and software built from Apple's source: they are for this computer"
echo "  and the owner's own Lisa or Pi, and may not be passed on."
