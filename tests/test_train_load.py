#!/usr/bin/env python3
"""Loader test: tools/train_ggai.py reads both the dashboard CSV export and
the legacy Supabase archive format (id, device_id, ..., Postgres timestamps,
unquoted empty fields as NULL). Rows with a NULL required value are skipped.

    python tests/test_train_load.py
"""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
from train_ggai import load  # noqa: E402

LEGACY = (
    '"id","device_id","timestamp","rms_current","voltage","active_power","energy",'
    '"power_factor","frequency","st_base","lt_base","sigma","rate_of_change",'
    '"overload_risk_score","overload_persistence_ms","op_mode","system_state",'
    '"learn_status","relay_status","load_led_status","heartbeat_status"\r\n'
    '"1","DEV","2026-07-03T14:15:57.546681+00:00","8.6300","230.0000","1984.9000",'
    '"1.25000","0.9500","50.0000","6.8970","4.1100","0.000000","0.000000","0.15700",'
    '"8483","NORMAL","WARNING","N","ON","ON","ON"\r\n'
    '2,DEV,2026-07-03 14:18:02.933908+00,6.42,229.8,1401.7,1.251,0.95,50,,,,,,,NORMAL,'
    'NORMAL,N,ON,ON,ON\r\n'
    '3,DEV,2026-07-03 14:20:02+00,,229.8,1401.7,1.251,0.95,50,,,,,,,NORMAL,NORMAL,N,ON,ON,ON\r\n'
)
EXPORT = (
    'timestamp,device_id,rms_current,voltage,active_power,energy,power_factor,'
    'frequency,st_base,lt_base,sigma,rate_of_change,system_state,relay_status,'
    'op_mode,migrated\r\n'
    '"2026-07-03T14:15:57.546Z","DEV","8.63","230","1984.9","1.25","0.95","50",'
    '"","","","","NORMAL","ON","NORMAL",""\r\n'
)

with tempfile.TemporaryDirectory() as d:
    a, b = Path(d, "legacy.csv"), Path(d, "export.csv")
    a.write_text(LEGACY, encoding="utf-8", newline="")
    b.write_text(EXPORT, encoding="utf-8", newline="")
    rows, skipped = load([a])
    assert len(rows) == 2 and skipped == 1, (rows, skipped)
    t, i, v, pf, p = rows[0]
    assert t == 1783088157546 and abs(i - 8.63) < 1e-9 and v == 230 and pf == 0.95
    assert rows[1][0] == 1783088282933 and rows[1][1] == 6.42
    rows2, _ = load([b])
    assert len(rows2) == 1 and rows2[0][0] == 1783088157546   # same instant
print("loader OK: legacy Supabase archive + dashboard export")
