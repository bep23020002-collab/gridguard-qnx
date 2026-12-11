# Devpost submission draft

> Values written as **[VM: ...]** must be copied from the latest VM run
> (`scripts/test_ai_guard.sh`, `scripts/compare_priority.sh`) before
> submitting. Never submit a placeholder.

**Title:** GridGuard: AI-assisted power protection that QNX keeps on a leash
**Category:** Robotics & Medical (real-time applications where timing,
safety or reliability is critical)
**Bonus prizes:** Best Use of QNX-specific Technologies (+ tutorial URL for
Best Codelab/Tutorial)
**Tagline:** Cuts the power in microseconds, even when every CPU core, and
the AI, is busy.

---

## The problem

In Malaysia, about **60% of house fires are blamed on electrical problems**,
mostly overloaded circuits and wiring (Fire and Rescue Department, The Star,
3 Aug 2025). The decision to cut power is moving from bimetal strips into
software: smart panels, EV chargers, battery packs, robot and medical-cart
power supplies. Those same devices are now getting AI. That creates two new
risks:

1. **The protection waits behind everything else on the CPU.** If a busy UI
   or an AI model delays the trip, cables overheat.
2. **The AI gets its hands on a safety function.** A model that can change
   a trip limit or clear a fault can also get it wrong, or be hijacked.

## What I built

**GridGuard for QNX** is a power-protection driver for QNX 8.0 with an AI
advisor that **can make the breaker more careful but can never make it less
safe**.

- `gridguardd` is a resource manager that exposes the circuit as
  `/dev/gridguard`. Its sampler runs at 1 kHz from a kernel timer pulse and
  trips on three fixed curves: instantaneous short circuit, inverse-time I²t
  overload, and a silent sensor. Trip alarms reach the relay thread through
  kernel message passing, with no polling anywhere.
- `ggai` is the **AI advisor**. It learns what *this* circuit's current
  normally looks like, on the device, in the first 5 seconds, and spots a
  motor that is starting to jam: current that is abnormal for this load and
  still rising. It can only send **WARN** or **REQUEST TRIP**.
- **QNX keeps the AI on a leash:**
  - The AI runs as its own uid. The driver asks the kernel who is calling,
    and refuses limit changes, resets and commands from that uid (`EPERM`).
  - The AI runs at priority 8, below every protection thread (50/60).
  - It has dropped every `procmgr` ability, so it cannot become root.
  - If it crashes, even with `kill -9`, the kernel closes its connection.
    The driver logs "AI advisor lost" and keeps protecting on the fixed
    curves.

## Results (QNX 8.0.0 x86_64 VM, VirtualBox, 2 vCPU)

| Test | Result |
|---|---|
| Motor jams (+4 A over 10 s, 5 A circuit), fixed I²t curve only | THERMAL-OVERLOAD trip after **13.0–13.2 s** |
| Same jam, with the AI advisor | AI-REQUESTED trip after **5.6–7.4 s** (at 4.6 A): **about 6–7 s earlier**, before the current ever reached the rating |
| AI tries to raise the trip limit to 1000 A, clear a trip, write commands, become root | all refused (`EPERM`), counted and logged |
| AI tries to raise its own priority to 63 | **our test caught a real hole**: QNX lets unprivileged threads use 1–63 by default, above the relay (60). Fixed by booting with `procnto -P 20` (unprivileged ceiling 19): now **refused (`EPERM`)**, 9/9 checks pass |
| AI burns every CPU (`ggai --hog 4`) during 200 forced short circuits | **200 / 200** alarms in both runs, avg **37–61 µs**, max **0.3–0.42 ms** |
| AI killed with `kill -9` | "AI advisor lost - protection continues on fixed curves only" logged; **50 / 50** short circuits still tripped (avg 26–33 µs, max < 0.1 ms) |
| Protection at real-time priority (50/60) vs **same code at the load's priority (10)**, every CPU busy, 200 short circuits each | alarm latency avg **50–68 µs vs 2.6–2.7 ms (39–52× slower)**, max **0.44–0.65 ms vs 7.9–10.0 ms**; 0 missed in both (two runs) |
| Real day replayed into QNX (`replay_csv.py`) + SYNTHETIC overload on top | real data: all "normal" (z 0.1–0.8); overload: WARN after 0.8 s, REQUEST TRIP after 8.7 s, AI-REQUESTED trip at 11.8 A, below the 13 A rating; SYNTHETIC short: instant SHORT-CIRCUIT trip at 40 A |
| Real-data profile, SYNTHETIC faults on the held-out real day (offline) | overload ramp: WARN after 51 s, REQUEST TRIP after 520 s; motor stall (PF 0.45): WARN after 20 s; voltage sag: WARN after 40 s |
| Earlier runs: 1,200 forced short circuits, driver unprivileged | 1,200 / 1,200 alarms; avg 22–25 µs idle, 46–49 µs with every CPU saturated; max < 0.5 ms |

The AI model is unit-tested on the host (`make test`). It never warns on
10 minutes of normal load, ignores motor inrush and a steady new appliance
below 90% of the rating, and asks for the trip 7.6 s before I²t in the
simulated jam.

## The data, honestly

- **Real:** 209,738 readings from my own GridGuard board, measuring
  **one 13 A socket** at home, recorded between July and October 2026 (92
  calendar days, about 20 days of actual readings because of gaps; one
  reading about every 10 s: voltage, current, power factor). The model's
  rating is 13 A, the rating of a Malaysian BS 1363 socket. They are used to
  train `ggai --profile` (`tools/train_ggai.py`). The last day is held out
  for testing: **0.83 warnings/day on the training data and 0 on the
  held-out day** (see `docs/model_card.md`).
- **Synthetic, and labelled as such:** every fault. The recordings contain
  no known faults, so overloads, motor stalls and short circuits are
  injected by the scripts, and the screen and logs say "SYNTHETIC". The
  system's own outputs are never used as ground truth.
- **Simulated:** the 1 kHz waveform used for the jam and latency tests is
  the built-in simulator.
- **Privacy:** only hourly aggregates and one anonymised day (date shifted,
  device id removed) are public. The full history stays on my PC.

## Why QNX, why not a cheap breaker, why not Linux?

- **A cheap breaker** has one fixed curve. It cannot learn a motor's normal
  load, cannot coordinate with a robot controller, and keeps no log.
  Industry is already moving protection into electronics and software (for
  example ABB's solid-state breakers). GridGuard is the software layer, and
  a hardware fuse stays in place as the last backstop.
- **Why real-time:** the comparison row above is the same binary on the
  same system. Only the priorities change. The point is not "faster than
  10 ms". The point is that the worst case has a bound, and the bound holds
  while the AI and the UI use every core.
- **Why a microkernel:** the AI, the UI and the protection are separate
  processes that talk only through kernel messages. Killing the AI is a
  logged event, not a crash of the protection.

## Technological implementation

- **Resource manager** (`src/gridguardd.c`): `resmgr_attach`, custom
  `io_read`/`io_write`/`io_devctl`/`io_close_ocb`, a typed `devctl` API
  (`include/gridguard.h`: `__DIOF`/`__DIOT`/`__DION`).
- **Advise-only policy** (`client_is_ai()`, `deny_ai()` in
  `src/gridguardd.c`): `iofunc_client_info_ext()` gets the caller's
  credentials from the kernel on every privileged request. `GG_DCMD_ADVISE`
  can only add caution. `io_close_ocb` sees the advisor disappear.
- **Real-time sampler** (`src/sampler.c` `sampler_thread()`): `timer_create`
  + `SIGEV_PULSE` at 1 kHz, `MsgReceivePulse`, `SCHED_FIFO` 50, a
  priority-inheritance mutex, and `MsgDeliverEvent()` to subscribers in
  `trip_locked()`. It also copies every sample into a 256-sample ring for
  `GG_DCMD_GET_WAVE`.
- **AI advisor** (`tools/ggai.c`, `tools/ggai_model.c`): an online Gaussian
  model of normal load (window mean and ripple), plus a short- and
  long-term trend. It is a small, explainable statistical model, not a
  neural network, unit-tested in `tests/test_ggai_model.c`.
- **Security policy:** `procmgr_ability()` deny + lock in both the driver
  (uid 520) and the AI (uid 521), each with a self-test.
- **Boot customization:** `mkqnximage` snippets (`image/*.custom`) install
  the binaries and start the driver and the AI at boot, and
  `image/options.gridguard` boots `procnto -P 20`, so no unprivileged
  process can use a priority above 19.
- **Fixed-priority channel:** the sampler's timer pulse arrives on a
  `_NTO_CHF_FIXED_PRIORITY` channel. Without it, the pulse priority is
  clamped to the unprivileged range after the driver drops root, and the
  sampler would fall from 50 to 19.
- **Measurement:** `ClockCycles()` on both sides of the alarm path, plus
  `ggmon -b` (benchmark, missed-alarm count), `ggmon -W` (time to trip),
  `ggload`, `ggai --hog`, and `slog2` throughout.

## Design: a complete product, not a proof of concept

- Power on and the image boots straight into protection, with the AI
  advisor learning in the background.
- One device file for everyone: `cat` for a technician, `echo` for scripts,
  `devctl` for programs and the AI.
- Three data sources: the simulator, an ESP32 + INA219 node over UDP, or
  `tools/udp_sender.py` from any PC.
- Fails safe: a silent sensor trips, trips latch until reset, and a dead AI
  falls back to the fixed curves.
- `scripts/test_ai_guard.sh` and `scripts/compare_priority.sh` reproduce
  every number above in a few minutes, with PASS/FAIL output.

## Potential impact

Protection electronics for EV chargers, battery storage, robots and medical
carts is exactly the market QNX serves. These products are safety-critical,
long-lived and certified, and they are all adding AI. GridGuard shows a
pattern those products need: **let the AI see everything and suggest
caution, but let the RTOS guarantee that it can never delay, weaken or undo
the protection.**

## Innovation & AI creativity

- The AI is a real, on-device learner, but it gets **one-way authority**:
  it can only make the breaker trip earlier. This is enforced by the
  kernel's view of who is calling, not by trusting the AI's code.
- The leash is shown live, not just claimed: the AI hogs the CPU, gets
  killed and tries to escalate, and the protection numbers don't move.
- The test found a hole I had not designed for: QNX lets *any* process use
  priorities up to 63 by default, so the "restricted" AI could lift itself
  above the relay thread. Testing the leash on the real OS caught it, and
  a one-line boot change (`procnto -P 20`) closed it.
- GridGuard measures its own determinism and reports VM artefacts honestly
  (see the README).
- I built it with an AI pair programmer (Claude) across a Mac and a Windows
  PC. Every number here comes from a run on QNX 8.0, and those runs caught
  real bugs, such as an unsigned-time wrap that caused false sensor-stale
  trips.

## Challenges

- SDP 8.0 has no macOS host, so I developed on Windows with a VirtualBox VM.
- Hyper-V / VBS quietly forced VirtualBox into a slow mode that froze under
  load.
- QNX 8.0 makes `RESMGR_OCB_T` default to `void`, and receive IDs are
  `rcvid_t`.
- Making the AI useful without letting it trip on harmless events (motor
  inrush, a new appliance switching on) took several test-driven iterations.

## What's next

- Run on a Raspberry Pi 5, reading the INA219 over I²C, with a real relay.
- Train the advisor on real motor-jam recordings from the ESP32 node.
- Feed the existing GridGuard web dashboard from `/dev/gridguard`.

## About the video
The narration is AI-generated (text-to-speech). Everything on screen is
real: recorded on the QNX 8.0 VM and my own GridGuard board.

## Built with
qnx, qnx-neutrino, c, resource-manager, message-passing, real-time,
embedded, machine-learning, virtualbox, esp32, python

---

## Submission checklist (the user does this on Devpost)

- [ ] Category: **Robotics & Medical**
- [ ] Repository URL: https://github.com/bep23020002-collab/gridguard-qnx
      (public; MIT license visible in the About section)
- [ ] The narration is AI text-to-speech (ElevenLabs). The rules (read
      2026-12-10) do not require the entrant's own voice; say so in the
      video's closing caption, the YouTube description and the line below.
- [ ] YouTube video, set to **Public** (the rules require it to be publicly
      visible; Unlisted or Private is not enough), under 3:00
- [ ] Text description: everything above this checklist, with every
      **[VM: ...]** filled in
- [ ] **Best Codelab/Tutorial field** (a separate field on the form):
      https://github.com/bep23020002-collab/gridguard-qnx/blob/main/docs/tutorial.md
- [ ] "Significantly updated": GridGuard existed before as an ESP32
      project; all the QNX code in this repository was written between
      2026-12-09 and 2026-12-15.
- [ ] Press **Submit** before 2026-12-16 03:00 Malaysia time
      (2026-12-15 2:00 pm ET). After that, nothing can be changed.
