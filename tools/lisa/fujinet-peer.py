#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# fujinet-peer.py - the PC's end of tools/lisa/fujinet-check.sh: the name server the card's DHCP answer (from
# lisanet.py --dhcp) points to, and, when the check cannot reach the internet, a copy of Lisa Store's feed.
#
# Backstory (15 December 2026). The owner asked that Lisa Store and LisaFuji work on the Aurora68 Lisa with the
# FujiNet in software (lisarun --fujinet, lisa.serialb on the Pi). The check runs them in lisarun against
# Riptide's card on a TAP of the PC's own. With the internet in reach (the PC routes the TAP's range out), this
# passes the card's name questions on to the PC's own name server, so the card reaches the live feed,
# https://lisa-feed.wottle.com, and whatever LisaFuji asks for. Without it, the feed's name is this PC's address
# and this serves a copy of the feed over HTTPS with a test certificate (the card is then a test build that trusts
# only the test's CA and may reach a private address; the card that goes on a Pi never does).
#
#   fujinet-peer.py live ADDR LOG                     names passed on to the PC's own name server
#   fujinet-peer.py local ADDR LOG CERT KEY FEEDDIR   lisa-feed.wottle.com is ADDR, other names do not exist;
#                                                     https://ADDR:443/PATH is FEEDDIR/PATH
#
# LOG gets "ready" once it listens, a line per name asked ("name NAME"), and in local mode one per request
# ("get PATH CODE"). It runs until it is killed.
import http.server
import os
import socket
import ssl
import struct
import sys
import threading

FEED_NAME = 'lisa-feed.wottle.com'
lock = threading.Lock()


def log(path, text):
    with lock:
        with open(path, 'a') as f:
            f.write(text + '\n')


def question(packet):
    """the name a DNS query asks about, its type, and where the question ends; None if it is not a query"""
    if len(packet) < 12 or packet[2] & 0x80 or struct.unpack('>H', packet[4:6])[0] != 1:
        return None
    at, labels = 12, []
    while at < len(packet) and packet[at] != 0:
        n = packet[at]
        if n & 0xc0 or at + 1 + n > len(packet):
            return None
        labels.append(packet[at + 1:at + 1 + n].decode('ascii', 'replace'))
        at += 1 + n
    if at + 5 > len(packet):
        return None
    qtype = struct.unpack('>H', packet[at + 1:at + 3])[0]
    return '.'.join(labels).lower(), qtype, at + 5


def upstream():
    try:
        with open('/etc/resolv.conf') as f:
            for line in f:
                words = line.split()
                if len(words) >= 2 and words[0] == 'nameserver' and ':' not in words[1]:
                    return words[1]
    except OSError:
        pass
    return '8.8.8.8'


def dns_live(addr, path):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((addr, 53))
    server = upstream()

    def ask(packet, who):
        q = question(packet)
        if q:
            log(path, 'name %s' % q[0])
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(5)
        try:
            u.sendto(packet, (server, 53))
            s.sendto(u.recv(4096), who)
        except OSError:
            pass
        finally:
            u.close()
    while True:
        packet, who = s.recvfrom(4096)
        threading.Thread(target=ask, args=(packet, who), daemon=True).start()


def dns_local(addr, path):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((addr, 53))
    while True:
        packet, who = s.recvfrom(4096)
        q = question(packet)
        if not q:
            continue
        name, qtype, end = q
        log(path, 'name %s' % name)
        known = name == FEED_NAME
        answers = b''
        if known and qtype == 1:
            answers = b'\xc0\x0c' + struct.pack('>HHIH', 1, 1, 60, 4) + socket.inet_aton(addr)
        flags = 0x8180 if known else 0x8183         # an answer, or "no such name"
        head = packet[:2] + struct.pack('>HHHHH', flags, 1, 1 if answers else 0, 0, 0)
        s.sendto(head + packet[12:end] + answers, who)


def serve_local(addr, path, cert, key, feed):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def do_GET(self):
            local = os.path.normpath(os.path.join(feed, self.path.split('?')[0].lstrip('/')))
            body = None
            if local.startswith(os.path.abspath(feed) + os.sep) and os.path.isfile(local):
                with open(local, 'rb') as f:
                    body = f.read()
            log(path, 'get %s %d' % (self.path, 200 if body is not None else 404))
            if body is None:
                body = b'not here\n'
                self.send_response(404)
            else:
                self.send_response(200)
            self.send_header('Content-Type', 'text/plain')
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Connection', 'close')
            self.end_headers()
            self.wfile.write(body)
            self.close_connection = True

        def log_message(self, *args):
            pass

    httpd = http.server.ThreadingHTTPServer((addr, 443), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    httpd.socket = context.wrap_socket(httpd.socket, server_side=True)
    httpd.serve_forever()


def main(argv):
    if len(argv) == 4 and argv[1] == 'live':
        mode, addr, path = argv[1:]
    elif len(argv) == 7 and argv[1] == 'local':
        mode, addr, path, cert, key, feed = argv[1:]
    else:
        sys.stderr.write('usage: fujinet-peer.py live ADDR LOG | local ADDR LOG CERT KEY FEEDDIR\n')
        return 2
    open(path, 'w').close()
    feed_dir = os.path.abspath(feed) if mode == 'local' else None
    threads = [threading.Thread(target=dns_live if mode == 'live' else dns_local, args=(addr, path), daemon=True)]
    if mode == 'local':
        threads.append(threading.Thread(target=serve_local, args=(addr, path, cert, key, feed_dir), daemon=True))
    for t in threads:
        t.start()
    log(path, 'ready')
    for t in threads:
        t.join()
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
