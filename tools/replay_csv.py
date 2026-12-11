#!/usr/bin/env python3
"""Replay real GridGuard readings (dashboard CSV export) into QNX over UDP.

gridguardd must run with  -s udp  (e.g. gridguardd -s udp -r 13 -t 26 -U 520:520).
Each packet is "V,I,PF,epoch_ms" of the current reading; packets repeat at
--hz so the stale-sensor watchdog stays fed, and the reading advances in
recorded time at --speed x real time.

    python tools/replay_csv.py <qnx-ip> data_sample/gridguard_sample.csv --speed 60 --start 18:00

Keys (type, then Enter). Every fault is SYNTHETIC and labelled on screen:
    o  overload: current creeps to 105 % of --rated over 10 recorded minutes
    m  motor stall: +2 A at PF 0.45 for 5 recorded minutes
    s  short circuit: 40 A for 50 ms of wall time
    c  clear synthetic faults (back to pure recorded data)
    p  pause / resume sending (tests the SENSOR-STALE fail-safe)
    r  run --reset-cmd (e.g. ssh to QNX: echo reset > /dev/gridguard)
For unattended recording, --keys "20:o,38:c,39:r,45:s" presses keys at the
given seconds after start.
Standard library only; works on Windows, Linux and macOS.
"""
import argparse
import queue
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from train_ggai import load  # same CSV rules as training   # noqa: E402

MYT = 8 * 3600 * 1000


def hhmm(t_ms):
    m = ((t_ms + MYT) // 60000) % 1440
    return f"{m // 60:02d}:{m % 60:02d}"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("csv", nargs="+", help="CSV file(s) or folder")
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--speed", type=float, default=60.0, help="x real time")
    ap.add_argument("--hz", type=float, default=50.0, help="packets per second")
    ap.add_argument("--start", default=None, help="start at this time of day, HH:MM")
    ap.add_argument("--rated", type=float, default=13.0)
    ap.add_argument("--source", default="recorded by a GridGuard board",
                    help="what the data is, shown on screen")
    ap.add_argument("--keys", default="",
                    help='timed keys for recording, e.g. "20:o,38:c,39:r,45:s"')
    ap.add_argument("--reset-cmd", default="",
                    help="shell command run on key r")
    ap.add_argument("--duration", type=float, default=0,
                    help="stop after this many seconds (0 = end of data)")
    a = ap.parse_args()

    paths = []
    for s in a.csv:
        p = Path(s)
        paths += sorted(p.glob("*.csv")) if p.is_dir() else [p]
    data, _ = load(paths)
    if not data:
        sys.exit("no readings")
    k = 0
    if a.start:
        hh, mm = map(int, a.start.split(":"))
        want = hh * 60 + mm
        k = next((j for j, d in enumerate(data)
                  if ((d[0] + MYT) // 60000) % 1440 >= want), 0)

    keys = queue.Queue()
    # Read typed keys only from a real terminal: a reader blocked on a
    # pipe would also block child processes on Windows (--reset-cmd).
    if sys.stdin is not None and sys.stdin.isatty():
        threading.Thread(target=lambda: [keys.put(l.strip()) for l in sys.stdin],
                         daemon=True).start()
    timed = []
    for item in filter(None, a.keys.split(",")):
        at, key = item.split(":")
        timed.append((float(at), key.strip()))
    timed.sort()
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    print(__doc__.split("\n\n")[0])
    print(f"DATA: {a.source}, replayed at {a.speed:g}x: "
          f"{len(data)} readings, starting {hhmm(data[k][0])}\n", flush=True)

    rec0, wall0 = data[k][0], time.monotonic()
    fault, fault_at, short_until, paused, last_print = None, 0, 0.0, False, 0.0
    while k < len(data):
        now = time.monotonic()
        if a.duration and now - wall0 > a.duration:
            break
        while timed and now - wall0 >= timed[0][0]:
            keys.put(timed.pop(0)[1])
        rec_t = rec0 + (now - wall0) * a.speed * 1000
        while k + 1 < len(data) and data[k + 1][0] <= rec_t:
            k += 1
        t, i, v, pf, _p = data[k]

        while not keys.empty():
            c = keys.get()
            if c == "o":   fault, fault_at = "overload", t
            elif c == "m": fault, fault_at = "stall", t
            elif c == "s": short_until = now + 0.05
            elif c == "c": fault = None
            elif c == "p":
                paused = not paused
                print("paused" if paused else "resumed", flush=True)
            elif c == "r" and a.reset_cmd:
                print(">>> reset", flush=True)
                # in the background, so the UDP feed never pauses (a pause
                # would trip the SENSOR-STALE fail-safe)
                subprocess.Popen(a.reset_cmd, shell=True,
                                 stdin=subprocess.DEVNULL)
            if c in ("o", "m", "s", "c"):
                print({"o": ">>> SYNTHETIC overload added",
                       "m": ">>> SYNTHETIC motor stall added",
                       "s": ">>> SYNTHETIC short circuit (40 A, 50 ms)",
                       "c": ">>> synthetic fault cleared"}[c], flush=True)

        label = "REAL"
        x = (t - fault_at) / 1000
        if fault == "overload":
            i = i + min(1.0, x / 600) * (a.rated * 1.05 - i)
            label = "REAL + SYNTHETIC overload"
        elif fault == "stall" and x < 300:
            i, pf = i + 2.0, 0.45
            label = "REAL + SYNTHETIC motor stall"
        if now < short_until:
            i = 40.0
            label = "REAL + SYNTHETIC short circuit"

        if not paused:
            sock.sendto(f"{v:.2f},{i:.3f},{pf:.3f},{t}\n".encode(), (a.host, a.port))
        if now - last_print >= 1.0:
            print(f"{hhmm(t)}  I {i:6.2f} A  V {v:6.1f} V  PF {pf:4.2f}   [{label}]",
                  flush=True)
            last_print = now
        time.sleep(1 / a.hz)
    print("end of recording")


if __name__ == "__main__":
    main()
