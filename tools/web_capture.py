#!/usr/bin/env python3
"""Record the ggweb panel's data, not the screen.

Polls http://<qnx-ip>:8080/status at --hz and saves every snapshot with its
time, while pressing the panel's buttons (and optionally running shell
commands) on a timeline. The JSONL file can be replayed in the same page
(web/index.html?replay=<file>) and rendered to video anywhere, so no
desktop is ever captured.

    python tools/web_capture.py <qnx-ip> out.jsonl --duration 70 \
        --script "8:jam,30:reset,36:short,48:reset"
    # actions: jam | short | reset | sh:<shell command>
    # Windows PowerShell 5.1: don't nest quotes inside sh: commands; use e.g.
    #   54:sh:ssh -n root@<ip> slay -f ggai   (-n: ssh does not read stdin)

Standard library only (Windows, Linux, macOS).
"""
import argparse
import json
import subprocess
import time
import urllib.request


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("out")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--hz", type=float, default=10)
    ap.add_argument("--duration", type=float, default=60)
    ap.add_argument("--script", default="", help='e.g. "8:jam,30:reset,36:short"')
    a = ap.parse_args()

    base = "http://%s:%d" % (a.host, a.port)
    plan = []
    for item in filter(None, a.script.split(",")):
        at, act = item.split(":", 1)
        plan.append((float(at), act.strip()))
    plan.sort()

    t0 = time.monotonic()
    n = 0
    with open(a.out, "w", encoding="utf-8") as f:
        while True:
            now = time.monotonic() - t0
            if now >= a.duration:
                break
            while plan and now >= plan[0][0]:
                at, act = plan.pop(0)
                rec = {"t": round(now, 3), "action": act}
                if act.startswith("sh:"):
                    subprocess.Popen(act[3:], shell=True, stdin=subprocess.DEVNULL)
                else:
                    try:
                        req = urllib.request.Request(base + "/cmd/" + act, method="POST")
                        rec["http"] = urllib.request.urlopen(req, timeout=2).status
                    except Exception as e:  # keep recording
                        rec["error"] = str(e)
                f.write(json.dumps(rec) + "\n")
                print("%6.1fs  action %s" % (now, act), flush=True)
            try:
                s = json.loads(urllib.request.urlopen(base + "/status", timeout=1).read())
                f.write(json.dumps({"t": round(now, 3), "status": s}) + "\n")
                n += 1
            except Exception as e:
                f.write(json.dumps({"t": round(now, 3), "error": str(e)}) + "\n")
            time.sleep(max(0.0, 1.0 / a.hz - 0.002))
    print("saved %d snapshots to %s" % (n, a.out))


if __name__ == "__main__":
    main()
