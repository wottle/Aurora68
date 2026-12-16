#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# tools/lisa/fujinet-check.sh - the FujiNet on Serial B from end to end, on a PC: lisarun --fujinet with
# Riptide's card as a process (--card) on a network of its own (--net), the Office System on the 1024x768 ProFile
# with LisaFuji and Lisa Store installed. Two runs: LisaFuji opened from the disk's window and its tests 1 to 3
# (key A), and Lisa Store opened and left to load its catalog. Their screens are compared with reference crops
# (tools/lisa/fujinet-check/, by tools/lisa/fujinet-screen.py): LisaFuji's three lines say PASS; Lisa Store's
# list is not empty and its status line counts programs ("Looking for the FujiNet...", "The catalog could not be
# fetched." and "The FujiNet did not answer." are not that).
#
# Backstory (15 December 2026): the owner asked that Lisa Store and LisaFuji work on the Aurora68 Lisa with no
# board on Serial B. The card's own tests (Riptide's tests/lisa/fuji_run.sh) drive its FujiNet through the block
# alone; this is the Lisa's side of it, through the board, Lisa OS's serial driver and the programs themselves.
#
# The network is a TAP of the PC's own (lisanet.py, which joins it to lisarun's frame files and answers the card's
# DHCP; 198.18.84.0/24, a range kept for tests, as Riptide's tests use) with fujinet-peer.py as its name server.
# Live (the default when the PC reaches https://lisa-feed.wottle.com and has iptables): the PC routes the TAP's
# range out (masquerade) and passes names on, and the card is Riptide's production build, so Lisa Store reads the
# live feed with the card's own trust anchors. Local (--local, or by itself when the internet or iptables is not
# there): the feed's name is the PC's address and fujinet-peer.py serves a copy of the feed (three programs of it)
# over HTTPS with a test certificate; the card is then a build of its own (build/lisa-fujicheck) that trusts only
# the test's CA and has FUJI_ALLOW_LOCAL. The production card never has it.
#
#   tools/lisa/fujinet-check.sh [--local] [OUT]      exit 0 passed, 1 failed, 77 skipped (needs Linux, root,
#                                                    /dev/net/tun and python3; openssl for --local)
#
#   OUT          where the screens and logs go (build/lisa/fujinet-check)
#   RIPTIDE=     Riptide's tree (../riptide beside this one)
#   LISA_OUT=    the folder with lisa-profile.dc42 and lisa-pm.bin ($HOME/Documents/aurora68-work/lisa-home/out);
#                both are copied, never written
#   LISA_ROMS=   the folder with the ROMs ($LISA_OUT/../roms): 341-0175-H, 341-0176-H, 341-0290-B, 342-0172
#   LISARUN=     lisarun (build/lisa/lisarun, built by tools/lisa/build.sh)
#   SERIALB=     fast or wire (the default): lisarun's --serialb, the pace of Serial B's bytes to the Lisa
#                (16 December 2026, lisa.serialb=fast)
#
# The places clicked are those of that ProFile's desktop at 1024x768: the disk's icon, its window made as large as
# the screen, LisaFuji's and Lisa Store's icons in it.
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
mode=auto
[ "$1" = "--local" ] && { mode=local; shift; }
out=${1:-$top/build/lisa/fujinet-check}
riptide=${RIPTIDE:-$top/../riptide}
lisa_out=${LISA_OUT:-$HOME/Documents/aurora68-work/lisa-home/out}
roms=${LISA_ROMS:-$lisa_out/../roms}
lisarun=${LISARUN:-$top/build/lisa/lisarun}
serialb=${SERIALB:-wire}
case $serialb in fast|wire) ;; *) echo "fujinet-check.sh: SERIALB= is fast or wire"; exit 1 ;; esac
refs=$here/fujinet-check
screen="python3 -I $here/fujinet-screen.py"
tap=fjchk$$
tap=$(printf %s "$tap" | cut -c1-15)
net=198.18.84
work=${TMPDIR:-/tmp}/fujinet-check.$$

for t in python3 ip; do
    command -v $t > /dev/null || { echo "fujinet-check.sh: SKIPPED: no $t"; exit 77; }
done
[ -e /dev/net/tun ] || { echo "fujinet-check.sh: SKIPPED: no /dev/net/tun"; exit 77; }
[ -x "$lisarun" ] || { echo "fujinet-check.sh: $lisarun is not built (tools/lisa/build.sh)"; exit 1; }
for f in "$lisa_out/lisa-profile.dc42" "$lisa_out/lisa-pm.bin"; do
    [ -f "$f" ] || { echo "fujinet-check.sh: no $f (LISA_OUT=)"; exit 1; }
done
rom() {
    for f in "$roms"/$1*; do
        [ -f "$f" ] && { echo "$f"; return; }
    done
    echo "fujinet-check.sh: no ROM $1 in $roms (LISA_ROMS=)" >&2
    exit 1
}
hi=$(rom 341-0175) && lo=$(rom 341-0176) && io=$(rom 341-0290) && prom=$(rom 342-0172) || exit 1

if [ $mode = auto ]; then
    if command -v iptables > /dev/null && python3 -I -c "import socket; socket.create_connection(('lisa-feed.wottle.com', 443), 5)" \
            2> /dev/null; then
        mode=live
    else
        mode=local
        echo "fujinet-check.sh: the internet (or iptables) is not here: the feed is a local copy"
    fi
fi
rm -rf "$out"
mkdir -p "$out" "$work"
finish() {
    [ -n "$peer" ] && kill "$peer" 2> /dev/null
    [ -n "$bridge" ] && kill "$bridge" 2> /dev/null && wait "$bridge" 2> /dev/null
    [ -n "$routed" ] && iptables -t nat -D POSTROUTING -s $net.0/24 ! -d $net.0/24 -j MASQUERADE
    [ -n "$forward" ] && echo "$forward" > /proc/sys/net/ipv4/ip_forward     # as it was before the run
    rm -rf "$work"
}
trap 'finish' EXIT
trap 'exit 1' INT TERM

# ---- the card ----
if [ $mode = live ]; then
    make -s -C "$riptide" -f Makefile.lisa host > "$out/card-make.log" 2>&1 ||
        { echo "fujinet-check.sh: FAILED: the card's build"; tail -n 20 "$out/card-make.log"; exit 1; }
    card=$riptide/build/lisa/riptide-lisacard
else
    command -v openssl > /dev/null || { echo "fujinet-check.sh: SKIPPED: no openssl (for the local feed)"; exit 77; }
    # a test CA and a leaf for the feed's name, signed by it (twenty years from today)
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout "$work/ca.key" -out "$work/ca.pem" \
        -subj "/CN=Aurora68 FujiNet check CA" -days 7300 2> /dev/null &&
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout "$work/leaf.key" \
        -out "$work/leaf.csr" -subj "/CN=lisa-feed.wottle.com" 2> /dev/null &&
    printf 'basicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:lisa-feed.wottle.com\n' \
        > "$work/leaf.ext" &&
    openssl x509 -req -in "$work/leaf.csr" -CA "$work/ca.pem" -CAkey "$work/ca.key" -CAcreateserial -days 7300 \
        -extfile "$work/leaf.ext" -out "$work/leaf.pem" 2> /dev/null ||
        { echo "fujinet-check.sh: FAILED: the test's certificates"; exit 1; }
    make -s -C "$riptide" -f Makefile.lisa host BUILD=build/lisa-fujicheck CA_BUNDLE="$work/ca.pem" \
        CARD_DEFS=-DFUJI_ALLOW_LOCAL > "$out/card-make.log" 2>&1 ||
        { echo "fujinet-check.sh: FAILED: the card's build"; tail -n 20 "$out/card-make.log"; exit 1; }
    card=$riptide/build/lisa-fujicheck/riptide-lisacard
    # a copy of three programs of the feed (https://lisa-feed.wottle.com/lisa/catalog.txt, 15 December 2026)
    mkdir -p "$work/feed/lisa"
    cat > "$work/feed/lisa/catalog.txt" << 'EOF'
LISACAT 1
3
1000-miles|1000 Miles|Games|dc42|410|A road-race card game against the computer, first to a thousand
lisafuji|LisaFuji|Network|dc42|410|News, Wikipedia, the ISS, weather and network clock via FujiNet
lisafilemover|LisaFileMover|Utilities|dc42|410|List, copy, rename and delete files between volumes a
EOF
fi

# ---- the network ----
python3 -I "$here/lisanet.py" "$work/net" --tap "$tap" --address $net.1 --dhcp --checksums > "$out/lisanet.log" 2>&1 &
bridge=$!
n=0
until grep -q "is $net.1" "$out/lisanet.log" 2> /dev/null; do
    n=$((n + 1))
    if [ $n -gt 50 ] || ! kill -0 $bridge 2> /dev/null; then
        bridge=
        echo "fujinet-check.sh: SKIPPED: no TAP interface could be made"; cat "$out/lisanet.log"; exit 77
    fi
    sleep 0.1
done
if [ $mode = live ]; then
    iptables -t nat -A POSTROUTING -s $net.0/24 ! -d $net.0/24 -j MASQUERADE ||
        { echo "fujinet-check.sh: FAILED: the TAP's range cannot be routed out"; exit 1; }
    routed=1
    old_forward=$(cat /proc/sys/net/ipv4/ip_forward)
    if [ "$old_forward" != 1 ]; then
        forward=$old_forward
        echo 1 > /proc/sys/net/ipv4/ip_forward
    fi
    python3 -I "$here/fujinet-peer.py" live $net.1 "$out/peer.log" 2> "$out/peer.err" &
else
    python3 -I "$here/fujinet-peer.py" local $net.1 "$out/peer.log" "$work/leaf.pem" "$work/leaf.key" "$work/feed" \
        2> "$out/peer.err" &
fi
peer=$!
n=0
until grep -q ready "$out/peer.log" 2> /dev/null; do
    n=$((n + 1))
    [ $n -gt 50 ] && { echo "fujinet-check.sh: FAILED: the name server did not start"; cat "$out/peer.err"; exit 1; }
    sleep 0.1
done

# ---- the Lisa ----
# the disk's window opened from its icon (a click and File/Print's Open: a scripted double click is not taken)
# and made as large as the screen, then a program in it opened the same way
cat > "$work/open.lsc" << 'EOF'
busy 300
wait 60
idle 4 300
click 660 345
wait 1
menu 100 8 110 83
wait 5
idle 4 300
still 2 60
drag 628 283 1015 755
wait 3
idle 3 120
EOF
{ cat "$work/open.lsc"; cat << 'EOF'; } > "$work/lisafuji.lsc"
click 548 190
wait 1
menu 100 8 110 83
wait 8
idle 4 300
move 1000 700
type A
wait 60
shot ${OUT}/lisafuji.pbm
end
EOF
{ cat "$work/open.lsc"; cat << 'EOF'; } > "$work/lisastore.lsc"
click 430 275
wait 1
menu 100 8 110 83
wait 8
idle 4 300
move 1000 700
wait 90
shot ${OUT}/lisastore.pbm
end
EOF
run() {     # NAME: the script NAME.lsc on a fresh copy of the ProFile
    cp "$lisa_out/lisa-profile.dc42" "$work/profile.dc42" && cp "$lisa_out/lisa-pm.bin" "$work/pm.bin" || exit 1
    OUT=$out "$lisarun" --hi "$hi" --lo "$lo" --io "$io" --prom "$prom" --profile "$work/profile.dc42" \
        --pm "$work/pm.bin" --date now --speed 4 --ram 128 --years real --desktop 1024x768 \
        --card "$card -v" --net "$work/net" --serialb $serialb --script "$work/$1.lsc" --screen "$out/$1-last.pbm" \
        > "$out/$1.log" 2>&1
    r=$?
    grep "^lisarun: Serial B's FujiNet\|script" "$out/$1.log" | sed "s/^/  $1: /"
    [ -f "$out/$1.pbm" ] && $screen png "$out/$1.pbm" "$out/$1.png" > /dev/null
    return $r
}
failed=0
check() {   # WHAT COMMAND...: one assertion
    what=$1
    shift
    if "$@" > "$work/said" 2>&1; then
        echo "  ok: $what"
    else
        echo "  FAILED: $what ($(tr '\n' ' ' < "$work/said"))"
        failed=1
    fi
}
echo "fujinet-check.sh: $mode, Serial B $serialb; the card is $card"
run lisafuji || { echo "  FAILED: the LisaFuji run (its log: $out/lisafuji.log)"; failed=1; }
if [ -f "$out/lisafuji.pbm" ]; then
    check "LisaFuji: 1. FujiNet ready: PASS" $screen find "$out/lisafuji.pbm" "$refs/fuji-test1.pbm" 10 85 220 30
    check "LisaFuji: 2. Adapter and WiFi: PASS" $screen find "$out/lisafuji.pbm" "$refs/fuji-test2.pbm" 10 101 240 30
    check "LisaFuji: 3. Network clock: PASS" $screen find "$out/lisafuji.pbm" "$refs/fuji-test3.pbm" 10 165 220 30
fi
run lisastore || { echo "  FAILED: the Lisa Store run (its log: $out/lisastore.log)"; failed=1; }
if [ -f "$out/lisastore.pbm" ]; then
    # the list (its box, inside the frame and left of the scroll bar) has something in it: a line of it is some
    # 150 black pixels, the empty box none
    check "Lisa Store: its list is not empty" sh -c "[ \$($screen ink '$out/lisastore.pbm' 54 61 196 192) -ge 150 ]"
    check "Lisa Store: its status line counts programs" \
        $screen find "$out/lisastore.pbm" "$refs/store-programs.pbm" 54 324 200 18
    grep "^riptide: OPEN\|^riptide: HTTP done\|^riptide: STATUS" "$out/lisastore.log" | head -n 6 | sed 's/^/  card: /'
fi
[ -s "$out/peer.err" ] && { echo "fujinet-check.sh: the name server's errors:"; cat "$out/peer.err"; failed=1; }
echo "  the network: $(grep -c '^name' "$out/peer.log") names asked$(
    [ $mode = local ] && echo ", $(grep -c '^get' "$out/peer.log") requests for the feed's copy")"
echo "  the screens: $out/lisafuji.pbm, $out/lisastore.pbm"
if [ $failed -eq 0 ]; then
    echo "fujinet-check.sh: passed ($mode)"
    exit 0
fi
echo "fujinet-check.sh: FAILED ($mode)"
exit 1
