#!/usr/bin/env python3
"""Make a SYNTHETIC household recording in the GridGuard dashboard's CSV
export format (same 16 quoted columns, CRLF), for testing the training
pipeline without real data. Nothing in it is a real measurement.

    python tests/make_synthetic_csv.py out.csv --days 7
"""
import argparse
import csv
import datetime as dt
import math
import random

COLS = ["timestamp", "device_id", "rms_current", "voltage", "active_power",
        "energy", "power_factor", "frequency", "st_base", "lt_base", "sigma",
        "rate_of_change", "system_state", "relay_status", "op_mode", "migrated"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--days", type=int, default=7)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    myt = dt.timezone(dt.timedelta(hours=8))
    t0 = dt.datetime(2026, 11, 1, tzinfo=myt)
    energy = 0.0
    with open(a.out, "w", newline="", encoding="utf-8") as f:
        f.write(",".join(COLS) + "\r\n")
        w = csv.writer(f, quoting=csv.QUOTE_ALL, lineterminator="\r\n")
        ac_days = {d for d in range(a.days) if rnd.random() < 0.7}
        for k in range(a.days * 8640):                     # every 10 s
            t = t0 + dt.timedelta(seconds=10 * k + rnd.uniform(-0.4, 0.4))
            day, hr = k // 8640, t.hour + t.minute / 60
            i, pf_parts = 0.15, [(0.15, 0.5)]               # standby
            fridge = 1.0 if (k // 180) % 2 == 0 else 0.0     # 30-min cycle
            i += 0.9 * fridge; pf_parts.append((0.9 * fridge, 0.85))
            if (hr >= 21.5 or hr < 6) and day in ac_days:    # air conditioner
                i += 3.4; pf_parts.append((3.4, 0.93))
            if 18 <= hr < 18.5:                              # rice cooker
                i += 3.0; pf_parts.append((3.0, 0.99))
            if 7 <= hr < 7.05 or 19.5 <= hr < 19.55:         # kettle
                i += 8.5; pf_parts.append((8.5, 1.0))
            if 12 <= hr < 14 and day % 3 == 0:               # iron
                i += 4.0 * (1 if (k // 6) % 3 else 0); pf_parts.append((4.0, 1.0))
            i *= 1 + rnd.gauss(0, 0.02)
            v = 236 + 3 * math.sin(2 * math.pi * hr / 24) + rnd.gauss(0, 0.8) - 0.3 * i
            tot = sum(x for x, _ in pf_parts)
            pf = sum(x * p for x, p in pf_parts) / tot if tot else 0.5
            p = v * i * pf
            energy += p * 10 / 3.6e6
            ts = t.astimezone(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"
            w.writerow([ts, "synthetic-device", f"{i:.3f}", f"{v:.1f}", f"{p:.1f}",
                        f"{energy:.4f}", f"{pf:.2f}", f"{50 + rnd.gauss(0, 0.02):.2f}",
                        "", "", "", "", "NORMAL", "ON", "DATA_COLLECTION", ""])


if __name__ == "__main__":
    main()
