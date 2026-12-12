# Evidence: every claim, where it lives, and how it is checked

Results are GridGuard's own pass/fail and deadline counts (QNX licence
4.6(i): no timing of QNX itself). The tests are run on QNX 8.0.0 x86_64 in
VirtualBox with the boot image from `scripts/mkimage.sh`.

## Requirements traceability

Each requirement is something GridGuard must do. "Verified by" is a test
in this repository that prints PASS/FAIL or a countable result. Status is
from the latest run on QNX 8.0 (VirtualBox, boot image).

| ID | Requirement | Implemented in | Verified by | Status |
|---|---|---|---|---|
| R1 | Sample the current at 1 kHz from a kernel timer, not a sleep loop | `src/sampler.c` `sampler_thread()` (`timer_create` + `SIGEV_PULSE`, `MsgReceivePulse`) | `cat /dev/gridguard` sample count; `pidin` thread state | met |
| R2 | Trip instantly when I > trip limit (short circuit) | `protect_locked()` | `ggmon -b 200` | 200/200 tripped |
| R3 | Trip on sustained overload (inverse-time I²t) | `protect_locked()` | `test_ai_guard.sh` 2 | THERMAL-OVERLOAD |
| R4 | Trip if the sensor goes silent for 0.5 s (fail-safe) | `protect_locked()` stale check | `tools/udp_sender.py` / `replay_csv.py` key `p` | SENSOR-STALE |
| R5 | A trip latches until an authorised reset | `trip_locked()`, `GG_DCMD_RESET`, `io_write` "reset" | demo scripts | met |
| R6 | Deliver trip alarms to subscribers without polling | `trip_locked()` → `MsgDeliverEvent()`; `tools/ggmon.c` `MsgRegisterEvent` | `ggmon -b` | 200/200 delivered |
| R7 | Relay thread running ≤ 1 ms after detection under full CPU load | priorities 50/60; `_NTO_CHF_FIXED_PRIORITY` | `compare_priority.sh` (rtos) | 200/200 met |
| R8 | Relay thread running ≤ 10 ms after the fault (half a 50 Hz cycle) | as R7 | `compare_priority.sh` | 200/200 met |
| R9 | The driver runs without root after start-up | `drop_privileges()` (`-U 520:520`, `procmgr_ability` deny + lock) | `pidin -p gridguardd -f aUN`; slog2 self-test | uid 520, self-test EPERM |
| R10 | The AI advisor may only WARN or REQUEST a trip | `io_devctl()` `GG_DCMD_ADVISE` | `test_ai_guard.sh` 3 | AI-REQUESTED trip |
| R11 | Only root and `-C` uids can change limits, reset or send commands. The AI and every other uid are refused (allowlist) | `check_control()` (`iofunc_client_info_ext`), `deny_ai()` | `test_ai_guard.sh` 1 (`ggai --try-escalate`, uid 521) and 1b (uid 600) | uid 521: 3/3 EPERM, uid 600: 3/3 EPERM, all logged DENIED; web panel (`-C 522`) reset still works ([log](../results/ai_guard/ai_guard_allowlist.log)) |
| R12 | The AI cannot become root | `tools/ggai.c` `drop_privileges()` | `test_ai_guard.sh` 1 | EPERM |
| R13 | The AI cannot outrank the protection threads | `image/options.gridguard` (`procnto -P 20`), ggai priority 8 | `test_ai_guard.sh` 1 (priority 63) | EPERM |
| R14 | A CPU-hogging AI does not make GridGuard miss its deadline | priorities; ggai at 8 | `test_ai_guard.sh` 4 (`ggai --hog 4`) | 200/200 met |
| R15 | If the AI dies, protection continues and the loss is logged | `io_close_ocb()` | `test_ai_guard.sh` 5 (`kill -9`) | logged; 50/50 met |
| R16 | The AI flags a jamming motor before the fixed I²t curve (simulated jam) | `tools/ggai_model.c` `ggai_step()` | `test_ai_guard.sh` 2–3; `tests/test_ggai_model.c` | ~7 s earlier |
| R17 | The AI does not trip on normal load, motor inrush or a steady new load below 90 % of rating | `ggai_step()` rules | `tests/test_ggai_model.c` (`make test`) | all pass |
| R18 | The real-data profile does not cry wolf on held-out real data | `tools/train_ggai.py`, `tools/ggai_profile.h` | `docs/model_card.md` | 0 warnings on held-out day |
| R19 | The C model on QNX gives the same decisions as the Python training | `ggai_reading_step()` | `tests/test_ggai_profile.c` (`make test`) | 0 mismatches / 8,201 |
| R20 | Publish only GridGuard's own results (QNX licence 4.6(i)) | `ggmon` deadline counts; raw timings only with `-v` | review of README / DEVPOST / video | met |
| R21 | Boot straight into protection | `image/post_start.custom` | boot console "Starting gridguardd", "Starting ggai" | met |
| R22 | Compare the AI with a standard motor-protection curve, not only the demo curve | `protect_locked()` class-10 thermal image (`-c class10`) | `tests/test_ggai_model.c` (class 10 limits); `scripts/test_class10.sh` | limits met; AI 5.4 s vs class-10 294.8 s |
| R23 | Show from the kernel's own record that the relay thread preempts the AI | priorities 60 vs 8 | `scripts/trace_preempt.sh` (tracelogger/traceprinter) | ggai THREADY → relay THRUNNING; 5/5 met |
| R24 | A visual panel, served from QNX, with fault buttons that obey the driver's rules | `tools/ggweb.c`, `web/index.html` | `tools/web_capture.py` session | jam → AI-REQUESTED; shorts trip; AI offline still trips; 3 refusals counted |
| R25 | Keep tripping for hours, under changing load and repeated AI crashes | all of the above | `scripts/soak.sh` ([`docs/SOAK.md`](SOAK.md)) | 8 h: 11 of 846,000 alarms missing; then 2 h + 8 h with diagnostics: 0 of 1,035,000 |
| R26 | No 1 kHz sampler tick more than half a period late | `src/sampler.c` | `ggmon` "sampler late ticks" | **not met on the VM** (see `docs/SOAK.md`); bare metal not yet tested |


**24 of 26 requirements verified.** R1–R15 and R22–R24 were checked on the QNX 8.0 VM, R16–R19 on the VM and/or with host unit tests, and R20–R21 by inspection. R25 is met apart from the first night's 11 missing alarms, whose cause is not yet found, and R26 is not met on the VM.

## Claims and where to find them

| # | Claim | Code | Test | What the test prints (latest run) |
|---|---|---|---|---|
| 1 | `/dev/gridguard` is a QNX resource manager usable with `cat`, `echo`, `devctl` | `src/gridguardd.c` `main()`, `io_read()`, `io_write()`, `io_devctl()` | `scripts/record_demo.sh` scene 1 | `cat /dev/gridguard` status text |
| 2 | Short circuits trip instantly; the relay thread is woken by a kernel pulse, no polling | `src/sampler.c` `protect_locked()`, `trip_locked()` (`MsgDeliverEvent`); `tools/ggmon.c` (`MsgRegisterEvent`, `MsgReceivePulse`) | `ggmon -b 200` | `alarms received: 200 of 200 (0 MISSED)` |
| 3 | GridGuard's relay deadline (≤ 1 ms after detection) is met under full CPU load | `tools/ggmon.c` benchmark (`ClockCycles()` on both sides) | `ggload &` + `ggmon -b 200` | `deadline 1 ... 200 of 200 met` |
| 4 | Only the priorities make the difference | `scripts/compare_priority.sh` (sampler/relay 50/60 vs 10/10) | same script | rtos `200 of 200 met`; flat `35–40 of 200 met` (two runs) |
| 5 | The AI can only WARN or REQUEST a trip | `src/gridguardd.c` `io_devctl()` case `GG_DCMD_ADVISE` | `test_ai_guard.sh` 3 | `TRIP after 5.53 s: AI-REQUESTED ...` |
| 6 | The AI, and any other non-allowlisted uid, cannot raise limits, reset, send commands | `check_control()` (`iofunc_client_info_ext`), `deny_ai()` | `ggai --try-escalate` | `-> Operation not permitted` (x3), `DENIED: AI advisor (uid 521) attempted ...` in slog2 |
| 7 | The AI cannot become root or outrank the protection | `tools/ggai.c` `drop_privileges()` (`procmgr_ability` deny+lock), `image/options.gridguard` (`procnto -P 20`) | `ggai --try-escalate` | `become root ... Operation not permitted`, `raise own priority to 63 ... Operation not permitted` |
| 8 | The sampler keeps priority 50 after the driver drops root | `src/sampler.c` `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)` | `pidin -p gridguardd` | `gg-sampler 50f` |
| 9 | A rogue AI that burns every CPU does not make GridGuard miss its deadline | `ggai --hog 4` (threads at priority 8) | `test_ai_guard.sh` 4 | `PASS: GridGuard's 1 ms relay deadline met 200/200 while the AI hogs the CPU` |
| 10 | If the AI dies (even `kill -9`) protection continues and it is logged | `io_close_ocb()` | `test_ai_guard.sh` 5 | `AI advisor lost - protection continues on fixed curves only`; `50 of 50` |
| 11 | The AI catches a jamming motor earlier than the fixed I²t curve (fast model, simulator) | `tools/ggai_model.c` `ggai_step()` | `test_ai_guard.sh` 2–3; `make test` | `THERMAL-OVERLOAD after 13.3 s` vs `AI-REQUESTED after 5.5 s` |
| 12 | The profile model is trained on real data and does not cry wolf | `tools/train_ggai.py`, `tools/ggai_profile.h` | `docs/model_card.md` | 209,738 readings; 0.83 warnings/day train, 0 on held-out day |
| 13 | The C model on QNX equals the Python training model | `tools/ggai_model.c` `ggai_reading_step()` | `make test` | `C MODEL MATCHES PYTHON` (8,201 vectors) |
| 14 | Boots straight into protection; driver and AI unprivileged | `image/post_start.custom`, `drop_privileges()` | `pidin -p gridguardd -f aUN`, `pidin -p ggai -f aUN` | uid 520 / uid 521 |
| 15 | All on-target checks together | `scripts/test_ai_guard.sh` | same | `RESULT: 13 passed, 0 failed` ([log](../results/ai_guard/ai_guard_allowlist.log)) |
