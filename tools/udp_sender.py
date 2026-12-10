#!/usr/bin/env python3
"""Stand-in for the ESP32 node: sends "V,I" datagrams to gridguardd -s udp.

    python3 tools/udp_sender.py <qnx-ip> [--port 5005] [--hz 50]

Keys while running (type then Enter):
    o  overload (7.5 A for 3 s)     s  short circuit (25 A for 50 ms)
    p  pause sending (tests the SENSOR-STALE fail-safe)
"""
import argparse, math, random, select, socket, sys, time

ap = argparse.ArgumentParser()
ap.add_argument("host")
ap.add_argument("--port", type=int, default=5005)
ap.add_argument("--hz", type=float, default=50)
a = ap.parse_args()

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
extra, extra_until, paused = 0.0, 0.0, False
t0 = time.monotonic()
print(__doc__)
while True:
    now = time.monotonic()
    if select.select([sys.stdin], [], [], 0)[0]:
        k = sys.stdin.readline().strip()
        if k == "o": extra, extra_until = 5.5, now + 3
        elif k == "s": extra, extra_until = 23.0, now + 0.05
        elif k == "p": paused = not paused; print("paused" if paused else "resumed")
    t = now - t0
    i = 2.0 + 0.4 * math.sin(2 * math.pi * 0.2 * t) + random.uniform(-0.03, 0.03)
    if now < extra_until:
        i += extra
    v = 240 + 2 * math.sin(2 * math.pi * 0.05 * t)
    if not paused:
        sock.sendto(f"{v:.2f},{i:.3f}\n".encode(), (a.host, a.port))
    time.sleep(1 / a.hz)
