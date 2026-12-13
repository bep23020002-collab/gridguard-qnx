#!/usr/bin/env python3
"""Relay between the GridGuard board on the LAN and the QNX VM.

Forward (always on): the board sends "V,I\\n" at 50 Hz to <PC LAN IP>:5005.
The QNX VM sits on a VirtualBox host-only network the board cannot reach,
so every datagram is forwarded unchanged to <vm>:5005.

Reverse (only with --open): gridguardd -T 192.168.56.1:5006[:token] sends
"OPEN,<token>,<reason>,<n>" on a trip. The relay listens on the host-only
address only and forwards an OPEN datagram to the board only if

  * it comes from the VM's address,
  * it starts with "OPEN," (and, with --token, carries that token), and
  * the board has sent V,I within the last --fresh seconds (default 5).

The board's address is the source of the most recent V,I datagram, so it
may change (DHCP). The OPEN goes to that address on --board-port (5006),
from the PC's LAN interface (the route to the board; --lan-ip pins it).
Anything else is dropped and logged. There is no CLOSE in either
direction: the network may only make the circuit safer.

    python tools/udp_relay.py 192.168.56.114
    python tools/udp_relay.py 192.168.56.114 --open --token XXXX

The token is given on the command line only; it is masked in the output.
Prints one status line per second for the forward path and one line per
reverse datagram (forwarded or dropped). Standard library only.
"""
import argparse
import select
import socket
import time


def ts():
    return time.strftime("%H:%M:%S") + ".%03d" % (int(time.time() * 1000) % 1000)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("vm", help="QNX VM address (host-only), e.g. 192.168.56.114")
    ap.add_argument("--vm-port", type=int, default=5005)
    ap.add_argument("--listen", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--quiet", action="store_true", help="no per-second lines")
    ap.add_argument("--open", action="store_true",
                    help="enable the reverse path: OPEN from the VM -> board")
    ap.add_argument("--board-port", type=int, default=5006)
    ap.add_argument("--open-listen", default="192.168.56.1",
                    help="host-only address to listen on for OPEN (default 192.168.56.1)")
    ap.add_argument("--open-port", type=int, default=5006)
    ap.add_argument("--token", help="if given, OPEN must carry this token")
    ap.add_argument("--fresh", type=float, default=5.0,
                    help="board must have sent V,I within this many seconds")
    ap.add_argument("--lan-ip", help="send OPEN from this local address (default: route)")
    ap.add_argument("--csv", help="also log every forwarded V,I datagram (epoch time, src, payload)")
    a = ap.parse_args()
    csv = open(a.csv, "a", buffering=1) if a.csv else None

    rx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    rx.bind((a.listen, a.port))
    tx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    dst = (a.vm, a.vm_port)
    print("relay: %s:%d -> %s:%d" % (a.listen, a.port, a.vm, a.vm_port), flush=True)

    socks = [rx]
    orx = None
    if a.open:
        orx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        orx.bind((a.open_listen, a.open_port))
        socks.append(orx)
        print("relay: OPEN %s:%d (only from %s) -> <last V,I sender>:%d "
              "if V,I within %.1f s%s" % (
                  a.open_listen, a.open_port, a.vm, a.board_port, a.fresh,
                  ", token required" if a.token else ""), flush=True)

    def masked(data):
        text = data.strip()[:80].decode("ascii", "replace")
        if a.token:
            text = text.replace(a.token, "<token>")
        return text

    def send_open(data, board):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            if a.lan_ip:
                s.bind((a.lan_ip, 0))
            s.connect((board, a.board_port))
            local = s.getsockname()[0]
            s.send(data)
            return local
        finally:
            s.close()

    total = per_s = 0
    opens = dropped = 0
    last, src = b"", None
    board, board_seen = None, None      # last V,I sender and when (monotonic)
    tick = time.monotonic() + 1.0
    while True:
        ready, _, _ = select.select(socks, [], [], 0.2)
        for s in ready:
            if s is rx:
                data, src = rx.recvfrom(2048)
                tx.sendto(data, dst)
                total += 1
                per_s += 1
                last = data
                board, board_seen = src[0], time.monotonic()
                if csv:
                    csv.write("%.3f,%s,%s\n" % (time.time(), src[0],
                                                data.strip().decode("ascii", "replace")))
                continue
            data, osrc = orx.recvfrom(2048)
            age = None if board_seen is None else time.monotonic() - board_seen
            if osrc[0] != a.vm:
                why = "not from the VM"
            elif not data.startswith(b"OPEN,"):
                why = "not OPEN"
            elif a.token and not data.startswith(b"OPEN," + a.token.encode() + b","):
                why = "bad token"
            elif board is None:
                why = "no V,I received yet, board unknown"
            elif age > a.fresh:
                why = "last V,I %.1f s ago (> %.1f s)" % (age, a.fresh)
            else:
                why = None
            if why is None:
                try:
                    local = send_open(data, board)
                    opens += 1
                    print("%s  OPEN #%d forwarded %s -> %s:%d via %s (V,I %.2f s ago)  %r" % (
                        ts(), opens, osrc[0], board, a.board_port, local, age,
                        masked(data)), flush=True)
                except OSError as e:
                    dropped += 1
                    print("%s  DROPPED #%d send to %s:%d failed: %s  %r" % (
                        ts(), dropped, board, a.board_port, e, masked(data)), flush=True)
            else:
                dropped += 1
                print("%s  DROPPED #%d from %s:%d (%s)  %r" % (
                    ts(), dropped, osrc[0], osrc[1], why, masked(data)), flush=True)
        now = time.monotonic()
        if now >= tick:
            if not a.quiet:
                print("%s  %3d pkt/s  total %d  from %s  last %r" % (
                    time.strftime("%H:%M:%S"), per_s, total,
                    src[0] if src else "-", last.strip()[:40]), flush=True)
            per_s = 0
            tick = now + 1.0


if __name__ == "__main__":
    main()
