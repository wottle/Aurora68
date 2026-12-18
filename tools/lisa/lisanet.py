#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisanet.py - a network for the Lisa's network card on a test bench: joins the pair of frame files that lisarun
# (--net BASE) and the Pi kernel in QEMU (mac.net=BASE) use as their Ethernet to a Linux TAP device, and can hand
# the card an address by DHCP.
#
# Backstory (14 December 2026). The owner asked for TCP/IP on the Lisa from Riptide; the card that runs it
# (emu68/src/lisa/lisacard.h) needs a network to be tried on, and neither lisarun nor QEMU's Pi has one. Both
# write the frames they send to BASE.tx and read the frames they receive from BASE.rx, each frame after its
# length in two bytes (the kernel starts BASE.tx afresh when it opens it, lisarun adds to it: both are followed). This program is the other end: a TAP device of the PC's own, so that the PC answers
# the card's ping and a server on the PC takes its telnet. Linux only (a TAP needs root or CAP_NET_ADMIN);
# no other computer is involved and nothing leaves the PC unless the PC is set to route.
#
#   lisanet.py BASE [--tap NAME] [--address A.B.C.D] [--dhcp] [--checksums]
#
#   BASE        the files BASE.tx and BASE.rx (made if they are not there); start this before the emulator
#   --tap       the TAP's name (lisa0)
#   --address   the PC's address on it, with a /24 around it (10.68.76.1)
#   --dhcp      answer the card's DHCP requests: it gets the next address (10.68.76.2), the PC as its router
#               and name server
#   --checksums  the TCP and UDP checksums of IPv4 frames to the card made afresh (15 December 2026, for
#               tools/lisa/fujinet-check.sh: in a Docker Desktop container, packets routed in from the internet
#               reach the TAP with checksums nobody filled in, and the card rightly drops them)
#
# It runs until it is stopped (Ctrl-C or SIGTERM) and then says how many frames went each way.
import fcntl
import os
import select
import signal
import socket
import struct
import sys

TUNSETIFF = 0x400454ca
IFF_TAP = 0x0002
IFF_NO_PI = 0x1000
SIOCGIFFLAGS = 0x8913
SIOCSIFFLAGS = 0x8914
SIOCSIFADDR = 0x8916
SIOCSIFNETMASK = 0x891c
IFF_UP = 0x1
IFF_RUNNING = 0x40
SERVER_HW = bytes((0x02, 0x4c, 0x49, 0x53, 0x41, 0xfe))    # the DHCP answers' sender, a made-up address


def open_tap(name, address):
    fd = os.open('/dev/net/tun', os.O_RDWR)
    fcntl.ioctl(fd, TUNSETIFF, struct.pack('16sH22x', name.encode(), IFF_TAP | IFF_NO_PI))
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def sockaddr(text):
        return struct.pack('H2x4s8x', socket.AF_INET, socket.inet_aton(text))

    fcntl.ioctl(s, SIOCSIFADDR, struct.pack('16s16s8x', name.encode(), sockaddr(address)))
    fcntl.ioctl(s, SIOCSIFNETMASK, struct.pack('16s16s8x', name.encode(), sockaddr('255.255.255.0')))
    flags = struct.unpack('16sH22x', fcntl.ioctl(s, SIOCGIFFLAGS, struct.pack('16sH22x', name.encode(), 0)))[1]
    fcntl.ioctl(s, SIOCSIFFLAGS, struct.pack('16sH22x', name.encode(), flags | IFF_UP | IFF_RUNNING))
    s.close()
    return fd


def checksum(data):
    if len(data) % 2:
        data += b'\0'
    total = sum(struct.unpack('>%dH' % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return ~total & 0xffff


def fill_checksums(frame):
    """an IPv4 TCP or UDP frame with its checksum made afresh; any other frame as it is"""
    if len(frame) < 34 or frame[12:14] != b'\x08\x00' or frame[14] >> 4 != 4 or frame[23] not in (6, 17):
        return frame
    ihl = (frame[14] & 15) * 4
    total = struct.unpack('>H', frame[16:18])[0]
    if struct.unpack('>H', frame[20:22])[0] & 0x3fff or total > len(frame) - 14 or total < ihl + 8:
        return frame                                    # a fragment: its checksum covers the whole datagram
    proto = frame[23]
    seg = bytearray(frame[14 + ihl:14 + total])
    at = 16 if proto == 6 else 6
    if len(seg) < at + 2 or (proto == 17 and seg[6:8] == b'\0\0'):
        return frame                                    # too short, or UDP without a checksum
    seg[at:at + 2] = b'\0\0'
    pseudo = frame[26:34] + struct.pack('>BBH', 0, proto, len(seg))
    sum_ = checksum(pseudo + bytes(seg))
    seg[at:at + 2] = struct.pack('>H', sum_ if sum_ or proto == 6 else 0xffff)
    return frame[:14 + ihl] + bytes(seg) + frame[14 + total:]


def dhcp_answer(frame, server, client):
    """The answer to the card's DHCP frame, or None if it is not one."""
    if len(frame) < 14 + 20 + 8 + 240 or frame[12:14] != b'\x08\x00' or frame[23] != 17:
        return None
    ihl = (frame[14] & 15) * 4
    udp = frame[14 + ihl:]
    if struct.unpack('>H', udp[2:4])[0] != 67:
        return None
    bootp = udp[8:]
    if bootp[0] != 1 or bootp[236:240] != b'\x63\x82\x53\x63':
        return None
    kind = 0
    at = 240
    while at + 1 < len(bootp) and bootp[at] != 255:
        if bootp[at] == 0:
            at += 1
            continue
        if bootp[at] == 53:
            kind = bootp[at + 2]
        at += 2 + bootp[at + 1]
    if kind not in (1, 3):
        return None
    server_ip = socket.inet_aton(server)
    options = b'\x63\x82\x53\x63' + bytes((53, 1, 2 if kind == 1 else 5)) + bytes((54, 4)) + server_ip + \
        bytes((51, 4)) + struct.pack('>I', 3600) + bytes((1, 4, 255, 255, 255, 0)) + bytes((3, 4)) + server_ip + \
        bytes((6, 4)) + server_ip + b'\xff'
    reply = bytes((2, 1, 6, 0)) + bootp[4:8] + bytes(8) + socket.inet_aton(client) + server_ip + bytes(4) + \
        bootp[28:44] + bytes(192) + options
    reply += bytes(max(0, 300 - len(reply)))
    udp = struct.pack('>HHHH', 67, 68, 8 + len(reply), 0) + reply
    ip = struct.pack('>BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 0, 0, 64, 17, 0, server_ip, b'\xff\xff\xff\xff')
    ip = ip[:10] + struct.pack('>H', checksum(ip)) + ip[12:]
    return b'\xff' * 6 + SERVER_HW + b'\x08\x00' + ip + udp


def main(argv):
    base = None
    tap = 'lisa0'
    address = '10.68.76.1'
    dhcp = False
    fill = False
    i = 1
    while i < len(argv):
        if argv[i] == '--tap' and i + 1 < len(argv):
            tap = argv[i + 1]
            i += 2
        elif argv[i] == '--address' and i + 1 < len(argv):
            address = argv[i + 1]
            i += 2
        elif argv[i] == '--dhcp':
            dhcp = True
            i += 1
        elif argv[i] == '--checksums':
            fill = True
            i += 1
        elif base is None and not argv[i].startswith('-'):
            base = argv[i]
            i += 1
        else:
            base = None
            break
    if base is None:
        sys.stderr.write('usage: lisanet.py BASE [--tap NAME] [--address A.B.C.D] [--dhcp] [--checksums]\n')
        return 2
    parts = address.split('.')
    client = '.'.join(parts[:3] + [str(int(parts[3]) + 1)])
    for end in ('.tx', '.rx'):
        open(base + end, 'ab').close()
    try:
        fd = open_tap(tap, address)
    except OSError as e:
        sys.stderr.write('lisanet.py: no TAP device %s here (%s): Linux, as root\n' % (tap, e.strerror))
        return 77
    out = open(base + '.rx', 'ab', buffering=0)        # what the card receives
    taken = open(base + '.tx', 'rb')                   # what it sends
    taken.seek(0, os.SEEK_END)
    stop = []
    signal.signal(signal.SIGTERM, lambda *a: stop.append(1))
    signal.signal(signal.SIGINT, lambda *a: stop.append(1))
    sent = received = offers = 0
    pending = b''
    print('lisanet.py: %s is %s; the card is at %s%s' % (tap, address, client, ' by DHCP' if dhcp else ''), flush=True)
    while not stop:
        try:
            ready = select.select([fd], [], [], 0.005)[0]
        except InterruptedError:
            continue
        if ready:
            frame = os.read(fd, 2048)
            if 14 <= len(frame) <= 1514:
                if fill:
                    frame = fill_checksums(frame)
                out.write(struct.pack('>H', len(frame)) + frame)
                received += 1
        if os.fstat(taken.fileno()).st_size < taken.tell():     # the emulator started the file afresh
            taken.seek(0)
            pending = b''
        pending += taken.read()
        while len(pending) >= 2:
            length = struct.unpack('>H', pending[:2])[0]
            if len(pending) < 2 + length:
                break
            frame = pending[2:2 + length]
            pending = pending[2 + length:]
            answer = dhcp_answer(frame, address, client) if dhcp else None
            if answer is not None:
                out.write(struct.pack('>H', len(answer)) + answer)
                offers += 1
            elif length >= 14:
                try:
                    os.write(fd, frame + bytes(max(0, 60 - length)))
                except OSError:
                    pass
            sent += 1
    print('lisanet.py: %d frames from the card (%d DHCP answered here), %d frames to it' % (sent, offers, received))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
