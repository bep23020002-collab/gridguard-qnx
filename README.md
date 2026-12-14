# GridGuard for QNX: robot motor power protection with an AI that QNX keeps on a leash

**When a robot's motor jams, who cuts the power within 1 ms, and makes
sure the AI can't stop it?**

**Demo video (2:59): https://youtu.be/dhelz_nxLhI** · Devpost: https://devpost.com/software/gridguard-for-qnx

![GridGuard: 200/200 relay deadlines met while the AI hogs every CPU; the AI trips a jamming motor about 7 s earlier; 5/5 AI escalation attempts refused](docs/gallery/01-cover.png)

![The ggweb panel served from QNX 8.0: a simulated motor jam; the AI asks for the trip at 4.54 A, below the 5 A rating; then, with the AI killed, a short circuit still trips at once](docs/img/web-panel.gif)

*Recorded from `ggweb` on the QNX 8.0 VM (`tools/web_capture.py`): a simulated jam, the AI-requested trip, then the AI killed and a short circuit still tripping.*

![Live on 230 V: a desk fan on my GridGuard board; QNX trips 1.3 s after the fan goes to high, sends OPEN, and the board's contactor cuts the fan](docs/gallery/devpost/03b-live-trip.png)

*Live on real 230 V: my GridGuard board streams its readings into QNX; when QNX trips, the board's contactor cuts the fan (rating lowered for the demo; [details](#live-trip-qnx-opens-a-real-relay)).*

| A robot needs | GridGuard on QNX 8.0 does |
|---|---|
| an **emergency stop** that the rest of the software cannot delay | the relay thread runs **within 1 ms** of a detected short circuit: 200 / 200 while the AI hogs every CPU |
| to **stop a stalling motor** before its windings overheat | the AI spots the jam and asks for the trip about **7 s before** the fixed thermal curve (simulator: 5.8 s vs about 13 s) |
| an **AI that can never switch the safety function off** | only root and allowlisted uids may change a limit or clear a trip; the AI's attempts get `EPERM` and are logged; if the AI dies, the fixed curves carry on |
| to **cut real power**, not just show a state | live test: my GridGuard board streams real 230 V readings into QNX; QNX trips on its thermal curve and `gridguardd -T` sends OPEN; the board's relay cuts a fan about 2 s later (rating lowered to 0.165 A for the demo; see [Live trip](#live-trip-qnx-opens-a-real-relay)) |

**Problem.** When a robot joint, a mobile robot's drive or a medical
cart's motor starts to jam, the current creeps up and the power must be
cut before wiring and windings overheat. That decision increasingly runs in
software, on the same CPU as the robot's UI, networking and now AI. If the
protection waits behind them, or if the AI gets to change a trip limit, the
device is less safe than the bimetal strip it replaced.

> "Yes, a motor can overheat or burn out due to mechanical jamming or overloading. If the protection doesn't work fast enough, the winding can get damaged, resulting in motor repair or replacement and production downtime."
>
> "Not always. A normal circuit breaker may not trip fast enough during a motor jam. It depends on its trip characteristics and rating. A dedicated motor protection relay or overload protection is better for protecting the motor."
>
> *An Associate Professor at UTS (University of Technology Sarawak), asked whether motors jam or burn out, and whether a normal circuit breaker trips in time*

**What I built.** A motor power-protection layer for **QNX 8.0**. It runs as a user-space **resource manager** that exposes the
circuit as `/dev/gridguard`, samples at 1 kHz from a kernel timer pulse, and
pushes trip alarms to the relay controller through **kernel message
passing**. The alarm path never polls. The driver starts at boot from a
customised QNX image, then drops to an unprivileged user with every
`procmgr` ability locked.

Next to it runs **`ggai`, an on-device AI advisor** with two small models:
a fast one that learns this load's normal 1 kHz current in its first 5 s
and spots a jamming motor seconds before the fixed thermal curve would
(shown on the built-in simulator), and a slow one trained offline on about
20 days of real readings (recorded over three months) from my own GridGuard board, which flags a 10 s
reading that is unusual for that time of day. It also runs on real
current: GridGuard started as my ESP32 final-year project, that board has
measured a socket in my home since July, and in a live test it streamed its
readings into QNX and opened its own relay when QNX tripped
([Live trip](#live-trip-qnx-opens-a-real-relay)). QNX keeps the AI on a leash: it
may only **WARN** or **REQUEST a trip**, never raise a limit or clear a
fault, and its crash or CPU hogging doesn't make the protection miss its
deadlines (see [AI on a leash](#ai-on-a-leash)).

**Result on QNX 8.0:** with the driver unprivileged and every CPU busy,
GridGuard met its own deadline of having the relay thread running **within
1 ms of detecting a fault** in **200 of 200** forced short circuits, also
while the AI was hogging every CPU, and in 50 of 50 after the AI was killed.
With the protection lowered to the background load's priority, the same code
met it only 35–40 times in 200 (see [Results](#results)).

**Built during the submission period (2 Nov–15 Dec 2026; in practice all of
it between 9 and 15 Dec):** everything in this repository. Before the hackathon GridGuard was ESP32 firmware and a web
dashboard (not included); the QNX driver, the AI advisor, the privilege
model, the boot image, the training pipeline and all tests are new.

```
 ESP32 + PZEM-004T ─UDP┐                          QNX 8.0 target
 (or tools/udp_sender) │   ┌──────── gridguardd (resource manager, uid 520) ─────┐
 or built-in sim       └──►│ gg-udp thread ─► latest V,I (+ stale watchdog)       │
                           │                    │                                │
                           │ kernel timer ──pulse──► gg-sampler  SCHED_FIFO 50   │
                           │  (1 kHz)               ├ instant trip  I > 15 A     │
                           │                        ├ I²t thermal trip           │
                           │                        ├ sensor-silent trip         │
                           │                        └ MsgDeliverEvent() ────┐    │
                           │ /dev/gridguard  read / write / devctl          │    │
                           └────────▲───────────────────────────────────────┼────┘
                                    │ open/devctl                    pulse  │
                cat, echo, ggmon ───┘        ggmon relay thread SCHED_FIFO 60 ◄┘
```

## Why this needs a real-time OS

* The sampler is a `SCHED_FIFO` thread woken by a kernel timer **pulse**, so
  it preempts all lower-priority work at once.
* The alarm is a **pulse delivered by the kernel** straight to the relay
  thread, which runs at the priority it asked for in its `sigevent`.
* The driver is an ordinary process (microkernel). A bug in it cannot
  corrupt the kernel, and a crashed dashboard cannot stop the protection.
* `ggmon -b` checks GridGuard's own deadlines (met / missed) while
  `ggload` saturates every CPU (see [Results](#results)).

## AI on a leash

| The AI advisor (`ggai`) can | It can never |
|---|---|
| read status and the last 256 samples (`GG_DCMD_GET_STATUS`, `GG_DCMD_GET_WAVE`) | raise a limit (`GG_DCMD_SET_LIMITS`) → `EPERM` |
| send **WARN** or **REQUEST TRIP** (`GG_DCMD_ADVISE`) | clear a trip (`GG_DCMD_RESET`) → `EPERM` |
| subscribe to trip alarms | send text commands (`write()`) → `EPERM` |
| use idle CPU at priority 8 | delay the sampler (50) or the relay (60) |
| | become root or raise its priority (abilities locked) |

How it is enforced:

* **Who is calling is asked from the kernel**, not taken from the
  message: `check_control()` in [`src/gridguardd.c`](src/gridguardd.c) calls
  `iofunc_client_info_ext()` on every request that could change the
  protection (limits, reset, text commands).
* **An allowlist, not a denylist.** Only root and the uids given with `-C`
  may change the protection. The boot image allows only the web panel
  (`-C 522`). Every other uid gets `EPERM`, not just the AI: a rogue
  process under any other uid is refused the same way. The AI's uid
  (`-A`, default 521) is refused even if listed. Refusals of the AI are
  counted in the status. Every refusal is logged to `slog2` as `DENIED`.
  If the kernel call fails, the request is refused (fail closed).
  `/dev/gridguard` stays mode 0666, so any program can read the status and
  subscribe to alarms; the check is per request, on the caller's
  credentials.
* **Five escalation attempts, two guards.** `ggai --try-escalate` makes
  five attempts:
  * `SET_LIMITS`, `RESET` and a `write()` command are refused by
    `gridguardd`. These are the three the driver counts and logs.
  * `setuid(0)` and raising its own priority to 63 are refused by the
    kernel, because of the locked abilities and `procnto -P 20`.
  So "5 / 5 refused" means 3 refused by the driver and 2 by the kernel.
* **Advice can only add caution.** `GG_DCMD_ADVISE` has no field that could
  delay, raise or clear anything. The worst a wrong or hijacked AI can do
  is a nuisance trip.
* **Crash = logged fallback.** The kernel closes every connection of a dead
  process, even after `kill -9`. `io_close_ocb` sees the advisor's
  connection go and logs `AI advisor lost - protection continues on fixed
  curves only`. An advisor that stays silent for 2 s is shown as OFFLINE.
* **Scheduling and privileges:** `ggai` lowers itself to `SCHED_RR` 8, then
  switches to uid 521 and denies + locks every `procmgr` ability.

The model ([`tools/ggai_model.c`](tools/ggai_model.c)) is deliberately
small and explainable. It is an online Gaussian model of the window mean
and ripple, learned on the device in the first 5 s, plus a short- and
long-term trend. It warns when the load is abnormal for this circuit. It
asks for a trip only when the load is abnormal, still rising, and already
at ≥ 90 % of the rating: a *developing stall*. Host unit tests
([`tests/test_ggai_model.c`](tests/test_ggai_model.c), `make test`) replay
the simulator's load against the driver's own I²t rule:

| Scenario | AI | Fixed curves |
|---|---|---|
| 10 min normal load | no warning (max score 1.5) | no trip |
| motor jams, +4 A over 10 s | warns at 4.2 s, **requests trip at 5.8 s** | I²t trip at 13.4 s (**7.6 s later**; host unit test, not the QNX runs) |
| slow jam, +4 A over 30 s | requests trip at 16.1 s | I²t at 30.8 s |
| appliance switches on (→ 3.5 A or 4.0 A, steady) | warning only | no trip |
| sudden jump to 4.7 A (94 % of rating) | requests trip (jam signature, by design) | no trip |
| 200 ms motor inrush | nothing | nothing |
| 50 ms short circuit | not needed | instant trip |

### Real-data mode (`ggai --profile`)

The advisor has a second model for **real recordings from GridGuard
boards** (one reading about every 10 s: V, I, PF). It is trained offline
with [`tools/train_ggai.py`](tools/train_ggai.py) (standard-library
Python), and compiled into `ggai` as
[`tools/ggai_profile.h`](tools/ggai_profile.h). It learns, per hour of
the day, what the 5-minute mean current normally looks like, plus baselines
for the voltage and the power factor. It flags slow, subtle problems. Fast
faults stay with the 1 kHz fixed curves. Real days can be replayed into
QNX over the UDP feed with [`tools/replay_csv.py`](tools/replay_csv.py),
optionally with clearly labelled synthetic faults on top. See
[`docs/TRAINING.md`](docs/TRAINING.md) and the generated
[`docs/model_card.md`](docs/model_card.md) for what it was trained on and
how it was tested. Only aggregates and one anonymised day
([`data_sample/`](data_sample)) are published. `make test` checks that the
C model on QNX matches the Python one reading by reading.

On the target, [`scripts/test_ai_guard.sh`](scripts/test_ai_guard.sh)
checks all of this with PASS/FAIL output: escalation is refused, the AI
trips the jam earlier than I²t, `ggai --hog 4` doesn't cost a single alarm,
and `kill -9` is logged while protection continues.

## What you get

* **Boots straight into protection:** `scripts/mkimage.sh` builds a QNX 8.0
  image where `gridguardd` starts at boot, so no login is needed.
* **One device file for everything:** `cat /dev/gridguard` for a status
  snapshot, `echo "reset" > /dev/gridguard` for commands, and a typed
  `devctl()` API for programs.
* **Three protection curves**, like a real miniature circuit breaker:
  instantaneous (short circuit), inverse-time I²t (thermal overload), and a
  fail-safe trip when the sensor goes silent.
* **Three data sources:** the built-in simulator, UDP from the original
  ESP32 + INA219 node, or `tools/udp_sender.py` on any PC (Windows, Linux,
  macOS) to replay overload, short-circuit and sensor-loss scenarios.
* **A web panel served from QNX:** `ggweb` (port 8080, its own uid 522,
  abilities locked) shows the relay, current and thermal bars, the AI's
  status and refusals, and has buttons to simulate a jam, a short circuit
  and a reset. The buttons send the same text commands as `echo`, so the
  driver's rules apply to them too.
* **A breaker panel:** `ggpanel` shows the relay (closed / open), current
  and thermal-budget bars, the AI's status and what it says, how many of its
  privileged requests were refused, and the last trip. It only reads
  `/dev/gridguard` and needs no privileges.
* **Tools:** `ggmon` (live monitor, relay controller, deadline benchmark),
  `ggload` (CPU stress), `scripts/demo.sh` and `scripts/record_demo.sh`.

## QNX-specific technology used (where to look)

| QNX feature | File / function |
|---|---|
| **Resource manager** (`resmgr_attach`, `iofunc_*`, `dispatch_*`) registers `/dev/gridguard` | [`src/gridguardd.c`](src/gridguardd.c) `main()` |
| Custom `io_read` / `io_write` / `io_devctl` / `io_close_ocb` handlers, `MsgReply`, `resmgr_msgget`, `_RESMGR_PTR` | [`src/gridguardd.c`](src/gridguardd.c) |
| Custom `devctl()` API built with `__DIOF` / `__DIOT` / `__DION` | [`include/gridguard.h`](include/gridguard.h) |
| **Message passing:** periodic `timer_create()` delivering a **pulse** to a private channel, `MsgReceivePulse()` | [`src/sampler.c`](src/sampler.c) `sampler_thread()` |
| Server→client notification with `MsgDeliverEvent()` | [`src/sampler.c`](src/sampler.c) `trip_locked()` |
| Client-side **registered events** (`SIGEV_PULSE_INIT`, `MsgRegisterEvent`) | [`tools/ggmon.c`](tools/ggmon.c) `main()` |
| **Real-time services:** `SCHED_FIFO` priorities, priority-inheritance mutex, `TimerTimeout()` | [`src/sampler.c`](src/sampler.c) `gg_sampler_start()`, [`src/gridguardd.c`](src/gridguardd.c) `main()`, [`tools/ggmon.c`](tools/ggmon.c) |
| `ClockCycles()` + `SYSPAGE_ENTRY(qtime)` to check GridGuard's own deadlines (met / missed) | [`src/sampler.c`](src/sampler.c), [`tools/ggmon.c`](tools/ggmon.c) |
| **Least privilege:** `procmgr_ability()` deny + lock of every ability, switch to an unprivileged uid | [`src/gridguardd.c`](src/gridguardd.c) `drop_privileges()` |
| **Startup / boot customization:** `mkqnximage` snippets put the binaries in `/system/bin`, start the driver and the AI at boot, and boot `procnto -P 20` (unprivileged priorities ≤ 19) | [`image/system_files.custom`](image/system_files.custom), [`image/post_start.custom`](image/post_start.custom), [`image/options.gridguard`](image/options.gridguard), [`scripts/mkimage.sh`](scripts/mkimage.sh) |
| **Fixed-priority channel** (`_NTO_CHF_FIXED_PRIORITY`): the sampler keeps priority 50 after the driver drops root, instead of inheriting a clamped pulse priority | [`src/sampler.c`](src/sampler.c) `sampler_thread()` |
| **Per-client security check:** `iofunc_client_info_ext()` gets the caller's uid from the kernel; only root and `-C` uids may change the protection (allowlist); the AI is advise-only | [`src/gridguardd.c`](src/gridguardd.c) `check_control()`, `deny_ai()`, `io_devctl()` |
| **Client-death notification:** the kernel closes a dead process's connections, and `io_close_ocb` turns that into "AI advisor lost" | [`src/gridguardd.c`](src/gridguardd.c) `io_close_ocb()` |
| **Microkernel isolation:** driver, AI advisor, relay client and load are separate processes talking only through messages | whole design |
| System logger `slog2` (`slog2_register`, `slog2f`) | [`src/gridguardd.c`](src/gridguardd.c) `log_init()` |

## Least privilege

A protection device is a safety component, so it should hold as little
power as possible. `gridguardd` needs root for exactly two things:
attaching `/dev/gridguard` (`PROCMGR_AID_PATHSPACE`) and creating its
`SCHED_FIFO` sampler (`PROCMGR_AID_PRIORITY`). Right after both are done,
`drop_privileges()`:

1. switches to the user given with `-U uid:gid` or `-U name` (the boot image
   uses `-U 520:520`),
2. calls `procmgr_ability()` to **deny and lock every ability** in both the
   root and non-root domains, so even a compromised driver cannot get root
   back, spawn programs, map physical memory or take over other paths,
3. proves it with a self-test: `setuid(0)` and raising its priority to 254
   must both fail with `EPERM`. The result goes to `slog2` and stdout, and
   the driver refuses to start if either test passes.

On the boot image, `pidin -p gridguardd -f aUN` shows the driver running as
uid 520, and `slog2info -b gridguard` records the self-test:
`privileges dropped: uid=520 gid=520, all abilities denied+locked; self-test
setuid(0) -> Operation not permitted, prio 254 -> Operation not permitted`.

Alarms, `devctl`, reads and writes all keep working unprivileged, because
the threads and the path were set up before the drop. Run with `-R` to keep
root, for debugging only. Without `-U` the driver stays uid 0 but still
denies and locks every ability.

## Boot-time start

`scripts/mkimage.sh` builds the project, copies the binaries and three
`mkqnximage` files into a VM folder, and builds a VirtualBox image:

* [`image/system_files.custom`](image/system_files.custom) installs
  `gridguardd`, `ggmon`, `ggload` and `ggai` into `/system/bin`.
* [`image/post_start.custom`](image/post_start.custom) starts
  `gridguardd -s sim -U 520:520`, waits for `/dev/gridguard`, then starts
  the AI advisor `ggai -U 521:521`.
* [`image/options.gridguard`](image/options.gridguard) boots `procnto -P 20`,
  so no unprivileged process can use a priority above 19.

![QNX 8.0 boot console: Starting gridguardd (/dev/gridguard)](docs/img/03-boot-gridguardd.png)

## Repository layout

```
include/gridguard.h        public devctl API shared by driver and clients
src/gridguardd.c           resource manager: handlers, main, drop_privileges()
src/sampler.c              1 kHz real-time protection thread, trip + alarm
src/sources.c              data sources: built-in simulator, UDP (ESP32)
tools/ggmon.c              live monitor, relay controller, latency benchmark
tools/ggload.c             CPU hog to stress the scheduler
tools/ggpanel.c            full-screen breaker panel (read-only)
tools/ggai.c               AI advisor (advise-only, priority 8, uid 521)
tools/ggai_model.[ch]      its small on-device model (portable C)
tests/test_ggai_model.c    host unit tests for the model (make test)
tools/train_ggai.py        train the real-data profile (stdlib Python)
tools/ggai_profile.h       generated profile compiled into ggai
tools/replay_csv.py        replay dashboard CSV exports into QNX over UDP
tools/udp_relay.py         Windows host: board UDP -> QNX VM, and OPEN back to the board (-T)
tests/test_ggai_profile.c  C vs Python parity test for the profile
docs/TRAINING.md           how to train on real data (Windows steps)
scripts/test_ai_guard.sh   on-target acceptance test for the AI leash
scripts/test_tripout.sh    on-target test of the trip output (-T)
scripts/compare_priority.sh  same code at real-time vs "flat" priorities
tools/udp_sender.py        PC stand-in for the ESP32 node (scenario keys)
firmware/esp32_udp_sender  Arduino sketch: ESP32 + INA219 -> UDP
image/*.custom             mkqnximage snippets: install + start at boot
scripts/mkimage.sh         build a QNX 8.0 image with GridGuard baked in
scripts/demo.sh            the demo shown in the video
docs/tutorial.md           codelab: your first QNX 8.0 resource manager
codelab/priority-leash/    codelab: keep an untrusted process below your real-time loop
                           (procnto -P, _NTO_CHF_FIXED_PRIORITY; submitted as qnx/codelabs PR #134)
```

## Build

Reference environment:

| | |
|---|---|
| QNX version | **QNX SDP 8.0 (Build 141)**, free non-commercial license via QNX Everywhere |
| Host | Windows, SDP installed in `C:\qnx800` |
| Toolchain | `qcc` 12.2.0, variant `gcc_ntox86_64` (`qcc -Vgcc_ntox86_64`) |
| Target | **QNX 8.0.0 x86_64 VM on VirtualBox 7.2** (AMD-V), image built with `mkqnximage --type=vbox --arch=x86_64` |

```bat
C:\qnx800\qnxsdp-env.bat
cd gridguard-qnx
make                    &:: -> build\x86_64\gridguardd, ggmon, ggload
```

Linux hosts: `source ~/qnx800/qnxsdp-env.sh && make`.
For a Raspberry Pi 5 or an aarch64 QEMU image, run `make ARCH=aarch64le`.
Windows-host pitfalls we hit (Hyper-V, CRLF, ssh ciphers, changing IPs) are
collected in the [tutorial](docs/tutorial.md#windows-host-notes).

## Run

### Option A: image with GridGuard built in (recommended)

```sh
# in a bash started from the SDP environment
EXTRA="--ssh-ident=$HOME/.ssh/id_ed25519.pub --run" scripts/mkimage.sh ~/qnxvm/gridguard
```

The VM boots and `/dev/gridguard` is already there. Get its address with
`mkqnximage --getip` in the VM folder, then:

```sh
scp scripts/demo.sh root@<qnx-ip>:/tmp/
ssh root@<qnx-ip> sh /tmp/demo.sh       # uses the driver already running from boot
```

### Option B: copy binaries to any QNX 8.0 target

```sh
make deploy TARGET=root@<qnx-ip>        # or scp the binaries + scripts/demo.sh
ssh root@<qnx-ip>
./gridguardd -s sim -U 520:520 &        # or: -s udp  (ESP32 / udp_sender.py)
```

### Things to try

```sh
cat /dev/gridguard                      # status snapshot
ggmon                                   # live line + RELAY OPEN banner
echo "inject 20 50" > /dev/gridguard    # short circuit -> instant trip
echo reset > /dev/gridguard
echo "inject 4 10000" > /dev/gridguard  # ~6 A on a 5 A circuit -> I²t trip
ggmon -b 200                            # latency benchmark
ggload -t 15 & ggmon -b 200             # same benchmark with every CPU busy
slog2info -b gridguard                  # driver log

# AI advisor (start as root; it drops to uid 521 itself)
ggai -U 521:521 &                       # learns 5 s, then advises
echo "ramp 4 10000" > /dev/gridguard; ggmon -W 30   # jam: AI trips it early
ggai -U 521:521 --try-escalate          # every forbidden request -> EPERM
sh scripts/test_ai_guard.sh             # full PASS/FAIL acceptance test
sh scripts/compare_priority.sh          # real-time vs flat priorities
```

Sensor data over the network (start the driver with `-s udp`), from any PC:

```sh
python3 tools/udp_sender.py <qnx-ip>
#  o + Enter: overload (7.5 A for 3 s)   -> THERMAL-OVERLOAD
#  s + Enter: short circuit (25 A, 50 ms) -> SHORT-CIRCUIT
#  p + Enter: pause sending               -> SENSOR-STALE after 0.5 s
```

Commands accepted by `write()`: `reset`, `inject <amps> <ms>`,
`rated <A>`, `trip <A>`, `i2t <A²s>`.

`gridguardd` options: `-s sim|udp`, `-p period_us` (default 1000),
`-P udp_port` (5005), `-r rated_A` (5), `-t trip_A` (15), `-k i2t` (50),
`-q sampler_priority` (50), `-U user|uid:gid`, `-R` (keep root).

## Results

Measured with the scripts in this repository on QNX 8.0.0 x86_64,
VirtualBox 7.2 (AMD-V, 2 vCPU, 1 GB RAM), built with zero warnings.

> **How results are reported.** The QNX licence (section 4.6(i)) does not
> allow publishing performance measurements of QNX itself. So GridGuard
> reports only whether **its own requirements** were met:
> * **deadline 1:** the relay thread is running within **1 ms** of the
>   sampler detecting a fault;
> * **deadline 2:** the relay thread is running within **10 ms** of the
>   fault itself (half a 50 Hz cycle);
> * **sampling:** no 1 kHz sampler tick starts more than half a period late.
>
> `ggmon -b` counts met and missed deadlines. Raw timings are only printed
> with `-v`, for development.

**Short circuits** (earlier runs, before deadline counting was built in:
1,200 forced short circuits over three runs, two with the driver as root
and one unprivileged): **1,200 / 1,200** alarms delivered, and the slowest
relay wake-up in every run was inside the 1 ms deadline. `slog2info -b gridguard`
shows one `TRIP SHORT-CIRCUIT ... 1 client(s) notified` per trip.

**AI advisor on the VM** (`scripts/test_ai_guard.sh`):

| Check | Result |
|---|---|
| Jam (+4 A over 10 s, simulated motor), fixed I²t curve only | `THERMAL-OVERLOAD` after 13.0–13.5 s |
| Same jam with `ggai` | `AI-REQUESTED` after **5.5–7.4 s** at about 4.5–4.7 A (seven runs), each time **5.8–7.7 s before** the fixed curve would trip (about 7 s) |
| `ggai --try-escalate`: SET_LIMITS 1000 A, RESET, write "trip 1000", setuid(0), priority 63 | all `EPERM`; denials counted and logged to `slog2` as `DENIED`; trip limit unchanged (15 A) |
| `ggai --hog 4` during `ggmon -b 200` | 200 / 200 alarms, deadline 1 met 200 / 200 |
| `kill -9` the advisor | `AI advisor lost - protection continues on fixed curves only`; then 50 / 50 alarms, deadline 1 met 50 / 50 |

**Hardening step: a priority ceiling for unprivileged processes.** The first
run of the escalation test showed that my design was incomplete: dropping
root and locking every ability does not stop a process from choosing any
priority in the unprivileged range, which QNX documents as 1–63 by default.
That let the AI advisor raise itself to 63, above the relay (60). The boot
image now passes `-P 20` to `procnto` ([`image/options.gridguard`](image/options.gridguard)),
so unprivileged processes stay at 19 or below. The sampler keeps its 50
through a `_NTO_CHF_FIXED_PRIORITY` channel. With that change, **9 / 9**
checks pass. With the deadline checks and the allowlist check (a process
under another uid, 600, is refused the same way) added since, **13 / 13**
pass ([`results/ai_guard/ai_guard_allowlist.log`](results/ai_guard/ai_guard_allowlist.log)).

**Same code, only the priorities differ** (`scripts/compare_priority.sh`,
every CPU busy at priority 10, 200 forced short circuits each):

| | sampler 50 / relay 60 (default) | sampler and relay at 10 ("flat") |
|---|---|---|
| alarms delivered | 200 / 200 | 200 / 200 |
| deadline 1 (relay ≤ 1 ms after detection) | **200 / 200 met** | **35–40 / 200 met** (160–165 late, two runs) |
| deadline 2 (relay ≤ 10 ms after the fault) | **200 / 200 met** | **191–195 / 200 met** (5–9 late) |

With flat priorities the same code can no longer promise its deadlines.
With the right QNX priorities it meets them under the same load.

**Against a standard motor-protection curve** (`scripts/test_class10.sh`,
`gridguardd -c class10`: an IEC 60947-4-1 trip-class-10-style thermal image,
τ = 200 s, checked against the class 10 limits in `make test`): the same
simulated jam trips on the class-10 curve alone after **294.8 s**; with the
AI advisor, after **5.4 s** (AI-REQUESTED at 4.56 A). A standard relay is
right to allow minutes at 120 % load; the AI adds early warning of a
developing jam on top of it.

**Kernel trace** (`scripts/trace_preempt.sh`, tracelogger on
procnto-smp-instr while `ggai --hog 4` keeps every CPU busy and 5 short
circuits are forced; event order only, timestamps removed):

```
CPU:00 THREAD :THREADY    pid:688151 tid:5   <- the AI's hog thread is preempted
CPU:00 THREAD :THRUNNING  pid:712733 tid:1   <- GridGuard's relay thread runs
CPU:01 THREAD :THRUNNING  pid:688151 tid:5   <- the hog continues on the other CPU
```

5 / 5 alarms, both deadlines 5 / 5 during the trace.

**Web panel** (`ggweb`, served from the QNX VM on the host-only network):
a recorded session (`tools/web_capture.py`, 814 snapshots) shows the jam
tripping AI-REQUESTED 5.8 s after the button, short circuits tripping
instantly at 42 A, the AI going OFFLINE when it is killed while a short
still trips, and the three escalation attempts that reach the driver refused and counted live.

**Thermal (I²t) curve, honestly.** The fixed curve's constants (5 A rating,
50 A²s budget) are deliberately short, so that a trip fits in a demo: about
6 A trips in roughly 5–7 s. A real motor-protection relay (for example trip
class 10) allows much longer at small overloads. Both the curve and the
AI's lead over it scale with those settings (`-r`, `-k`).

**Real-data replay** (`tools/replay_csv.py`, one anonymised real day from my
board, replayed at **60×**, so 1 s on screen = 1 min of recorded time): the
real readings were all judged normal (z 0.1–0.8). With a SYNTHETIC overload
on top, ggai warned after 0.8 s on screen (about 48 s of recorded time),
requested the trip after 8.7 s on screen (about 9 recorded minutes), and the
breaker tripped at 11.8 A, below the 13 A rating. A SYNTHETIC short circuit
tripped at once on the fixed curve. Offline, on the held-out real day, the
same synthetic overload is flagged after 51 s and tripped after 520 s
(`docs/model_card.md`).

**Soak test** ([`docs/SOAK.md`](docs/SOAK.md), `scripts/soak.sh`, logs in
[`results/soak/`](results/soak/)). Each cycle forces 1000 short circuits
idle, 1000 with every CPU busy and 1000 while the AI hogs every CPU, then
kills and restarts the AI.

| Run | Faults | Alarms missing | Deadline 2 (≤ 10 ms) met |
|---|---|---|---|
| 8 h overnight | 846,000 | **11** (about 1 in 77,000) | 845,988 |
| 2 h rerun, miss diagnostics on | 207,000 | **0** | **207,000** |
| 8 h, miss diagnostics on | 828,000 | **0** | **828,000** |

A missing alarm also counts as a late relay, so 845,988 means 11 missing
alarms plus 1 late one. The two diagnostic runs, with the same
driver code, saw no miss in 1,035,000 faults, so the cause of the 11 is
not yet found. `ggmon -L` now classifies every miss:
either a trip latched without the alarm arriving, or a fault that ended
before the sampler saw it.

**VM caveat: sampler late ticks.** GridGuard's own sampling requirement
(no 1 kHz tick more than half a period late) is **not met on the VM**: the
`sampler late ticks` count that `ggmon` prints grows steadily over hours.
The relay deadlines are counted separately and held. We think VirtualBox
does not deliver a 1 kHz guest timer evenly, but have not proven it; the
same test on bare metal (Raspberry Pi 5) is the next step.

## Live trip: QNX opens a real relay

The simulator shows the timing; this shows the whole chain on real 230 V
hardware. My GridGuard board (ESP32 + PZEM-004T V3, 100 A external CT,
contactor) sends its readings to the QNX VM over UDP at 50 packets/s,
through a small relay on the Windows host ([`tools/udp_relay.py`](tools/udp_relay.py)).
With `gridguardd -T <relay>:5006:<token>`, every trip also sends
`OPEN,<token>,<reason>,<n>` back to the board, which opens its contactor.
There is no "close" message: the network can only make the circuit safer.

The load was a small desk fan, so the rating was **lowered for the demo**
(`-r 0.165 -k 0.01`) to make its top speed an overload:

| t (s) | what happened (from `results/live_trip/W_trip.jsonl`) |
|---|---|
| 0–32.6 | fan on low, 0.156 A, NORMAL |
| 32.95 | switched to high, 0.186 A, OVERLOAD, thermal budget filling |
| 34.27 | **QNX trips** (THERMAL-OVERLOAD); the relay log shows OPEN forwarded to the board 5 times |
| 36.5 | **0.000 A**: contactor open, fan stopped (includes the meter's 0.5–1 s refresh) |

In live mode the 1 kHz sampler re-reads the newest meter value, which the PZEM refreshes about every 0.5–1 s, so the 1 kHz figure describes the protection loop, not the sensor. QNX decided; the board's ESP32 carried it out. The board's own 1.0 A
protection never came near (the fan peaked at 0.186 A), and the AI advisor
stayed at "ok": this trip came from the fixed thermal curve. The 1 ms
deadline elsewhere in this README is QNX's internal relay thread; this
end-to-end path through Wi-Fi, the meter and a contactor takes seconds and
is not a timing claim. `scripts/test_tripout.sh` checks `-T` on the target
(5 / 5 PASS, [`results/tripout/`](results/tripout/)). The board-side
firmware change sits behind a build switch that is off by default in my
final-year-project firmware, which is not part of this repository. Data
and timeline: [`results/live_trip/`](results/live_trip/).

## Proof it runs on QNX 8.0

![QNX 8.0 VM booted](docs/img/01-qnx-boot.png)

(The date in `uname` and on the boot console, 2026/10/30, is the build date of the QNX 8.0 kernel itself, not when this was run.)


Demo video (2:59): https://youtu.be/dhelz_nxLhI

## Limitations and next steps

* QNX runs in a VM (no Pi 5 available yet). Real current and a real relay
  are reached over the network: my GridGuard board streams its readings
  in and opens its contactor on QNX's OPEN ([Live trip](#live-trip-qnx-opens-a-real-relay)),
  which takes seconds end to end. Next: read the sensor directly on a
  Raspberry Pi 5 and drive the relay from a GPIO, so the 1 ms deadline
  covers the whole path.
* Run the same tests on bare metal (Raspberry Pi 5).
* Feed the existing GridGuard web dashboard from `/dev/gridguard`.

## License

MIT, see [LICENSE](LICENSE).
