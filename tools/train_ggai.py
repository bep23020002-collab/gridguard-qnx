#!/usr/bin/env python3
"""Train the GridGuard AI advisor's "normal load" profile from real readings.

Input : CSV files exported from the GridGuard dashboard (History -> Export:
        timestamp, device_id, rms_current, voltage, active_power, energy,
        power_factor, frequency, ...). One reading about every 10 s.
Output: tools/ggai_profile.h      the model, compiled into ggai on QNX
        docs/model_card.md        what it was trained on, how it was tested
        data_sample/gridguard_sample.csv   1 anonymised day (dates shifted,
                                  device id removed) so others can reproduce
        tests/profile_vectors.csv C/Python parity test vectors

Standard library only (Python 3.8+), works the same on Windows, Linux, macOS:

    python tools/train_ggai.py data            # a folder of *.csv files
    python tools/train_ggai.py data --rated 13 # circuit rating in amps

The model learns NORMAL behaviour only. Real recordings contain few or no
real faults, so the faults used to test it are SYNTHETIC and injected by
this script, and they are labelled as such everywhere.
"""
import argparse
import csv
import datetime as dt
import math
import random
import statistics
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MYT = 8 * 3600 * 1000            # Malaysia time, UTC+8, as on the dashboard
WIN_MS = 300_000                 # 5-minute rolling mean of the current
MED_N = 5                        # median of the last 5 readings for V and PF
RISE_N = 6                       # "rising": mean5 vs 6 readings ago
PF_MIN_I = 0.5                   # PF is meaningless at very low current
HOLD_N = 3                       # abnormal readings in a row before WARN
TRIP_FRAC = 0.9                  # REQUEST_TRIP only at >= 90 % of rating

BOUNDS = {"rms_current": (0, 200), "voltage": (0, 300), "active_power": (0, 60000),
          "power_factor": (0, 1), "frequency": (0, 70)}
ALIASES = {"timestamp": ["timestamp", "time", "datetime", "created_at"],
           "rms_current": ["rms_current", "current", "current_a"],
           "voltage": ["voltage", "voltage_v"],
           "active_power": ["active_power", "power", "power_w"],
           "power_factor": ["power_factor", "pf"],
           "frequency": ["frequency", "frequency_hz"]}


# --------------------------------------------------------------- loading
def parse_ts(v):
    """Same rules as the dashboard's csv-import.ts: ISO, PostgreSQL, epoch ms."""
    v = v.strip()
    if not v:
        return None
    if v.isdigit() and len(v) == 13:
        return int(v)
    v = v.replace(" ", "T", 1)
    if v.endswith(("Z", "z")):
        v = v[:-1] + "+00:00"
    if len(v) >= 3 and v[-3] in "+-" and v[-2:].isdigit():           # +00
        v = v + ":00"
    elif len(v) >= 5 and v[-5] in "+-" and v[-4:].isdigit():         # +0000
        v = v[:-2] + ":" + v[-2:]
    if "." in v:                                                    # trim to us
        head, rest = v.split(".", 1)
        n = 0
        while n < len(rest) and rest[n].isdigit():
            n += 1
        frac, zone = rest[:n], rest[n:]
        v = f"{head}.{frac[:6]}{zone}"
    try:
        t = dt.datetime.fromisoformat(v)
    except ValueError:
        return None
    if t.tzinfo is None:          # a time without a zone is ambiguous
        return None
    return int(t.timestamp() * 1000)


def load(paths):
    rows, skipped = {}, 0
    for p in paths:
        with open(p, newline="", encoding="utf-8-sig") as f:
            r = csv.reader(f)
            header = [h.strip().lower() for h in next(r, [])]
            col = {k: next((header.index(a) for a in al if a in header), -1)
                   for k, al in ALIASES.items()}
            missing = [k for k, i in col.items() if i < 0]
            if missing:
                sys.exit(f"{p}: missing columns {missing}")
            for cells in r:
                try:
                    t = parse_ts(cells[col["timestamp"]])
                    vals = {k: float(cells[col[k]]) for k in BOUNDS}
                except (ValueError, IndexError):
                    skipped += 1
                    continue
                if t is None or any(not (lo <= vals[k] <= hi)
                                    for k, (lo, hi) in BOUNDS.items()):
                    skipped += 1
                    continue
                rows[t] = (t, vals["rms_current"], vals["voltage"],
                           vals["power_factor"], vals["active_power"])
    data = [rows[t] for t in sorted(rows)]
    return data, skipped


# --------------------------------------------------------------- features
def features(data):
    """Per reading: hour (MYT), mean5 (A), v_med, pf_med, i. Same as C."""
    out, start = [], 0
    for k, (t, i, v, pf, _p) in enumerate(data):
        while data[start][0] < t - WIN_MS:
            start += 1
        win = [d[1] for d in data[start:k + 1]]
        last = data[max(0, k - MED_N + 1):k + 1]
        out.append({
            "t": t, "i": i, "v": v, "pf": pf,
            "hour": int(((t + MYT) // 3_600_000) % 24),
            "mean5": sum(win) / len(win),
            "v_med": statistics.median(d[2] for d in last),
            "pf_med": statistics.median(d[3] for d in last),
        })
    return out


def mad_sigma(xs, center):
    return 1.4826 * statistics.median(abs(x - center) for x in xs)


def quantile(xs, q):
    xs = sorted(xs)
    if not xs:
        return 0.0
    pos = q * (len(xs) - 1)
    lo = int(math.floor(pos))
    hi = min(lo + 1, len(xs) - 1)
    return xs[lo] + (xs[hi] - xs[lo]) * (pos - lo)


# --------------------------------------------------------------- model
def fit(feats):
    allm = [f["mean5"] for f in feats]
    g_med = statistics.median(allm)
    g_q = quantile(allm, 0.995)
    g_sig = max(mad_sigma(allm, g_med), 0.05, 0.05 * g_med)
    q995, sig = [], []
    for h in range(24):
        xs = [f["mean5"] for f in feats if f["hour"] == h]
        if len(xs) < 30:                       # too little data: use global
            q995.append(g_q); sig.append(g_sig)
            continue
        m = statistics.median(xs)
        q995.append(quantile(xs, 0.995))
        sig.append(max(mad_sigma(xs, m), 0.05, 0.05 * m))
    vs = [f["v"] for f in feats]
    med_v = statistics.median(vs)
    sig_v = max(mad_sigma(vs, med_v), 1.0)
    pfs = [f["pf"] for f in feats if f["i"] >= PF_MIN_I and f["pf"] > 0]
    if len(pfs) >= 30:
        med_pf = statistics.median(pfs)
        sig_pf = max(mad_sigma(pfs, med_pf), 0.02)
    else:                                      # not enough loaded readings
        med_pf, sig_pf = 0.0, 1.0
    return {"q995": q995, "sig_i": sig, "med_v": med_v, "sig_v": sig_v,
            "med_pf": med_pf, "sig_pf": sig_pf}


def score(m, f):
    h = f["hour"]
    z_i = max(0.0, (f["mean5"] - m["q995"][h]) / m["sig_i"][h])
    z_v = abs(f["v_med"] - m["med_v"]) / m["sig_v"]
    z_pf = 0.0
    if m["med_pf"] > 0 and f["i"] >= PF_MIN_I and f["pf_med"] > 0:
        z_pf = max(0.0, (m["med_pf"] - f["pf_med"]) / m["sig_pf"])
    return max(z_i, z_v, z_pf)


def run(m, feats, warn_k, rated):
    """Returns per-reading (score, level). Same state machine as C."""
    out, run_n, hist = [], 0, []
    for f in feats:
        s = score(m, f)
        run_n = run_n + 1 if s >= warn_k else 0
        hist.append(f["mean5"])
        level = 0
        if run_n >= HOLD_N:
            level = 1
            rising = len(hist) > RISE_N and f["mean5"] > hist[-1 - RISE_N] + 0.05
            if f["i"] >= TRIP_FRAC * rated and rising:
                level = 2
        out.append((s, level))
    return out


def warn_events(levels):
    """Number of separate WARN episodes (level goes 0 -> >=1)."""
    n, prev = 0, 0
    for _, lv in levels:
        if lv >= 1 and prev == 0:
            n += 1
        prev = lv
    return n


# --------------------------------------------------------------- synthetic faults
def inject(data, kind, at_ms, rated):
    """Copy of `data` with a SYNTHETIC fault starting at at_ms."""
    out = []
    for (t, i, v, pf, p) in data:
        x = (t - at_ms) / 1000.0            # seconds since fault start
        if kind == "overload_ramp" and x >= 0:       # heater/motor creeping up
            i = i + min(1.0, x / 600.0) * (rated * 1.05 - i)
        elif kind == "motor_stall_pf" and 0 <= x < 300:
            i, pf = i + 2.0, 0.45
        elif kind == "voltage_sag" and 0 <= x < 120:
            v = v - 30.0
        out.append((t, i, v, pf, p))
    return out


# --------------------------------------------------------------- outputs
def write_header(path, m, warn_k, rated, meta):
    def arr(xs):
        return ", ".join(f"{x:.4f}f" for x in xs)
    path.write_text(f"""/*
 * ggai_profile.h - GENERATED by tools/train_ggai.py, do not edit.
 * Learned "normal load" profile for the GridGuard AI advisor (ggai --profile).
 *
 * Trained on : {meta['source']}
 * Readings   : {meta['rows']} over {meta['days']:.1f} calendar days, ~{meta['covered']:.1f} days covered (~{meta['interval']:.0f} s apart)
 * Held out   : last {meta['test_days']:.1f} day(s) for testing
 * Warnings   : {meta['train_wpd']:.2f}/day on training data, {meta['test_wpd']:.2f}/day on held-out data
 * Faults used for testing are SYNTHETIC (see docs/model_card.md).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GGAI_PROFILE_H
#define GGAI_PROFILE_H
#include "ggai_model.h"

static const ggai_profile_t GGAI_PROFILE = {{
    .q995_i   = {{ {arr(m['q995'])} }},
    .sig_i    = {{ {arr(m['sig_i'])} }},
    .med_v    = {m['med_v']:.4f}f, .sig_v  = {m['sig_v']:.4f}f,
    .med_pf   = {m['med_pf']:.4f}f, .sig_pf = {m['sig_pf']:.4f}f,
    .warn_k   = {warn_k:.2f}f,
    .rated_a  = {rated:.2f}f,
    .label    = "{meta['label']}",
}};

#endif
""", encoding="utf-8")


def write_sample(path, data, day_start_ms):
    """One day, dates shifted to 2026-01-01 (time of day kept), no device id."""
    day = [d for d in data if day_start_ms <= d[0] < day_start_ms + 86_400_000]
    base = int(dt.datetime(2026, 1, 1, tzinfo=dt.timezone(dt.timedelta(hours=8)))
               .timestamp() * 1000)
    cols = ["timestamp", "device_id", "rms_current", "voltage", "active_power",
            "energy", "power_factor", "frequency"]
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, quoting=csv.QUOTE_ALL, lineterminator="\r\n")
        f.write(",".join(cols) + "\r\n")
        for (t, i, v, pf, p) in day:
            ts = dt.datetime.fromtimestamp((t - day_start_ms + base) / 1000,
                                           dt.timezone.utc)
            w.writerow([ts.strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z", "",
                        f"{i:.3f}", f"{v:.1f}", f"{p:.1f}", "", f"{pf:.2f}", "50.0"])
    return len(day)


def write_vectors(path, m, feats, levels, shift_ms):
    """Parity vectors. Dates shifted by whole days (time of day kept, so
    the model's hour-of-day input is unchanged) to keep them anonymous."""
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["epoch_ms", "i", "v", "pf", "score", "level"])
        for fe, (s, lv) in zip(feats, levels):
            w.writerow([fe["t"] - shift_ms, f"{fe['i']:.4f}", f"{fe['v']:.3f}",
                        f"{fe['pf']:.4f}", f"{s:.4f}", lv])


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inputs", nargs="+", help="CSV files or folders of *.csv")
    ap.add_argument("--rated", type=float, default=13.0,
                    help="circuit rating in A (Malaysian 13 A socket by default)")
    ap.add_argument("--label", default="real GridGuard readings",
                    help="text stored in the profile and model card")
    ap.add_argument("--no-sample", action="store_true",
                    help="do not write the anonymised sample day")
    a = ap.parse_args()

    paths = []
    for s in a.inputs:
        p = Path(s)
        paths += sorted(p.glob("*.csv")) if p.is_dir() else [p]
    if not paths:
        sys.exit("no CSV files found")
    data, skipped = load(paths)
    if len(data) < 500:
        sys.exit(f"only {len(data)} usable readings; export at least a few days")
    span_days = (data[-1][0] - data[0][0]) / 86_400_000
    gaps = [b[0] - a_[0] for a_, b in zip(data, data[1:])]
    interval = statistics.median(gaps) / 1000
    # time actually covered by readings (gaps over 60 s are not counted)
    covered_days = sum(g for g in gaps if g <= 60_000) / 86_400_000

    # chronological split: last day held out (or last 30 % if < 2 days)
    cut = data[-1][0] - 86_400_000 if span_days >= 2 else \
        data[0][0] + 0.7 * (data[-1][0] - data[0][0])
    train = [d for d in data if d[0] < cut]
    test = [d for d in data if d[0] >= cut]
    ftrain, ftest = features(train), features(test)
    m = fit(ftrain)

    # warn threshold: smallest k with <= 1 warning episode per day on TRAINING
    train_days = max(1e-9, (train[-1][0] - train[0][0]) / 86_400_000)
    test_days = max(1e-9, (test[-1][0] - test[0][0]) / 86_400_000)
    warn_k = 15.0
    for k in [x / 2 for x in range(6, 31)]:          # 3.0 .. 15.0
        if warn_events(run(m, ftrain, k, a.rated)) / train_days <= 1.0:
            warn_k = k
            break
    lv_train = run(m, ftrain, warn_k, a.rated)
    lv_test = run(m, ftest, warn_k, a.rated)
    train_wpd = warn_events(lv_train) / train_days
    test_wpd = warn_events(lv_test) / test_days
    trips_test = sum(1 for _, lv in lv_test if lv == 2)

    # SYNTHETIC faults injected into the held-out data, at its midpoint
    at = test[len(test) // 2][0]
    synth = []
    for kind in ["overload_ramp", "motor_stall_pf", "voltage_sag"]:
        fd = features(inject(test, kind, at, a.rated))
        lv = run(m, fd, warn_k, a.rated)
        first = lambda L: next(((fd[i]["t"] - at) / 1000 for i, (_, l) in
                                enumerate(lv) if l >= L and fd[i]["t"] >= at), None)
        synth.append((kind, first(1), first(2)))

    meta = {"source": a.label, "rows": len(data), "days": span_days,
            "covered": covered_days,
            "interval": interval, "test_days": test_days,
            "train_wpd": train_wpd, "test_wpd": test_wpd, "label": a.label}
    hdr = REPO / "tools" / "ggai_profile.h"
    write_header(hdr, m, warn_k, a.rated, meta)

    # parity vectors: held-out data with the synthetic overload ramp,
    # dates shifted so the held-out day starts on 2026-01-01 (MYT)
    day0 = ((test[0][0] + MYT) // 86_400_000) * 86_400_000 - MYT
    base = int(dt.datetime(2026, 1, 1, tzinfo=dt.timezone(dt.timedelta(hours=8)))
               .timestamp() * 1000)
    fv = features(inject(test, "overload_ramp", at, a.rated))
    write_vectors(REPO / "tests" / "profile_vectors.csv", m, fv,
                  run(m, fv, warn_k, a.rated), day0 - base)

    n_sample = 0
    if not a.no_sample:
        (REPO / "data_sample").mkdir(exist_ok=True)
        n_sample = write_sample(REPO / "data_sample" / "gridguard_sample.csv",
                                data, day0)

    fmt = lambda x: "not flagged" if x is None else f"{x:.0f} s after it starts"
    card = f"""# ggai model card

Generated by `tools/train_ggai.py`. Do not edit by hand.

| | |
|---|---|
| Training data | {a.label} |
| Readings | {len(data)} usable ({skipped} skipped), about {interval:.0f} s apart |
| Span | {span_days:.1f} calendar days, of which about {covered_days:.1f} days are covered by readings (the rest are gaps); the last {test_days:.1f} day(s) are held out for testing |
| Circuit rating used | {a.rated:.1f} A (REQUEST TRIP only at >= {TRIP_FRAC*100:.0f} % of it) |
| Warning threshold (`warn_k`) | {warn_k:.1f}, the smallest value with <= 1 warning per day on the training data |
| Warnings per day | {train_wpd:.2f} on training data, **{test_wpd:.2f} on held-out data** |
| Trip requests on held-out (unmodified) data | {trips_test} |

## What the model is

A small, explainable profile of *normal* behaviour, not a neural network:

* for each hour of the day (Malaysia time): the 99.5th percentile and a
  robust spread (MAD) of the 5-minute rolling mean current;
* the median and robust spread of the voltage, and of the power factor when
  the load is at least {PF_MIN_I} A.

The score of a reading is how far it is outside that envelope, in robust
standard deviations, taking the largest of the current, voltage and power
factor scores. {HOLD_N} abnormal readings in a row (about {HOLD_N*interval:.0f} s) give a WARN.
A REQUEST TRIP additionally needs the current to be at >= {TRIP_FRAC*100:.0f} % of the
rating and the 5-minute mean to be rising.

## Test on SYNTHETIC faults

The real recordings contain no known faults, so these faults are
**synthetic**: they were added by the script to the held-out real data,
starting at its midpoint. They are not real events.

| Synthetic fault | First WARN | First REQUEST TRIP |
|---|---|---|
| overload ramp: current creeps to 105 % of rating over 10 min | {fmt(synth[0][1])} | {fmt(synth[0][2])} |
| motor stall: +2 A at PF 0.45 for 5 min | {fmt(synth[1][1])} | {fmt(synth[1][2])} |
| voltage sag: -30 V for 2 min | {fmt(synth[2][1])} | {fmt(synth[2][2])} |

The fixed protection curves in `gridguardd` run independently of this model
and handle fast faults (short circuits) on every 1 ms sample. The model only
adds early warnings for slow, subtle problems at the 10-second resolution of
the recordings, and the system's outputs are never used as ground truth.

## Privacy

Only aggregates (hourly percentiles and spreads) are compiled into
`ggai_profile.h`. The public sample `data_sample/gridguard_sample.csv` is
one day ({n_sample} readings) with the date shifted to 2026-01-01, the time
of day kept, and the device id removed. The full history stays in the
git-ignored `data/` folder.
"""
    (REPO / "docs" / "model_card.md").write_text(card, encoding="utf-8")

    print(f"readings      : {len(data)} ({skipped} skipped), {span_days:.1f} calendar days, "
          f"{covered_days:.1f} days covered, ~{interval:.0f} s apart")
    print(f"warn_k        : {warn_k:.1f}")
    print(f"warnings/day  : train {train_wpd:.2f}, held-out {test_wpd:.2f}")
    for kind, w1, w2 in synth:
        print(f"SYNTHETIC {kind:15s}: warn {fmt(w1)}, request-trip {fmt(w2)}")
    print(f"wrote {hdr.relative_to(REPO)}, docs/model_card.md, tests/profile_vectors.csv"
          + ("" if a.no_sample else ", data_sample/gridguard_sample.csv"))
    print(f"suggested: gridguardd -s udp -r {a.rated:g} -t {2*a.rated:g} -U 520:520")


if __name__ == "__main__":
    main()
