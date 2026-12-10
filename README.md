# GridGuard for QNX: a real-time power protection driver

GridGuard began as my ESP32 final-year project for electricity monitoring.
This repository moves the *protection* part, deciding when a circuit must be
cut, onto **QNX 8.0**. On QNX it runs as a user-space **resource manager**
that exposes the circuit as `/dev/gridguard`. Overload and short-circuit
alarms reach the relay controller through **kernel message passing**, and
no part of the alarm path polls.

```
 ESP32 + INA219 ──UDP──┐                          QNX 8.0 target
 (or built-in sim)     │   ┌───────────────────── gridguardd (resource manager) ─┐
                       └──►│ gg-udp thread ─► latest V,I                         │
                           │                    │                                │
                           │ kernel timer ──pulse──► gg-sampler  SCHED_FIFO 50   │
                           │  (1 kHz)               ├ instant trip  I > 15 A     │
                           │                        ├ I²t thermal trip           │
                           │                        └ MsgDeliverEvent() ────┐    │
                           │ /dev/gridguard  read / write / devctl          │    │
                           └────────▲───────────────────────────────────────┼────┘
                                    │ open/devctl                    pulse  │
                cat, echo, ggmon ───┘        ggmon relay thread SCHED_FIFO 60 ◄┘
```

## Why this needs a real-time OS

A breaker-style protection function has a hard deadline. A short circuit
must be acted on within milliseconds whatever else the CPU is doing:
logging, a dashboard, an OTA update, a runaway process. On a general-purpose
OS, protection logic shares the CPU with everything else. On QNX:

* the sampler is a `SCHED_FIFO` thread woken by a kernel timer **pulse**, so
  it preempts all lower-priority work at once;
* the alarm is a **pulse delivered by the kernel** straight to the relay
  thread, which runs at the priority it asked for in its `sigevent`;
* the driver is an ordinary process. A bug in it cannot corrupt the kernel,
  and a crashed dashboard cannot stop the protection.

`ggmon -b` measures the path from fault detection to the relay thread
running, and `ggload` saturates every CPU while the measurement runs. Results
on the QNX 8.0 VM are in [Results](#results).

## QNX-specific technology used (where to look)

| QNX feature | File / function |
|---|---|
| Resource manager (`resmgr_attach`, `iofunc_*`, `dispatch_*`) registers `/dev/gridguard` | [`src/gridguardd.c`](src/gridguardd.c) `main()` |
| Custom `io_read` / `io_write` / `io_devctl` / `io_close_ocb` handlers, `MsgReply`, `resmgr_msgget`, `_RESMGR_PTR` | [`src/gridguardd.c`](src/gridguardd.c) |
| Custom `devctl()` API built with `__DIOF` / `__DIOT` / `__DION` | [`include/gridguard.h`](include/gridguard.h) |
| Periodic `timer_create()` delivering a **pulse** to a private channel, `MsgReceivePulse()` | [`src/sampler.c`](src/sampler.c) `sampler_thread()` |
| Server→client notification with `MsgDeliverEvent()` | [`src/sampler.c`](src/sampler.c) `trip_locked()` |
| Client-side **registered events** (`SIGEV_PULSE_INIT`, `MsgRegisterEvent`) | [`tools/ggmon.c`](tools/ggmon.c) `main()` |
| `ClockCycles()` + `SYSPAGE_ENTRY(qtime)` for µs latency and jitter measurement | [`src/sampler.c`](src/sampler.c), [`tools/ggmon.c`](tools/ggmon.c) |
| `TimerTimeout()` kernel timeouts on a blocking receive | [`tools/ggmon.c`](tools/ggmon.c) benchmark |
| `SCHED_FIFO` priorities, priority-inheritance mutex | [`src/sampler.c`](src/sampler.c) `gg_sampler_start()`, [`src/gridguardd.c`](src/gridguardd.c) `main()` |
| System logger `slog2` (`slog2_register`, `slog2f`) | [`src/gridguardd.c`](src/gridguardd.c) `log_init()` |

## Repository layout

```
include/gridguard.h        public devctl API shared by driver and clients
src/gridguardd.c           resource manager: /dev/gridguard handlers + main
src/sampler.c              1 kHz real-time protection thread, trip + alarm
src/sources.c              data sources: built-in simulator, UDP (ESP32)
tools/ggmon.c              live monitor, relay controller, latency benchmark
tools/ggload.c             CPU hog to stress the scheduler
tools/udp_sender.py        PC stand-in for the ESP32 node
firmware/esp32_udp_sender  Arduino sketch: ESP32 + INA219 -> UDP
scripts/demo.sh            the demo shown in the video
docs/tutorial.md           codelab: your first QNX 8.0 resource manager
```

## Build

Reference environment:

| | |
|---|---|
| QNX version | **QNX SDP 8.0 (Build 141)**, free non-commercial license via QNX Everywhere |
| Host | Windows, SDP installed in `C:\qnx800` |
| Toolchain | `qcc` 12.2.0, variant `gcc_ntox86_64` (`qcc -Vgcc_ntox86_64`) |
| Target | **QNX 8.0.0 x86_64 VM on VirtualBox**, image built with `mkqnximage --type=vbox --arch=x86_64` |

### 1. Create the QNX 8.0 target VM (once)

In a Windows command prompt:

```bat
C:\qnx800\qnxsdp-env.bat
mkdir C:\qnxvm && cd C:\qnxvm
mkqnximage --type=vbox --arch=x86_64 --build --run
```

The VM boots QNX 8.0 and gets a host-only IP (`192.168.56.x`; it can change
between boots). Get it with `mkqnximage --getip` in `C:\qnxvm`, then
`ssh root@<qnx-ip>`. With Windows' built-in OpenSSH, add
`-c aes128-ctr -o MACs=hmac-sha2-256` to `ssh`/`scp`, or you get
"Corrupted MAC on input".

### 2. Build GridGuard

```bat
C:\qnx800\qnxsdp-env.bat
cd gridguard-qnx
make                    &:: -> build\x86_64\gridguardd, ggmon, ggload
```

Linux/macOS hosts: `source ~/qnx800/qnxsdp-env.sh && make`.
For a Raspberry Pi 5 or an aarch64 QEMU image, run `make ARCH=aarch64le`.

### 3. Run on the QNX target

```sh
make deploy TARGET=root@<qnx-ip>        # or scp the binaries + scripts/demo.sh
ssh root@<qnx-ip>
./gridguardd -s sim &                   # or: -s udp  (ESP32 / udp_sender.py)
cat /dev/gridguard                      # status snapshot
./ggmon                                 # live line + RELAY OPEN banner
echo "inject 20 50" > /dev/gridguard    # short circuit -> instant trip
echo reset > /dev/gridguard
echo "inject 4 10000" > /dev/gridguard  # 6 A on a 5 A circuit -> I²t trip
./ggmon -b 200                          # latency benchmark
./ggload -t 15 & ./ggmon -b 200         # same benchmark with every CPU busy
slog2info -b gridguard                  # driver log
```

Commands accepted by `write()`: `reset`, `inject <amps> <ms>`,
`rated <A>`, `trip <A>`, `i2t <A²s>`.

`gridguardd` options: `-s sim|udp`, `-p period_us` (default 1000),
`-P udp_port` (5005), `-r rated_A` (5), `-t trip_A` (15), `-k i2t` (50),
`-q sampler_priority` (50).

## Results

Measured with `scripts/demo.sh` on QNX 8.0.0 x86_64, VirtualBox 7.2.22
(AMD-V, 2 vCPU, 1 GB RAM), built from this repository with zero warnings.

**Alarm latency:** `ggmon -b 200`, 200 forced short-circuit trips per run,
two full runs. Latency is measured from the sampler thread detecting the
fault to the priority-60 relay thread running, using `ClockCycles()` on
both sides. The ranges cover both runs.

| Scenario | trips alarmed | avg | max |
|---|---|---|---|
| idle | 200 / 200 (both runs) | 22–24 µs | 92–162 µs |
| both vCPUs saturated by `ggload` (SCHED_RR 10) | 200 / 200 (both runs) | 46–49 µs | 208–430 µs |

Every trip reached the relay. With every CPU busy, the worst case stayed
under half a millisecond. That is far shorter than one half-cycle of 50 Hz
mains (10 ms), the time scale on which short-circuit protection has to act.
`slog2info -b gridguard` shows one
`TRIP SHORT-CIRCUIT at I=41.6 A ... 1 client(s) notified` per trip.

The VM's timing affects these numbers. The **max** varies with what the Windows
host is doing (two runs gave 430 µs and 208 µs under load). We leave out
**min**: one run reported 0.0 µs, which only shows that the two vCPUs'
cycle counters are not perfectly in step, not a real zero latency.

**Thermal (I²t) trip:** a 4 A fault on top of the base load gives about
6 A on a 5 A circuit. After 2 s the state was `OVERLOAD` with 43–55 % of
the thermal budget used. About 5 s later it latched
`TRIPPED / THERMAL-OVERLOAD` (`TRIP THERMAL-OVERLOAD at I=5.67 A` and
`I=6.24 A` in the two runs).

**Sampler tick jitter, read with care:** while the system ran normally, the
`jitter last` value in the status was typically 7–53 µs. The `max` value,
though, ranged from 1 ms to 52 ms depending on the run. Those spikes
come from the VirtualBox guest's 1 kHz timer occasionally firing very late.
The hypervisor stalls the whole VM, and QNX scheduling cannot correct for
that. The alarm path in the table is measured inside the guest, so it is
not affected. On real hardware such as a Raspberry Pi 5 or an x86 board,
expect a much tighter tick. We report the VM numbers as measured instead
of tuning them.

## Proof it runs on QNX 8.0

![QNX 8.0 VM booted](docs/img/01-qnx-boot.png)

![uname -a, ls -l /dev/gridguard and cat /dev/gridguard on the QNX 8.0 VM](docs/img/02-uname-and-dev-gridguard.png)

Demo video: TODO (YouTube link).

## License

MIT, see [LICENSE](LICENSE).
