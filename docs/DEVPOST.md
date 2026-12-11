# Devpost submission draft

**Category:** Robotics & Medical (real-time applications where timing,
safety or reliability is critical)
**Bonus prizes:** Best Use of QNX-specific Technologies, Best Codelab/Tutorial
**Tagline:** A circuit breaker in software: a QNX 8.0 resource manager that
trips on overloads in microseconds, even with every CPU saturated.

---

## The problem, and the result, in 30 seconds

A circuit breaker must cut a short circuit within milliseconds, every time.
More and more of that decision now runs in software, in smart panels, EV
chargers, battery systems and medical-equipment power supplies, often on
the same CPU as UIs, logging and networking. If the protection logic waits
behind a busy dashboard, cables overheat and equipment burns.

**GridGuard for QNX** is a power-protection driver for QNX 8.0. It exposes
the circuit as `/dev/gridguard`, samples current at 1 kHz from a kernel
timer pulse, and pushes trip alarms to the relay controller through kernel
message passing. It boots with the system and runs as an unprivileged
process with every ability locked.

**Measured on QNX 8.0:** I forced 1,200 short circuits over three runs and
every alarm was delivered. Detection to relay averaged **22–25 µs idle and
46–49 µs with every CPU saturated**. The worst case stayed **under 0.5 ms**,
against the 10 ms half-cycle of 50 Hz mains.

## Technological implementation

- **Resource manager** (`src/gridguardd.c`): `resmgr_attach` registers
  `/dev/gridguard` with custom `io_read`, `io_write`, `io_devctl` and
  `io_close_ocb` handlers. `cat` gives a status snapshot, `echo` sends
  commands, and a typed `devctl` API (`include/gridguard.h`, built with
  `__DIOF`/`__DIOT`/`__DION`) serves programs.
- **Real-time sampler** (`src/sampler.c`, `sampler_thread()`): a
  `SCHED_FIFO` thread at priority 50, woken by `timer_create` + a
  `SIGEV_PULSE` at 1 kHz (`MsgReceivePulse`). It runs three protection
  curves, like a real miniature circuit breaker: instantaneous (I > 15 A),
  inverse-time **I²t thermal** (about 6 A on a 5 A circuit trips in about
  7 s), and a **fail-safe** trip when the sensor goes silent for 0.5 s.
- **Push, not poll** (`trip_locked()`): on a trip the sampler calls
  `MsgDeliverEvent()` for every subscriber. The relay client (`tools/ggmon.c`)
  registers a pulse with `MsgRegisterEvent()` and sleeps in
  `MsgReceivePulse()` at priority 60. A priority-inheritance mutex prevents
  priority inversion when the relay thread preempts the sampler.
- **Security policy** (`drop_privileges()`): after attaching the path and
  creating the FIFO thread, the driver switches to uid 520 and uses
  `procmgr_ability()` to deny and lock every ability in both domains. A
  self-test proves `setuid(0)` and priority 254 both fail with `EPERM`.
- **Boot customization** (`image/*.custom`, `scripts/mkimage.sh`):
  `mkqnximage` snippets install the binaries in `/system/bin` and start the
  driver at boot.
- **Measurement built in:** `ClockCycles()` timestamps on both sides of the
  alarm path, a `ggmon -b N` benchmark, and the `ggload` CPU hog.
  Everything is logged to `slog2`.
- Built with `qcc` 12.2.0 (`gcc_ntox86_64`) from SDP 8.0 with zero warnings.
  It runs on a QNX 8.0.0 x86_64 VM built with `mkqnximage`.

## Design: a complete product, not just a proof of concept

- **Boot to protection:** power on the image and `/dev/gridguard` is live,
  with no login or manual step.
- **One interface for everyone:** a technician can `cat` it, a script can
  `echo "reset"` into it, and a dashboard or relay controller uses `devctl`.
- **Three data sources:** the built-in simulator, the original ESP32 +
  INA219 GridGuard node over UDP, or `tools/udp_sender.py` from any PC,
  which replays overload, short-circuit and sensor-loss scenarios at a
  keypress.
- **Fails safe:** a silent sensor trips the circuit, and trips latch until
  someone resets them, like a real breaker.
- **One-command demo** (`scripts/demo.sh`, 32 s), a README with build and
  run steps, and a codelab for newcomers.

## Potential impact

Protection electronics is exactly the kind of market QNX serves: energy
infrastructure, EV charging, battery storage, industrial and medical
equipment. All of them are safety-critical, need certification and run for
decades. Three properties make a real-time microkernel the right foundation:

1. **Bounded latency under load.** In our test, saturating every CPU
   doubled the average alarm latency, but the worst case stayed under
   0.5 ms. Protection must not depend on how busy the device is.
2. **Isolation.** The protection driver, the relay controller and the UI are
   separate processes. A crashed dashboard cannot stop a trip, and a crashed
   driver cannot take down the kernel.
3. **Least privilege.** A network-connected protection device is an attack
   surface. GridGuard runs with every ability locked, so even a compromised
   driver cannot escalate.

## Innovation & AI creativity

- It treats a circuit breaker as a **QNX resource manager**: protection
  becomes a POSIX device file. Any tool or language can read it, and alarms
  are kernel-delivered pulses instead of polling.
- It **measures its own determinism** (`ClockCycles` on both sides) and
  reports it honestly. VM tick jitter is shown as a VM artefact, not hidden.
- I built it with AI pair-programmers (Claude) across a Mac and a Windows
  PC. The AI wrote first drafts, and real runs on QNX caught the bugs: an
  unsigned-time wrap that caused false sensor-stale trips, a QNX 8.0
  `RESMGR_OCB_T` change, and CRLF scripts. Every number in this write-up
  comes from a run on QNX 8.0.

## How we built it / challenges

- SDP 8.0 has no macOS host, so I moved to a Windows PC and ran the target
  as a VirtualBox VM.
- VirtualBox silently fell back to Hyper-V's slow "NEM" mode, and the VM froze
  under load. Turning off memory integrity and VBS and setting
  `hypervisorlaunchtype off` fixed it.
- QNX 8.0 makes `RESMGR_OCB_T` default to `void`, and receive IDs are
  `rcvid_t`.
- The UDP fail-safe at first tripped falsely under load, because the
  sampler read the clock before taking the lock. Now fixed.

## What's next

- Read the INA219 over I²C directly on a Raspberry Pi 5 and drive a real
  relay GPIO.
- Measure tick jitter on bare metal.
- Feed the existing GridGuard web dashboard from `/dev/gridguard`.

## Built with
qnx, qnx-neutrino, c, resource-manager, message-passing, virtualbox, esp32,
ina219, python

---

## Submission checklist (the user does this on Devpost)

- [ ] Category: **Robotics & Medical**
- [ ] Repository URL: https://github.com/bep23020002-collab/gridguard-qnx
      (public; MIT license visible in the About section)
- [ ] YouTube video link, set to **Public** (the rules require it to be publicly visible; Unlisted is not enough), under 3:00
- [ ] Text description: everything above the "Submission checklist" line
- [ ] **Best Codelab/Tutorial field** (a separate field on the form):
      https://github.com/bep23020002-collab/gridguard-qnx/blob/main/docs/tutorial.md
- [ ] Explain "significantly updated": GridGuard existed before as an ESP32
      project; all the QNX code in this repository was written between
      2026-12-09 and 2026-12-15.
- [ ] Press **Submit** before 2026-12-16 03:00 Malaysia time
      (2026-12-15 2:00 pm ET)
