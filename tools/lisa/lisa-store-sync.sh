#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/lisa-store-sync.sh - brings the owner's Office System 3.2 additions to the Desktop Manager into
# Aurora68's build (tools/lisa/lisa-filer.sh --store, tools/lisa/build-lisa-os.sh --store).
#
# Backstory (15 December 2026). The owner wrote, in LisaEm against Apple's APDM source, a Desktop Manager that
# answers FilerComm's fcDupIcon and fcMakeTool, so that Lisa Store copies a tool from a diskette, or installs or
# updates one from a bundle it has fetched, with no diskette at all. The owner's working copy holds the whole
# changed APDM/DESK (Apple's, which may not be passed on) and new files of the owner's own, which DESK includes
# (APDM-LN*.TEXT.unix.txt). This copies the new files to tools/lisa/apdm and writes the changes to DESK as edit
# rules (tools/lisa/lisarules.py), which hold only the new lines, in tools/lisa/edits/lisastore.edits, and
# their ed script in tools/lisa/patches/lisastore.
#
#   tools/lisa/lisa-store-sync.sh --from DIR --src DIR
#
# --from is the owner's folder with APDM-DESK.TEXT.unix.txt and the APDM-LN*.TEXT.unix.txt files (the
# OfficeSystem32 repository's src); --src is the top of Apple's release (the folder holding APPS).
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
from= src=
while [ $# -gt 0 ]; do
    case "$1" in
    --from) from=$2; shift 2 ;;
    --src) src=$2; shift 2 ;;
    *) echo "lisa-store-sync: unknown argument $1" >&2; exit 2 ;;
    esac
done
if [ -z "$from" ] || [ -z "$src" ]; then
    sed -n '/^#   tools\/lisa\/lisa-store-sync.sh/p' "$0" | sed 's/^# *//' >&2
    exit 2
fi
desk=$(ls "$src/APPS/APDM" 2> /dev/null | grep -i -x 'apdm-desk\.text\.unix\.txt' | head -n 1) || true
if [ -z "$desk" ] || [ ! -f "$from/APDM-DESK.TEXT.unix.txt" ]; then
    echo "lisa-store-sync: need $src/APPS/APDM/APDM-DESK.TEXT.unix.txt and $from/APDM-DESK.TEXT.unix.txt" >&2
    exit 2
fi
new=$(ls "$from" | grep -E '^APDM-LN[A-Z0-9]*\.TEXT\.unix\.txt$' || true)
if [ -z "$new" ]; then
    echo "lisa-store-sync: no APDM-LN*.TEXT.unix.txt in $from" >&2
    exit 2
fi
# Aurora68's rules may hold none of Apple's lines, and the owner's Desk repeats one in two places: lisa-store-norm.py
# turns those into a call of LnDeskActive, which goes at the head of APDM-LNDUP (below)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -I "$top/tools/lisa/lisa-store-norm.py" desk "$from/APDM-DESK.TEXT.unix.txt" "$tmp/APDM-DESK.TEXT.unix.txt" \
    "$src/APPS/APDM/$desk"
python3 -I "$top/tools/lisa/lisarules.py" "$src/APPS/APDM/$desk" "$tmp/APDM-DESK.TEXT.unix.txt" APDM/DESK.TEXT \
    --title "lisastore.edits - the owner's Office System 3.2: the Desktop Manager's calls of tools/lisa/apdm" \
    > "$top/tools/lisa/edits/lisastore.edits.new"
mv "$top/tools/lisa/edits/lisastore.edits.new" "$top/tools/lisa/edits/lisastore.edits"
mkdir -p "$top/tools/lisa/apdm"
rm -f "$top"/tools/lisa/apdm/APDM-*.TEXT.unix.txt
for f in $new; do
    if [ "$f" = APDM-LNDUP.TEXT.unix.txt ]; then
        python3 -I "$top/tools/lisa/lisa-store-norm.py" lndup "$from/$f" "$top/tools/lisa/apdm/$f"
    else
        cp "$from/$f" "$top/tools/lisa/apdm/$f"
    fi
done
# the ed scripts beside the rules (tools/lisa/patches), which the build checks are in step with them
python3 -I "$top/tools/lisa/lisapatch.py" export > /dev/null
echo "lisa-store-sync: $(grep -c -E '^(at|after|before) ' "$top/tools/lisa/edits/lisastore.edits") rules in tools/lisa/edits/lisastore.edits; tools/lisa/apdm:" $new
