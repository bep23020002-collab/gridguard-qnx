# Soak test: hours of forced short circuits

`scripts/soak.sh` runs the same cycle over and over for hours. Each cycle has three phases:

1. **idle:** 1000 forced short circuits.
2. **load:** 1000 more while `ggload` keeps every CPU busy.
3. **hog:** 1000 more while the AI advisor burns every CPU (`ggai --hog 4`).

At the end of the cycle the AI is killed and restarted.

Each short circuit lasts `FAULT_MS` (20 ms). `ggmon -b 1000` counts three things:

- whether the trip alarm reached the relay process;
- **deadline 1:** whether the relay was running within 1 ms of detection;
- **deadline 2:** whether the relay was running within 10 ms of the fault.

As everywhere in this project, only GridGuard's own deadlines met or missed are reported (QNX licence 4.6(i)).

**Counting rule.** A missing alarm also counts as a late relay for both deadlines. For example, in the overnight 8 h run the 12 short of 846,000 for deadline 2 are the 11 missing alarms plus 1 alarm that arrived later than 10 ms.

All runs: QNX 8.0.0 x86_64 in VirtualBox (2 vCPU), boot image from `scripts/mkimage.sh`.

## Results

| Run | Faults | Alarms missing | Deadline 1 met | Deadline 2 met | Log |
|---|---|---|---|---|---|
| 8 h overnight (`ce62fbb`) | 846,000 | **11** (about 1 in 77,000) | 845,949 | 845,988 | [`soak8h_ce62fbb.log`](../results/soak/soak8h_ce62fbb.log) |
| 2 h rerun with miss diagnostics (`c4bfff2`) | 207,000 | **0** | 206,984 | **207,000** | [`soak2h_c4bfff2.log`](../results/soak/soak2h_c4bfff2.log), [`misses2h_c4bfff2.log`](../results/soak/misses2h_c4bfff2.log) |
| 8 h with miss diagnostics (`c4bfff2`, same boot as the 2 h run) | 828,000 | **0** | 827,921 | **828,000** | [`soak8h_c4bfff2.log`](../results/soak/soak8h_c4bfff2.log), [`misses8h_c4bfff2.log`](../results/soak/misses8h_c4bfff2.log) |

Both diagnostic runs, phase by phase (2 h + 8 h added up):

| Phase | Faults | Missing | Deadline 1 met | Deadline 2 met |
|---|---|---|---|---|
| idle | 345,000 | 0 | 345,000 | 345,000 |
| load (every CPU busy) | 345,000 | 0 | 344,949 | 345,000 |
| hog (the AI burns every CPU) | 345,000 | 0 | 344,956 | 345,000 |

Every late deadline 1 in the diagnostic runs was a single 1-2 late out of a
round of 1000, under load or while the AI hogged the CPUs, never idle; the
relay was still running within 10 ms of the fault every time.

The script kills the AI with `kill -9` and restarts it in every cycle.
(The "AI advisor crashes survived" line at the end of the logs counts only
what is still in the driver's slog2 ring buffer, so it is far lower than
the number of kills; it is not a crash count.)

## The 11 missing alarms

The first 8 h run used the older `soak.sh`, which only counted missing alarms. It did not record which phase they came from or why they happened. The 11 misses are spread over the whole night, from cycle 12 to cycle 280.

`ggmon -L` (commit `c4bfff2`) now classifies every missing alarm. It compares the driver's trip count before and after the fault:

- **trip without a received alarm:** the breaker latched the trip, but the relay process never got the notification;
- **fault ended before the sampler saw it:** the 20 ms fault came and went while the sampler was not running, so nothing tripped. A stall of the virtual machine longer than the fault would cause this.

For every imperfect round, `soak.sh` writes the full `ggmon` output to `misses.log`, including the sampler late ticks during that round.

**What the diagnostic runs found: no miss to classify.** Over 1,035,000
forced short circuits in the two diagnostic runs (2 h, then 8 h on the
same boot), not one alarm was missing. The driver code was the same as in
the overnight run: nothing in `src/` changed between `ce62fbb` and
`c4bfff2`; only `ggmon` gained the classifier and `soak.sh` the per-phase
counts. At the overnight rate (1 in 77,000) about 13 misses would have
been expected. So something in the conditions of that first night was
different, and I have not found what. The 11 misses stay in the results,
and the classifier stays in `ggmon` for the next long run.

## Sampler late ticks

`ggmon` also prints `sampler late ticks so far`. This counts 1 kHz sampler ticks that started more than half a period late. GridGuard sets this as its own sampling requirement, and **on the VM it is not met**: the count grows steadily over hours. For example, in the 2 h rerun it went from 165,034 at cycle 4 to 2,421,907 at cycle 53.

The relay deadlines are measured separately. In the diagnostic runs deadline 2 (10 ms after the fault) was met 1,035,000 / 1,035,000 times, and deadline 1 (1 ms after detection) was late 95 times, under load or AI hog only.

We think the late ticks come from the hypervisor's timer: VirtualBox does not deliver a 1 kHz guest timer evenly. We have not proven this. The way to prove it is the same test on bare metal (Raspberry Pi 5), which is the next step.
