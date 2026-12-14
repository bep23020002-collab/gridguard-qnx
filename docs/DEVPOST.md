# GridGuard: robot motor power protection with an AI that QNX keeps on a leash

**Category:** Robotics & Medical
**Tagline:** Trips a jamming robot motor seconds before the fixed thermal
curve, and QNX makes sure the AI can only make it stop sooner, never later.

**When a robot's motor jams, who cuts the power within 1 ms, and makes
sure the AI can't stop it?**

When a hospital delivery robot's wheel jams on a door threshold, its motor
current creeps up. GridGuard's fixed thermal curve cuts the power after
about 13 s; its on-device AI advisor asks for the trip after about 6 s,
while the current is still below the rating. On
QNX 8.0 the AI can only add caution: every attempt to raise a limit, clear
a trip or raise its own priority is refused, and GridGuard met its own
relay deadline in 200 of 200 forced short circuits while the AI burned
every CPU core.

**Most safety gates check the AI's commands. GridGuard checks the current.**
A jammed motor draws current whatever the software commanded, so GridGuard
still trips when the controller and the AI are both wrong. In a live test
on 230 V, my own GridGuard board streamed its real current into QNX, and
when QNX tripped, the board's relay cut the load.

| What is real | What stands in |
|---|---|
| QNX 8.0 (in a VM), all driver, AI and test code, every number in the tables below | a robot motor: simulated in the jam tests; a desk fan in the live test |
| 230 V current from my GridGuard board (ESP32 + PZEM-004T), 3 months of its readings | the live-test rating, lowered to 0.165 A so the fan's top speed counts as an overload |
| the live trip: QNX decides, the board's relay opens, the fan stops | the path to the relay: QNX VM → Windows UDP relay → Wi-Fi → ESP32, about 2 s end to end, not a timing claim |

## The problem

When a robot joint, a delivery robot's or AMR's drive, or a medical cart's
motor starts to jam, its current creeps up. The power has to be cut before the windings
and wiring overheat, and a short circuit has to be cut at once. That
decision is moving from bimetal strips into software, on the same CPU as
the robot's UI, networking and, more and more, AI. Two things can then go
wrong:

1. **The protection waits behind everything else.** A busy UI or AI model
   delays the trip.
2. **The AI gets its hands on a safety function.** A model that can change
   a trip limit or clear a fault can get it wrong, or be hijacked.

> "Yes, a motor can overheat or burn out due to mechanical jamming or overloading. If the protection doesn't work fast enough, the winding can get damaged, resulting in motor repair or replacement and production downtime."
>
> "Not always. A normal circuit breaker may not trip fast enough during a motor jam. It depends on its trip characteristics and rating. A dedicated motor protection relay or overload protection is better for protecting the motor."
>
> *An Associate Professor at UTS (University of Technology Sarawak), asked whether motors jam or burn out, and whether a normal circuit breaker trips in time*

## What a robot needs, and what GridGuard does

| A robot needs | GridGuard on QNX 8.0 does |
|---|---|
| an **emergency stop** that the rest of the software cannot delay | the relay thread runs **within 1 ms** of a detected short circuit: 200 / 200 while the AI hogs every CPU |
| to **stop a stalling motor** before its windings overheat | the AI spots the jam and asks for the trip about **7 s before** the fixed thermal curve (simulator: 5.8 s vs about 13 s) |
| an **AI that can never switch the safety function off** | only root and allowlisted uids may change a limit or clear a trip; the AI's attempts get `EPERM` and are logged; if the AI dies, the fixed curves carry on |
| to **cut real power**, not just show a state | live test: my GridGuard board streams real 230 V readings into QNX; QNX trips on its thermal curve and `gridguardd -T` sends OPEN; the board's relay cuts a fan about 2 s later (rating lowered to 0.165 A for the demo; see [Live trip](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/results/live_trip/README.md)) |

Tripping below the rating does not mean nuisance trips: the AI asks for a
trip only when the current is abnormal for this load **and still rising**.
In the unit tests, 10 minutes of normal load, a 200 ms motor inrush and an
appliance switching on produced **no trip request**. Against a standard
IEC class-10 motor-protection curve, the same simulated jam is tripped by
the AI after **5.4 s** instead of **294.8 s**.

## What I built

**GridGuard for QNX** is a power-protection driver for QNX 8.0 with an AI
advisor that **can make the breaker more careful but never less safe**.

- `gridguardd` is a QNX **resource manager** that exposes the circuit as
  `/dev/gridguard`. A `SCHED_FIFO` sampler, woken 1,000 times a second by a
  kernel timer pulse, trips on three fixed curves: instantaneous short
  circuit, inverse-time I²t overload, and a silent sensor. Trip alarms reach
  the relay thread through kernel message passing, with no polling.
- `ggai` is the **AI advisor**, with two small, explainable models:
  - a **fast model** that learns this load's normal 1 kHz current in its
    first 5 s and spots a motor that is starting to jam (current abnormal for
    this load and still rising). The jam tests use the built-in simulator;
  - a **slow profile model** trained offline on **209,738 real readings
    from my own GridGuard board** (recorded July–October 2026, about 20 days
    of actual data, one reading every 10 s), which flags a reading that is
    unusual for that time of day.

  Either way, it can only send **WARN** or **REQUEST TRIP**.
- **QNX keeps the AI on a leash:**
  - The driver asks the kernel who is calling. Only root and allowlisted
    uids may change limits, reset or send commands; the AI, and any other
    process, gets `EPERM`, and every refusal is logged.
  - The AI runs at priority 8 with every `procmgr` ability locked, and the
    boot image caps every unprivileged process at priority 19. The
    protection runs at 50 and 60.
  - If the AI crashes, even with `kill -9`, the kernel closes its
    connection. The driver logs "AI advisor lost" and keeps protecting on
    the fixed curves.
- It boots straight into protection from a customised QNX image, and the
  driver itself runs unprivileged.

## Built during the submission period (2 Nov–15 Dec 2026)

GridGuard existed before the hackathon as ESP32 firmware (INA219/PZEM
current sensing) and a web dashboard; neither is part of this repository.
**Everything in the repository was written during the submission period,
in practice between 9 and 15 Dec:** the QNX
resource manager and sampler, the advise-only privilege model, the AI
advisor and its training pipeline (trained on data recorded earlier by the
ESP32 board), the boot image, the replay tool, all tests and the codelab.

## Results (QNX 8.0.0 x86_64 in VirtualBox, 2 vCPU)

The QNX licence (section 4.6(i)) does not allow publishing performance
measurements of QNX itself. So results are reported as **GridGuard's own
deadlines met or missed**: the relay thread must be running **within 1 ms**
of the fault being detected, and **within 10 ms** of the fault itself (half
a 50 Hz cycle).

| Test | Result |
|---|---|
| Earlier runs: 1,200 forced short circuits (three runs, one with the driver unprivileged), idle and with every CPU busy | **1,200 / 1,200** alarms delivered; slowest relay wake-up inside the 1 ms deadline in every run |
| Simulated motor jam (+4 A over 10 s, 5 A circuit), fixed I²t curve only | trips after **13.0–13.5 s** |
| Same jam, with the AI advisor (fast model) | AI-requested trip after **5.5–7.4 s** (seven runs), each time **5.8–7.7 s before** the fixed curve (about 7 s) |
| AI tries to raise the trip limit to 1000 A, clear a trip, write commands, become root, raise its priority to 63 | **all refused** (`EPERM`): 3 by the driver, 2 by the kernel; counted and logged |
| The same from a process under another uid (600): commands are an allowlist (root and `-C` uids), not a denylist of the AI | **all refused**, logged; the web panel (allowed with `-C 522`) can still reset |
| AI burns every CPU (`ggai --hog 4`), 200 forced short circuits | **200 / 200** alarms, 1 ms deadline met **200 / 200** |
| AI killed with `kill -9` | "AI advisor lost" logged; **50 / 50** short circuits still tripped, 1 ms deadline met 50 / 50 |
| Same simulated jam against a **standard IEC class-10 motor-protection curve** (`-c class10`) | class-10 curve alone: **294.8 s**; with the AI: **5.4 s** |
| Kernel trace (tracelogger) while the AI hogs every CPU | the AI's thread goes READY, GridGuard's relay thread RUNS; 5 / 5 deadlines met |
| Same code with the protection at the load's priority (10) instead of 50/60, every CPU busy | 1 ms deadline met only **35–40 / 200** times (10 ms deadline: 191–195 / 200), instead of 200 / 200 for both |
| **Live:** my board's real 230 V readings streamed into QNX, a fan as the load, rating lowered to 0.165 A for the demo, `gridguardd -T` | fan switched to high (0.186 A): QNX tripped on its thermal curve 1.3 s later, sent OPEN, and the board's contactor cut the fan; current 0 about 2.2 s after the trip (meter refresh included) |
| One real day from my board replayed into QNX at 60×, SYNTHETIC overload on top | real data judged normal; the AI asked for the trip at 11.8 A, before the 13 A rating; a SYNTHETIC short tripped at once |
| Soak test: 3 phases per cycle (idle / every CPU busy / AI hogging every CPU), AI killed and restarted every cycle | 8 h overnight: 846,000 forced short circuits, **11 alarms missing** (about 1 in 77,000), 10 ms deadline met 845,988; 2 h rerun with miss diagnostics: 207,000, **0 missing**, 10 ms deadline met **207,000 / 207,000**; 8 h with miss diagnostics: 828,000, **0 missing**, 10 ms deadline met **828,000 / 828,000**. Same driver code in all three runs; the cause of the first night's 11 misses is not yet found. Details and logs: `docs/SOAK.md` |

**Why trip below the rating?** The AI asks for a trip only when the
current is abnormal for this load *and* still rising, which is the
signature of a developing stall. A steady new load below 90 % of the
rating, normal load and motor inrush only get a warning or nothing
(`make test`, R17 in `docs/EVIDENCE.md`). A sudden jump to 94 % of rating
is treated as a jam on purpose.

The tests are scripts in the repository (`scripts/test_ai_guard.sh`: 13 / 13
PASS; `scripts/test_tripout.sh`: 5 / 5 PASS; `scripts/compare_priority.sh`) and print PASS/FAIL, so anyone with
the free QNX licence can reproduce them.

**A hardening step the tests found.** The first escalation run showed my
design was incomplete: dropping root and locking every ability still lets a
process pick any priority in the unprivileged range, which QNX documents as
1–63 by default. So the AI could rise above the relay (60). The boot image
now starts `procnto -P 20`, which caps unprivileged processes at 19. Then I
found that this also pulled my sampler's timer pulse down to 19 after the
driver dropped root, so the sampler now uses a `_NTO_CHF_FIXED_PRIORITY`
channel to keep its 50.

## The data, honestly

- **Real:** 209,738 readings from my own GridGuard board, measuring **one
  13 A socket** at home, recorded between July and October 2026 (92 calendar
  days, about 20 days of actual readings because of gaps; one reading about
  every 10 s: voltage, current, power factor). They train `ggai --profile`.
  The last day is held out: **0.83 warnings/day** on the training data and
  **0** on the held-out day (`docs/model_card.md`).
- **Synthetic, and labelled as such:** every fault. The recordings contain
  no known faults, so the overloads, motor stalls and short circuits are
  injected by the scripts, and the screen and logs say "SYNTHETIC".
- **Simulated:** the 1 kHz motor-jam and short-circuit tests use the
  built-in simulator.
- **Replay speed:** the real-data replay runs at 60×, so 1 s on screen is
  1 min of recorded time. Offline, on the held-out day, the synthetic
  overload is flagged after 51 s and tripped after 520 s of recorded time.
- **Standard comparison:** besides the short demo curve, GridGuard has an
  IEC 60947-4-1 class-10-style curve (`-c class10`) whose limits are checked
  by unit tests; against it the AI is almost five minutes earlier.
- **The I²t curve** uses deliberately short demo constants (6 A on a 5 A
  circuit trips in seconds). A real motor-protection relay allows longer at
  small overloads; both the curve and the AI's lead over it scale with the
  settings.
- **Privacy:** only hourly aggregates and one anonymised day are public.

## Why QNX, why not a cheap breaker, why not Linux?

- **A breaker or a fixed relay** has one curve. It cannot learn what normal
  looks like for this motor, cannot work with a robot controller, and keeps
  no log. GridGuard is the software layer; a fuse stays in place as the
  last backstop.
- **Real-time priorities:** with the same binary, only the priorities
  decide whether GridGuard meets its deadline under load (table above).
- **Microkernel isolation:** the AI, the UI and the protection are separate
  processes that talk only through kernel messages. Killing the AI is a
  logged event, not an outage.
- **Access control in the OS, not in the AI:** who may do what is decided
  by the kernel's view of the caller and by locked abilities, not by
  trusting the AI's code.

## Evidence

Every claim above maps to a file, a function, a test and the line the test
prints: see [`docs/EVIDENCE.md`](https://github.com/bep23020002-collab/gridguard-qnx/blob/main/docs/EVIDENCE.md).

## Technological implementation

- **Resource manager** (`src/gridguardd.c`): `resmgr_attach`, custom
  `io_read`/`io_write`/`io_devctl`/`io_close_ocb`, a typed `devctl` API
  (`include/gridguard.h`).
- **Allowlist + advise-only policy** (`check_control()`, `deny_ai()`):
  `iofunc_client_info_ext()` on every request that could change the
  protection; only root and `-C` uids pass, so the AI and any other
  process are refused. `GG_DCMD_ADVISE`
  can only add caution, and `io_close_ocb` notices when the advisor dies.
- **Real-time sampler** (`src/sampler.c` `sampler_thread()`): `timer_create`
  + `SIGEV_PULSE`, `MsgReceivePulse` on a `_NTO_CHF_FIXED_PRIORITY` channel,
  `SCHED_FIFO` 50, a priority-inheritance mutex, and `MsgDeliverEvent()` to
  subscribers.
- **AI advisor** (`tools/ggai.c`, `tools/ggai_model.c`): a fast model on the
  1 kHz waveform, plus `--profile` trained offline on the real recordings
  (`tools/train_ggai.py`). Both are small, explainable statistical models
  (robust z-scores against a learned envelope, plus a trend); they are not
  neural networks. A C/Python parity test shows 0 mismatches on 8,201
  vectors.
- **Least privilege:** `procmgr_ability()` deny + lock in the driver (uid
  520) and the AI (uid 521), each with a self-test.
- **Boot customization:** `mkqnximage` snippets install and start
  everything, and `image/options.gridguard` sets `procnto -P 20`.
- **Deadline checking:** `ClockCycles()` on both sides of the alarm path;
  `ggmon` counts deadlines met and missed. Everything is logged to `slog2`.

## Design: a complete product, not a proof of concept

- Power on and the image boots straight into protection, with the AI
  advisor and a **web panel** running: relay state, live bars, the AI's
  status and refusals, and buttons to simulate a jam, a short circuit or
  a reset.
- One device file for everyone: `cat` for a technician, `echo` for scripts,
  `devctl` for programs and the AI.
- Data can come from the simulator, an ESP32 + INA219 node over UDP, or a
  replay of real recordings.
- It fails safe: a silent sensor trips, trips latch until reset, and a dead
  AI falls back to the fixed curves.
- Every claim above is reproducible with a script that prints PASS/FAIL.

## Where it fits, and where it doesn't

GridGuard is for machines where **cutting the power is the safe state**: a
hospital delivery robot, a warehouse AMR, a cobot joint, a conveyor, a
medical cart's motor. It is **not** meant for life-support equipment such
as ventilators or oxygen concentrators, where an unwanted trip is itself
the hazard, and a nuisance trip is exactly the worst thing a wrong AI
advisor can cause here.

**It watches the power, not the commands.** Most robot safety monitors sit
between the AI and the motor and check *commands*. When a motor jams, the
current rises whatever the software commanded. GridGuard measures the
current itself, so it still protects when the controller and the AI are
both wrong. It is the layer underneath a command-checking safety monitor,
not a replacement for one.

In machine-safety terms, a GridGuard trip is a removal of power, like a
stop category 0 in IEC 60204-1, and the AI advisor sits outside the safety
function: it can only request that stop, never prevent it. A certified
product would still need a hardware-rated breaker or contactor and an
assessment against standards such as ISO 13849 (for an AMR, also
ISO 3691-4). GridGuard does not claim any certification; its design keeps
the part that would need certifying small and fixed.

## Potential impact

Motor and power protection in robots, AMRs, medical carts and pumps, and
EV chargers is exactly the market QNX serves. These products are
safety-critical, long-lived and certified, and they are all adding AI.
GridGuard shows a pattern they need: **the AI may see everything and
suggest caution, but the RTOS guarantees it can never delay, weaken or undo
the protection.** That keeps the safety function small and fixed, which is
the part a certification effort has to cover, while the AI stays outside it
and can change.

## Innovation & AI creativity

- The AI learns on the device (the fast model) and from 209,738 of my own
  real readings (the profile model), but it gets **one-way authority**: it can only make the breaker trip
  earlier. The kernel's view of who is calling enforces that, so nothing
  depends on trusting the AI's code.
- The leash is tested live, not just claimed: the AI hogs the CPU, gets
  killed and tries to escalate, and the protection still meets its
  deadlines.
- Testing on the real OS found a gap in my own design (the unprivileged
  priority range), and I closed it with QNX's own boot options.

## Challenges

- SDP 8.0 has no macOS host, so I developed on Windows with a VirtualBox VM.
  Hyper-V/VBS quietly forced VirtualBox into a slow mode until I turned them
  off.
- QNX 8.0 details: `RESMGR_OCB_T` defaults to `void`, receive IDs are
  `rcvid_t`, and an unprivileged process's pulse priorities are capped
  unless the channel uses a fixed priority.
- Making the AI useful without nuisance trips (motor inrush, an appliance
  switching on) took several test-driven iterations.

## What's next

- Run on a Raspberry Pi 5, reading the sensor over I²C, with a real relay.
- Record real motor-jam data on a bench and train on it.
- Move the advise-only rules into a QNX security policy (secpol) as well.
- Show `/dev/gridguard` in the existing GridGuard web dashboard.

## Disclosures

- **QNX licence 4.6(i):** following the organisers' guidance, this entry
  publishes only results of GridGuard's own software: its deadlines met or
  missed, pass/fail counts, and when its own model asks for a trip. No
  timing of QNX itself, and no comparison with another OS.
- **AI coding assistant:** I built this with Claude as a pair programmer
  (allowed per the organisers on the forum). Every result comes from a run
  on QNX 8.0.
- **Video:** the narration is AI text-to-speech. All terminal and web
  panel footage is real, recorded on the QNX 8.0 VM; the board clips (my
  own GridGuard board, and the live trip filmed on my phone) are real; the
  slides are diagrams. In the live trip the rating was lowered to 0.165 A
  so a desk fan's top speed counts as an overload.

## Built with

qnx, qnx-neutrino, c, resource-manager, message-passing, real-time,
embedded, machine-learning, python, esp32, virtualbox
