# Devpost submission draft

**Category:** Low-level Software
**Also eligible for:** Best Use of QNX-specific Technologies
**Tagline:** A circuit breaker in software: a QNX 8.0 resource manager that
turns a power sensor into `/dev/gridguard` and trips on overloads using
deterministic kernel message passing.

## Inspiration
My final-year project, GridGuard, monitors household power with an ESP32.
Monitoring can tolerate being late, but protection has a deadline. If a
heater cable shorts, the decision to open the relay has to happen in
milliseconds, every time, whatever else the device is busy with. I wanted
to find out what that protection layer looks like on a real RTOS.

## What it does
- `gridguardd` is a QNX **resource manager** that registers `/dev/gridguard`.
  Any program can `cat` it for live readings, `echo` commands into it, or use
  a binary `devctl()` API.
- A 1 kHz **SCHED_FIFO sampler**, woken by a kernel timer pulse, runs two
  protection curves, like a real miniature circuit breaker:
  - instantaneous trip when I > 15 A (short circuit)
  - inverse-time **I²t thermal trip** for sustained overload (6 A on a 5 A
    circuit trips in about 4.5 s; 9 A trips in under 1 s)
  - fail-safe trip when the sensor goes silent
- On a trip it calls **`MsgDeliverEvent()`** on every subscribed client. The
  relay controller (`ggmon`) sleeps in `MsgReceivePulse()` and wakes at its
  own real-time priority. No client polls.
- `ggmon -b` measures the latency from fault detection to the relay thread
  running. `ggload` saturates every CPU with lower-priority work to show
  that the latency does not move.
- Sensor data comes from a built-in simulator, or over UDP from the original
  ESP32 + INA219 GridGuard node.

## How we built it
C11 against QNX SDP 8.0 (Build 141), cross-compiled on Windows with `qcc` (gcc_ntox86_64), running on
a QNX 8.0.0 x86_64 VirtualBox VM built with `mkqnximage`. Files and functions that use QNX-specific features:

- `src/gridguardd.c`: `resmgr_attach`, `iofunc_func_init`, `dispatch_block`,
  custom `io_read` / `io_write` / `io_devctl` / `io_close_ocb`, `MsgReply`,
  `resmgr_msgget`, `slog2`
- `src/sampler.c`: `timer_create` + `SIGEV_PULSE_INIT` + `MsgReceivePulse`
  (`sampler_thread`), `MsgDeliverEvent` (`trip_locked`), `ClockCycles` jitter
  measurement, `SCHED_FIFO` thread
- `include/gridguard.h`: devctl codes built with `__DIOF` / `__DIOT` / `__DION`
- `tools/ggmon.c`: `MsgRegisterEvent` (registered events), `TimerTimeout`,
  latency benchmark

## Why it needs a real-time OS
I forced 200 short circuits per run on a QNX 8.0 VM (VirtualBox, 2 vCPU),
over two full runs. Every alarm reached the relay thread. Detection to
relay took 22–24 µs on average when idle. With both CPUs saturated by busy
work, it took 46–49 µs on average, and the worst case stayed under 0.5 ms
(208–430 µs, depending on host load). That is still far below the 10 ms
half-cycle of 50 Hz mains. The scheduler always runs the protection
threads first, so background load barely moves the result.

Because the protection runs as a separate, prioritised process, a crashed
UI or logger cannot delay or disable it, and a crash in the driver cannot
take down the kernel.

To be honest about the limits: inside the VM, the sampler's 1 kHz timer
tick occasionally arrives tens of milliseconds late. That is the hypervisor
stalling the guest, and the README explains it. Real hardware is the next
step.

## Challenges
- SDP 8.0 has no macOS host and my laptop is an Apple Silicon Mac, so I
  moved development to a Windows PC and ran the target as a VirtualBox VM.
- Replying from a stack buffer in `io_read` needs `MsgReply` +
  `_RESMGR_NOREPLY`; returning an IOV that points at the stack is a bug.
- The relay thread (prio 60) preempts the sampler (prio 50) while the
  sampler still holds the state lock. The priority-inheritance mutex keeps
  that from turning into priority inversion.

## What's next
- Read an INA219 directly over I²C on a Raspberry Pi 5 (`/dev/i2c*` devctl)
- Drive a real relay GPIO from `ggmon`
- Feed the existing GridGuard web dashboard from `/dev/gridguard`

## Built with
qnx, qnx-neutrino, c, resource-manager, virtualbox, esp32, ina219, python
