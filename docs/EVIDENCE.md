# Evidence: every claim, where it lives, and how it is checked

Results are GridGuard's own pass/fail and deadline counts (QNX licence
4.6(i): no timing of QNX itself). The tests are run on QNX 8.0.0 x86_64 in
VirtualBox with the boot image from `scripts/mkimage.sh`.

| # | Claim | Code | Test | What the test prints (latest run) |
|---|---|---|---|---|
| 1 | `/dev/gridguard` is a QNX resource manager usable with `cat`, `echo`, `devctl` | `src/gridguardd.c` `main()`, `io_read()`, `io_write()`, `io_devctl()` | `scripts/record_demo.sh` scene 1 | `cat /dev/gridguard` status text |
| 2 | Short circuits trip instantly; the relay thread is woken by a kernel pulse, no polling | `src/sampler.c` `protect_locked()`, `trip_locked()` (`MsgDeliverEvent`); `tools/ggmon.c` (`MsgRegisterEvent`, `MsgReceivePulse`) | `ggmon -b 200` | `alarms received: 200 of 200 (0 MISSED)` |
| 3 | GridGuard's relay deadline (≤ 1 ms after detection) is met under full CPU load | `tools/ggmon.c` benchmark (`ClockCycles()` on both sides) | `ggload &` + `ggmon -b 200` | `deadline 1 ... 200 of 200 met` |
| 4 | Only the priorities make the difference | `scripts/compare_priority.sh` (sampler/relay 50/60 vs 10/10) | same script | rtos `200 of 200 met`; flat `35 of 200 met, 165 late` |
| 5 | The AI can only WARN or REQUEST a trip | `src/gridguardd.c` `io_devctl()` case `GG_DCMD_ADVISE` | `test_ai_guard.sh` 3 | `TRIP after 5.53 s: AI-REQUESTED ...` |
| 6 | The AI cannot raise limits, reset, send commands | `client_is_ai()` (`iofunc_client_info_ext`), `deny_ai()` | `ggai --try-escalate` | `-> Operation not permitted` (x3), `DENIED: AI advisor (uid 521) attempted ...` in slog2 |
| 7 | The AI cannot become root or outrank the protection | `tools/ggai.c` `drop_privileges()` (`procmgr_ability` deny+lock), `image/options.gridguard` (`procnto -P 20`) | `ggai --try-escalate` | `become root ... Operation not permitted`, `raise own priority to 63 ... Operation not permitted` |
| 8 | The sampler keeps priority 50 after the driver drops root | `src/sampler.c` `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)` | `pidin -p gridguardd` | `gg-sampler 50f` |
| 9 | A rogue AI that burns every CPU does not make GridGuard miss its deadline | `ggai --hog 4` (threads at priority 8) | `test_ai_guard.sh` 4 | `PASS: GridGuard's 1 ms relay deadline met 200/200 while the AI hogs the CPU` |
| 10 | If the AI dies (even `kill -9`) protection continues and it is logged | `io_close_ocb()` | `test_ai_guard.sh` 5 | `AI advisor lost - protection continues on fixed curves only`; `50 of 50` |
| 11 | The AI catches a jamming motor earlier than the fixed I²t curve (fast model, simulator) | `tools/ggai_model.c` `ggai_step()` | `test_ai_guard.sh` 2–3; `make test` | `THERMAL-OVERLOAD after 13.3 s` vs `AI-REQUESTED after 5.5 s` |
| 12 | The profile model is trained on real data and does not cry wolf | `tools/train_ggai.py`, `tools/ggai_profile.h` | `docs/model_card.md` | 209,738 readings; 0.83 warnings/day train, 0 on held-out day |
| 13 | The C model on QNX equals the Python training model | `tools/ggai_model.c` `ggai_reading_step()` | `make test` | `C MODEL MATCHES PYTHON` (8,201 vectors) |
| 14 | Boots straight into protection; driver and AI unprivileged | `image/post_start.custom`, `drop_privileges()` | `pidin -p gridguardd -f aUN`, `pidin -p ggai -f aUN` | uid 520 / uid 521 |
| 15 | All on-target checks together | `scripts/test_ai_guard.sh` | same | `RESULT: 10 passed, 0 failed` |
