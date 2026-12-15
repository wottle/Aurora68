#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-software.sh - copies applications for the Lisa Office System from their disks onto an Office
# System ProFile, the way a Lisa's owner did it: each disk into the drive of a Lisa running the Office System
# (lisarun, in script mode), its window opened, each icon duplicated and the duplicate carried to the hard
# disk's icon, the disk ejected, the Lisa switched off.
#
# Backstory (14 December 2026): the owner pointed at the Internet Archive's collection of Lisa software ("just
# about every piece of software created for the Lisa", one zip of some 780 files, most of them recordings of
# the disks' magnetic flux) and asked for what makes sense of it to be in the image the one-command build
# makes: the Lisa's own applications, not the other operating systems. For the Office System 3.0 the build
# installs, that is the seven tools Apple sold with it, a disk each (LisaWrite, LisaCalc, LisaDraw, LisaGraph,
# LisaList, LisaProject, LisaTerminal; LisaWrite's dictionary goes on on a second disk), and the three
# applications other people wrote for it that the collection has (a calendar, a telephone dialler, a label
# printer). Any other application's disk for Office System 3 in the folder is taken the same way: nothing here
# knows the ten by name.
#
#   tools/lisa/lisa-software.sh --roms DIR --profile FILE --pm FILE --desktop FILE --software DIR --out DIR
#                               [--cpu 68020|68030] [--ram N] [--years stand-in] [--speed N] [--one-by-one] [--no-open-check]
#   tools/lisa/lisa-software.sh --list DIR [--stage DIR]
#
# --profile and --pm are the Office System's ProFile and its parameter memory (the one-command build's
# lisa-profile.dc42 and lisa-pm.bin); both are copied, never written. --desktop is the picture of the desktop's
# menu bar the installation of that ProFile ended on (OUT/office/installed-desktop.pbm), by which the script
# knows the desktop is up. --software is the folder of disk images (DiskCopy 4.2, as tools/lisa/lisafetch.py
# leaves them under the kind "software"); what each is is read from the disk itself, whatever the file is
# called, and --list prints just that. --cpu, --ram and --years are what the kernel on the ProFile was built
# for. The disks may lie in the folder itself, in folders inside it or in zips in it, and their names may have
# spaces (the same day, when the owner asked whether unzipping an archive of applications into the folder was
# enough: it was not, and now it is). Those the scripts cannot name as they are, are copied first, to OUT/in,
# or for --list to --stage's folder, or to one that is taken away again (lisasoft.py gather).
#
# The results, in OUT: software-profile.dc42 and software-pm.bin, the ProFile with the applications on it and
# its parameter memory; software.txt, a line for each disk (copied, there already, or left out and why);
# disks/, each disk as the Lisa left it; and a folder for each tool with its scripts, its logs, the screen
# before the disk was ejected and the screen with the tool open.
#
# Apple's tools are protected, and so are some of other makers'. The first time one is copied from its disk,
# the Office System says that this copy and all later ones can be used only on this Lisa, and writes the
# Lisa's number on the disk and in the copy. A disk another Lisa has copied from carries that Lisa's number:
# the Office System still copies from it, without a word, and the copy then refuses to open ("not licensed
# for use on this Lisa"). This script does not touch any of that: it presses the button a person would
# press, and Apple's software does the rest. It only reads the mark (lisasoft.py says where it is), and
# a disk tied to another Lisa is LEFT OUT and named, in the output and in software.txt, and the rest go on:
# what to do about it is the owner's decision. The tools copied here are tied to the number of Aurora68's
# Lisa, which is the same in lisarun and on the Pi as long as the card gives the Lisa no video state ROM of
# its own (the number then comes from that ROM, and the tools would say they belong to another Lisa). This
# Lisa's number is learnt from the first fresh disk it copies, and those come first; a tied disk that comes
# with no such is copied with a warning, since it cannot be told then whose it is. A disk the Office
# System does not take for any other reason is left out the same way. The files in the software folder are
# never written; the disks as the Lisa marked them are the copies in OUT/disks.
#
# Each disk is one run of the Lisa from a copy of the ProFile, and a second in which the copy is opened from
# the ProFile's window (lisasoft.py says how); the copy is kept only if the tool is on the ProFile after the
# first and was not seen to fail in the second: a tool the Office System will not open, or one that brings
# the Lisa down, is LEFT OUT like a disk that could not be copied.
#
# 16 December 2026: the owner, watching a build copy ten disks: "does it need to do a run for each one?" It
# did not. The disks no Lisa has copied from yet now all go in one start of the Lisa, one after the other as a
# person would put them in, and the copies are then opened each from a copy of that ProFile, several Lisas at
# once (LISA_JOBS of them, the Mac's cores up to four by default). A copy that does not open is left out, and
# the others are copied again in one more start without it. What that cannot settle (the start stopped, a tool
# not there afterwards, a disk another Lisa has copied from) goes on to the run for each disk as before;
# --one-by-one takes that way for every disk. --no-open-check (the owner's choice the same day) copies without
# opening: one start for all, and a copy that does not open is found on the Lisa itself.
# Nothing of Apple's or anyone else's is in this repository, and nothing made here may be passed on.
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
roms= profile= pm= desktop= software= out= speed=16 cpu=68000 ram=2 years=real list= stage= onebyone= noopen=
while [ $# -gt 0 ]; do
    case "$1" in
    --list) list=$2; shift 2 ;;
    --stage) stage=$2; shift 2 ;;
    --roms) roms=$2; shift 2 ;;
    --profile) profile=$2; shift 2 ;;
    --pm) pm=$2; shift 2 ;;
    --desktop) desktop=$2; shift 2 ;;
    --software) software=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    --speed) speed=$2; shift 2 ;;
    --one-by-one) onebyone=1; shift ;;
    --no-open-check) noopen=1; shift ;;
    --cpu) cpu=$2; shift 2 ;;
    --ram) ram=$2; shift 2 ;;
    --years) years=$2; shift 2 ;;
    *) echo "lisa-software: unknown argument $1" >&2; exit 2 ;;
    esac
done
py="python3 -I"
t=$top/tools/lisa
look() {    # look DIR STAGE: what the disks in DIR are (STAGE: where those are copied that cannot be named)
    case "$2" in
    *" "*) echo "lisa-software: $2 has a space in its path, which the scripts cannot take" >&2; return 2 ;;
    esac
    found=$($py "$t/lisasoft.py" gather "$1" "$2") || return 1
    # shellcheck disable=SC2086 # gather's names have no spaces
    [ -z "$found" ] || $py "$t/lisasoft.py" look $found
}
if [ -n "$list" ]; then
    if [ -n "$stage" ]; then
        look "$list" "$stage"
        exit 0
    fi
    stage=$(mktemp -d "${TMPDIR:-/tmp}/lisa-software.XXXXXX")
    status=0
    look "$list" "$stage" || status=$?
    find "$stage" -type f -exec rm -f {} +
    rmdir "$stage"
    exit $status
fi
if [ -z "$roms" ] || [ -z "$profile" ] || [ -z "$pm" ] || [ -z "$desktop" ] || [ -z "$software" ] ||
        [ -z "$out" ]; then
    sed -n '/^#   tools\/lisa\/lisa-software.sh/,/^#   tools\/lisa\/lisa-software.sh --list/p' "$0" |
        sed 's/^# *//' >&2
    exit 2
fi
for f in "$profile" "$pm" "$desktop"; do
    if [ ! -f "$f" ]; then
        echo "lisa-software: $f is not there" >&2
        exit 2
    fi
done
if [ ! -d "$software" ]; then
    echo "lisa-software: --software $software is not a folder" >&2
    exit 2
fi
runopts="--years $years"
case "$cpu" in
68000) ;;
68020|68030) runopts="$runopts --cpu $cpu --cpu-compat=loader" ;;
*) echo "lisa-software: --cpu is 68000, 68020 or 68030" >&2; exit 2 ;;
esac
case "$ram" in
2) ;;
""|*[!0-9]*) echo "lisa-software: --ram is a number of MB, as the kernel on the ProFile was built for" >&2; exit 2 ;;
*) runopts="$runopts --ram $ram" ;;     # lisarun says what it takes
esac
rom() {
    found=$(ls "$roms" 2> /dev/null | grep -i -E "$1" | sort | tail -1)
    [ -n "$found" ] && echo "$roms/$found"
}
hi=$(rom '341-?0175') || true
lo=$(rom '341-?0176') || true
io=$(rom '341-?0290') || true
prom=$(rom '342-?0172') || true
if [ -z "$hi" ] || [ -z "$lo" ] || [ -z "$io" ] || [ -z "$prom" ]; then
    echo "lisa-software: the ROMs 341-0175, 341-0176, 341-0290 and 342-0172 are needed in $roms" >&2
    exit 2
fi
lisarun=$top/build/lisa/lisarun
sh "$t/build.sh" --if-old "$top/build/lisa" > /dev/null
mkdir -p "$out/disks"
out=$(cd "$out" && pwd)
case "$out" in
*" "*) echo "lisa-software: --out $out has a space in its path, which the scripts cannot take" >&2; exit 2 ;;
esac
for f in software-profile.dc42 software-pm.bin software.txt plan.txt batch.txt again.txt there.txt done.txt; do
    rm -f "$out/$f"
done
look "$software" "$out/in" > "$out/plan.txt"
if ! grep -q '^tool' "$out/plan.txt"; then
    echo "lisa-software: no application's disk for the Office System in $software" >&2
    exit 3
fi
cp "$profile" "$out/work.dc42"
cp "$pm" "$out/work-pm.bin"
cp "$desktop" "$out/installed-desktop.pbm"
tab=$(printf '\t')
copied=0 left=0 aside=0
ours=
# the number the Office System wrote into the ProFile's copy of a tool whose disk no Lisa had copied from:
# this Lisa's
learn() {
    if [ "$tie" = 0 ] && [ -z "$ours" ]; then
        ours=$($py "$t/lisasoft.py" tied "$out/work.dc42" "$number")
        case "$ours" in
        -|0|"") ours= ;;
        esac
    fi
}

# ---- all the fresh disks in one start of the Lisa (16 December 2026; the backstory at the top)
: > "$out/done.txt"
copyall() {     # copyall LIST: one start copying LIST's disks onto a copy of work.dc42, left in $out/batch
    list=$1 dir=$out/batch
    mkdir -p "$dir"
    for f in try.dc42 try-pm.bin install.lsc run.log last.pbm; do
        rm -f "${dir:?}/$f"
    done
    cp "$out/work.dc42" "$dir/try.dc42"
    cp "$out/work-pm.bin" "$dir/try-pm.bin"
    set --
    while IFS="$tab" read -r i number name disk more tie; do
        mkdir -p "$out/t$number"
        rm -f "${out:?}/t$number/copied.pbm"
        export "DISK_$i=$disk" "KEPT_$i=$out/disks/$(basename "$disk")" "OUT_$i=$out/t$number"
        [ "$more" = - ] || export "MORE_$i=$more"
        set -- "$@" "$disk" "$more"
    done < "$list"
    $py "$t/lisasoft.py" batch "$dir/try.dc42" "$@" > "$dir/install.lsc" 2> "$dir/run.log" || return 1
    # shellcheck disable=SC2086 # $runopts holds options
    OUT="$dir" DESKTOP="$out/installed-desktop.pbm" "$lisarun" --hi "$hi" --lo "$lo" --io "$io" --prom "$prom" \
        --profile "$dir/try.dc42" --pm "$dir/try-pm.bin" --date now --speed "$speed" $runopts \
        --script "$dir/install.lsc" --screen "$dir/last.pbm" > "$dir/run.log" 2>&1
}
openone() {     # openone NUMBER DISK: the copy opened from a copy of $out/batch's ProFile; the verdict to a file
    odir=$out/t$1
    for f in verdict opened.pbm open-last.pbm; do
        rm -f "${odir:?}/$f"
    done
    cp "$out/batch/try.dc42" "$odir/open.dc42"
    cp "$out/batch/try-pm.bin" "$odir/open-pm.bin"
    verdict=unchecked
    # shellcheck disable=SC2086 # $runopts holds options
    if $py "$t/lisasoft.py" try "$odir/open.dc42" "$2" > "$odir/open.lsc" 2> "$odir/open.log" &&
        OUT="$odir" DESKTOP="$out/installed-desktop.pbm" "$lisarun" --hi "$hi" --lo "$lo" --io "$io" \
            --prom "$prom" --profile "$odir/open.dc42" --pm "$odir/open-pm.bin" --date now --speed "$speed" \
            $runopts --script "$odir/open.lsc" --screen "$odir/open-last.pbm" > "$odir/open.log" 2>&1; then
        verdict=$($py "$t/lisasoft.py" opened "$out/installed-desktop.pbm" "$odir/opened.pbm") || verdict=unchecked
    fi
    rm -f "${odir:?}/open.dc42" "${odir:?}/open-pm.bin"
    echo "$verdict" > "$odir/verdict"
}
batchwhy() {
    why=$(grep -e '^lisarun: script' -e '^lisasoft:' "$out/batch/run.log" | tail -1 | sed 's/^lisa[a-z]*: //')
    echo "${why:-no reason found}"
}
n=0
if [ -z "$onebyone" ]; then
    free=$($py "$t/lisasoft.py" free "$out/work.dc42")
    used=0
    : > "$out/batch.txt"
    while IFS="$tab" read -r kind a b c d e tie; do
        [ "$kind" = tool ] || continue
        number=$a pages=$b name=$c disk=$d more=$e
        case "$tie" in -|0|"") ;; *) continue ;; esac
        ! cut -f 2 "$out/batch.txt" | grep -qx "$number" || continue
        ! $py "$t/lisasoft.py" has "$out/work.dc42" "$number" || continue
        [ $((used + pages + 300)) -le "$free" ] || continue
        # shellcheck disable=SC2046 # the second disk's name, or nothing
        $py "$t/lisasoft.py" script "$out/work.dc42" "$disk" $([ "$more" = - ] || echo "$more") > /dev/null 2>&1 ||
            continue
        used=$((used + pages)) n=$((n + 1))
        printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$n" "$number" "$name" "$disk" "$more" "$tie" >> "$out/batch.txt"
    done < "$out/plan.txt"
fi
if [ "$n" -ge 2 ]; then
    echo "lisa-software: $n applications in one start of the Lisa: $(cut -f 3 "$out/batch.txt" | tr '\n' ',' |
        sed 's/,$//; s/,/, /g')"
    if copyall "$out/batch.txt"; then
        jobs=${LISA_JOBS:-$(getconf _NPROCESSORS_ONLN 2> /dev/null || echo 1)}
        case "$jobs" in ""|*[!0-9]*|0) jobs=1 ;; esac
        [ -n "${LISA_JOBS:-}" ] || [ "$jobs" -le 4 ] || jobs=4
        : > "$out/there.txt"
        while IFS="$tab" read -r i number name disk more tie; do
            if $py "$t/lisasoft.py" has "$out/batch/try.dc42" "$number"; then
                printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$i" "$number" "$name" "$disk" "$more" "$tie" >> "$out/there.txt"
            else
                echo "lisa-software: $name was not on the ProFile after that start: it is tried on its own below"
            fi
        done < "$out/batch.txt"
        if [ -z "$noopen" ]; then
            echo "lisa-software: each copy opened from the ProFile's window, $jobs at a time"
            k=0
            while IFS="$tab" read -r i number name disk more tie; do
                openone "$number" "$disk" < /dev/null &
                k=$((k + 1))
                if [ "$k" -ge "$jobs" ]; then
                    wait
                    k=0
                fi
            done < "$out/there.txt"
            wait
        else
            while IFS="$tab" read -r i number name disk more tie; do
                echo skipped > "$out/t$number/verdict"
            done < "$out/there.txt"
        fi
        # a copy that did not open is left out, and the rest copied once more without it
        : > "$out/again.txt"
        m=0
        while IFS="$tab" read -r i number name disk more tie; do
            verdict=$(cat "$out/t$number/verdict" 2> /dev/null || echo unchecked)
            if [ "$verdict" = refused ] || [ "$verdict" = down ]; then
                if [ "$verdict" = refused ]; then
                    why="the Office System copied it and then would not open it"
                else
                    why="it was copied, and opening it brought the Lisa down"
                fi
                echo "lisa-software: $name IS LEFT OUT: $why (the screen: $out/t$number/opened.pbm). The rest goes on."
                printf 'left\t%s\t%s\n' "$(basename "$disk")" "$name: $why" >> "$out/software.txt"
                echo "$number" >> "$out/done.txt"
                left=$((left + 1))
            else
                m=$((m + 1))
                printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$m" "$number" "$name" "$disk" "$more" "$tie" >> "$out/again.txt"
            fi
        done < "$out/there.txt"
        good=1
        if [ "$m" -gt 0 ] && [ "$m" != "$(wc -l < "$out/there.txt" | tr -d ' ')" ]; then
            echo "lisa-software: the $m others copied again in one start, without what was left out"
            if copyall "$out/again.txt"; then
                while IFS="$tab" read -r i number name disk more tie; do
                    $py "$t/lisasoft.py" has "$out/batch/try.dc42" "$number" || good=0
                done < "$out/again.txt"
            else
                good=0
            fi
            [ "$good" = 1 ] ||
                echo "lisa-software: that start did not copy them all ($(batchwhy)): each is tried on its own below"
        fi
        if [ "$good" = 1 ] && [ "$m" -gt 0 ]; then
            mv "$out/batch/try.dc42" "$out/work.dc42"
            mv "$out/batch/try-pm.bin" "$out/work-pm.bin"
            while IFS="$tab" read -r i number name disk more tie; do
                verdict=$(cat "$out/t$number/verdict" 2> /dev/null || echo unchecked)
                if [ "$verdict" = opened ]; then
                    echo "lisa-software: $name, from $(basename "$disk"): copied, and it opens"
                    printf 'copied\t%s\t%s\n' "$number" "$name" >> "$out/software.txt"
                elif [ "$verdict" = skipped ]; then
                    echo "lisa-software: $name, from $(basename "$disk"): copied (not opened: --no-open-check)"
                    printf 'copied\t%s\t%s\t%s\n' "$number" "$name" "not tried: --no-open-check" \
                        >> "$out/software.txt"
                else
                    why=$(grep -e '^lisarun: script' -e '^lisasoft:' "$out/t$number/open.log" 2> /dev/null |
                        tail -1 | sed 's/^lisa[a-z]*: //')
                    echo "lisa-software: $name is copied, but whether it opens could not be tried (${why:-no reason found})"
                    printf 'copied\t%s\t%s\t%s\n' "$number" "$name" "not tried: ${why:-no reason found}" \
                        >> "$out/software.txt"
                fi
                echo "$number" >> "$out/done.txt"
                copied=$((copied + 1))
                learn
            done < "$out/again.txt"
        fi
    else
        echo "lisa-software: the start for all of them stopped ($(batchwhy)): each is copied on its own instead"
    fi
fi

while IFS="$tab" read -r kind a b c d e tie; do
    if [ "$kind" = aside ]; then      # one of a collection's many disks that are no application's to copy
        printf 'aside\t%s\t%s\n' "$(basename "$b")" "$a" >> "$out/software.txt"
        aside=$((aside + 1))
        continue
    fi
    if [ "$kind" = left ]; then
        echo "lisa-software: $(basename "$b") is left out: $a"
        printf 'left\t%s\t%s\n' "$(basename "$b")" "$a" >> "$out/software.txt"
        continue
    fi
    number=$a pages=$b name=$c disk=$d more=$e
    if grep -qx "$number" "$out/done.txt"; then
        continue        # done in the one start above, copied or left out
    fi
    if $py "$t/lisasoft.py" has "$out/work.dc42" "$number"; then
        echo "lisa-software: $name is on the ProFile already"
        printf 'there\t%s\t%s\n' "$number" "$name" >> "$out/software.txt"
        learn
        continue
    fi
    case "$tie" in
    -|0|"") ;;
    *)
        if [ -n "$ours" ] && [ "$tie" != "$ours" ]; then
            echo "lisa-software: $name IS LEFT OUT: its disk, $(basename "$disk"), is a protected one that"
            echo "  another Lisa has copied from (the Lisa numbered $tie; this one is $ours). The Office System"
            echo "  would copy it and the copy would refuse to open: not licensed for use on this Lisa. Nothing"
            echo "  here changes that, and what to do about it is yours to decide. The rest goes on."
            printf 'left\t%s\t%s\n' "$(basename "$disk")" \
                "$name is protected and its disk is tied to another Lisa (number $tie; this one is $ours)" \
                >> "$out/software.txt"
            left=$((left + 1))
            continue
        fi
        if [ -z "$ours" ]; then
            echo "lisa-software: $name: its disk is a protected one a Lisa has copied from (number $tie), and"
            echo "  no fresh protected disk has shown this Lisa's number yet: it is copied, and will open only"
            echo "  if that Lisa is this one."
        fi
        ;;
    esac
    free=$($py "$t/lisasoft.py" free "$out/work.dc42")
    if [ $((pages + 300)) -gt "$free" ]; then
        echo "lisa-software: $name is left out: it needs about $pages pages and the ProFile has $free free"
        printf 'left\t%s\t%s\n' "$(basename "$disk")" "no room for $name ($pages pages; $free free)" \
            >> "$out/software.txt"
        left=$((left + 1))
        continue
    fi
    dir=$out/t$number
    mkdir -p "$dir"
    for f in try.dc42 try-pm.bin install.lsc run.log last.pbm copied.pbm open.lsc open.log opened.pbm open-last.pbm; do
        rm -f "$dir/$f"
    done
    cp "$out/work.dc42" "$dir/try.dc42"
    cp "$out/work-pm.bin" "$dir/try-pm.bin"
    if [ "$more" = - ]; then
        more=
        echo "lisa-software: $name, from $(basename "$disk")"
    else
        echo "lisa-software: $name, from $(basename "$disk") and $(basename "$more")"
    fi
    ok=1
    # shellcheck disable=SC2086 # $more is one file name without spaces, or nothing
    $py "$t/lisasoft.py" script "$dir/try.dc42" "$disk" $more > "$dir/install.lsc" 2> "$dir/run.log" || ok=0
    # shellcheck disable=SC2086 # $runopts holds options
    [ "$ok" = 0 ] || OUT="$dir" DESKTOP="$out/installed-desktop.pbm" DISK="$disk" MORE="$more" \
        KEPT="$out/disks/$(basename "$disk")" "$lisarun" --hi "$hi" --lo "$lo" --io "$io" --prom "$prom" \
        --profile "$dir/try.dc42" --pm "$dir/try-pm.bin" --date now --speed "$speed" $runopts \
        --script "$dir/install.lsc" --screen "$dir/last.pbm" > "$dir/run.log" 2>&1 || ok=0
    verdict=
    if [ "$ok" = 1 ] && $py "$t/lisasoft.py" has "$dir/try.dc42" "$number"; then
        # the copy tried on a copy of its own: the ProFile's window opened and the tool opened from it
        cp "$dir/try.dc42" "$dir/open.dc42"
        cp "$dir/try-pm.bin" "$dir/open-pm.bin"
        verdict=unchecked
        [ -z "$noopen" ] || verdict=skipped
        # shellcheck disable=SC2086 # $runopts holds options
        if [ -z "$noopen" ] && $py "$t/lisasoft.py" try "$dir/open.dc42" "$disk" > "$dir/open.lsc" 2> "$dir/open.log" &&
            OUT="$dir" DESKTOP="$out/installed-desktop.pbm" "$lisarun" --hi "$hi" --lo "$lo" --io "$io" \
                --prom "$prom" --profile "$dir/open.dc42" --pm "$dir/open-pm.bin" --date now --speed "$speed" \
                $runopts --script "$dir/open.lsc" --screen "$dir/open-last.pbm" > "$dir/open.log" 2>&1; then
            verdict=$($py "$t/lisasoft.py" opened "$out/installed-desktop.pbm" "$dir/opened.pbm") ||
                verdict=unchecked
        fi
        rm -f "$dir/open.dc42" "$dir/open-pm.bin"
    fi
    # local patch: tools whose number is in LISASOFT_KEEP are kept whatever the check made of their screen
    case " ${LISASOFT_KEEP:-} " in *" $number "*) [ "$verdict" = down ] && verdict=opened ;; esac
    if [ "$verdict" = refused ] || [ "$verdict" = down ]; then
        if [ "$verdict" = refused ]; then
            why="the Office System copied it and then would not open it"
            echo "lisa-software: $name IS LEFT OUT: $why (the screen:"
            echo "  $dir/opened.pbm). A protected tool whose disk another Lisa has copied from says there"
            echo "  that it is not licensed for use on this Lisa. Nothing here changes that, and what to do"
            echo "  about it is yours to decide. The rest goes on."
        else
            why="it was copied, and opening it brought the Lisa down"
            echo "lisa-software: $name IS LEFT OUT: $why (the screen:"
            echo "  $dir/opened.pbm; the log: $dir/open.log). The rest goes on."
        fi
        printf 'left\t%s\t%s\n' "$(basename "$disk")" "$name: $why" >> "$out/software.txt"
        rm -f "$dir/try.dc42" "$dir/try-pm.bin"
        left=$((left + 1))
    elif [ -n "$verdict" ]; then
        mv "$dir/try.dc42" "$out/work.dc42"
        mv "$dir/try-pm.bin" "$out/work-pm.bin"
        if [ "$verdict" = opened ]; then
            printf 'copied\t%s\t%s\n' "$number" "$name" >> "$out/software.txt"
        elif [ "$verdict" = skipped ]; then
            printf 'copied\t%s\t%s\t%s\n' "$number" "$name" "not tried: --no-open-check" >> "$out/software.txt"
        else
            why=$(grep -e '^lisarun: script' -e '^lisasoft:' "$dir/open.log" | tail -1 | sed 's/^lisa[a-z]*: //')
            echo "lisa-software: $name is copied, but whether it opens could not be tried (${why:-no reason found})"
            printf 'copied\t%s\t%s\t%s\n' "$number" "$name" "not tried: ${why:-no reason found}" \
                >> "$out/software.txt"
        fi
        copied=$((copied + 1))
        learn
    else
        why=$(grep -e '^lisarun: script' -e '^lisasoft:' "$dir/run.log" | tail -1 | sed 's/^lisa[a-z]*: //')
        [ -n "$why" ] || why="the tool was not on the ProFile afterwards"
        if grep -q '^lisasoft:' "$dir/run.log"; then
            echo "lisa-software: $name WAS NOT COPIED and is left out: no way to copy it was found for"
            echo "  $(basename "$disk") ($why). The rest goes on."
        else
            echo "lisa-software: $name WAS NOT COPIED and is left out: the Office System did not take it from"
            echo "  $(basename "$disk") ($why)."
            echo "  The screen it stopped on is $dir/last.pbm, the log $dir/run.log. The rest goes on."
        fi
        printf 'left\t%s\t%s\n' "$(basename "$disk")" "$name was not copied: $why" >> "$out/software.txt"
        rm -f "$dir/try.dc42" "$dir/try-pm.bin"
        left=$((left + 1))
    fi
done < "$out/plan.txt"
mv "$out/work.dc42" "$out/software-profile.dc42"
mv "$out/work-pm.bin" "$out/software-pm.bin"
names=$(grep -e '^copied' -e '^there' "$out/software.txt" | cut -f 3 | tr '\n' ',' | sed 's/,$//; s/,/, /g')
echo "lisa-software: $copied copied, $left left out; on the ProFile now: ${names:-none}"
[ "$aside" = 0 ] || echo "  $aside more disks in the folder were not for copying: other copies of the same tools, disks the Lisa
  starts from, and disks that are not the Office System's. Each is named, with the reason, in $out/software.txt."
echo "  ($($py "$t/lisasoft.py" free "$out/software-profile.dc42") pages of 512 bytes are free on it)"
