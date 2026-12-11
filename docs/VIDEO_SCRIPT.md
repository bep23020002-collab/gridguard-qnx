# 3-minute demo video script (target 2:50)

No hardware needed: the video uses the QNX 8.0 VirtualBox VM, the built-in
simulator, and `tools/udp_sender.py` on the Windows PC standing in for the
ESP32 sensor node.

**Recording setup**
- Windows: Win + Alt + R (Xbox Game Bar) records one window. To record the
  whole screen, use OBS Studio (free).
- Terminal font ≥ 20 pt. Put two terminals side by side: left = QNX shell
  over ssh, right = Windows PowerShell for `udp_sender.py`.
- Before recording: boot the VM from the GridGuard image
  (`scripts/mkimage.sh`) and do one dry run of every step so you know the
  numbers.
- Narration is in English. Say the numbers your take actually shows.
- No copyrighted music.

| Time | Screen | Narration |
|---|---|---|
| 0:00–0:15 | Title slide: "GridGuard on QNX 8.0: a circuit breaker in software". Photo of the ESP32 GridGuard board | "Hi, I'm ___ from UTS Sarawak. A circuit breaker has to cut a short circuit within milliseconds, whatever else the device is doing. GridGuard is my power-monitoring project, and this is its protection layer, rebuilt as a real-time driver on QNX 8.0." |
| 0:15–0:35 | Architecture diagram from the README | "gridguardd is a QNX resource manager. A kernel timer wakes a SCHED_FIFO sampler a thousand times a second. It checks for short circuits, integrates I-squared-t for thermal overload, and watches for a silent sensor. When it trips, the kernel delivers a pulse straight to the relay controller. Nothing polls." |
| 0:35–0:50 | VM console booting; pause on "Starting gridguardd (/dev/gridguard)" (as in `docs/img/03-boot-gridguardd.png`) | "This is QNX 8.0 booting from a customised image. The protection driver starts at boot, with no login needed." |
| 0:50–1:05 | ssh terminal: `uname -a`, `pidin -p gridguardd -f aUN`, `slog2info -b gridguard \| grep privileges` | "It needs root only to claim /dev/gridguard and create its real-time thread. Then it switches to user 520 and locks every privilege. Even if it's compromised, setuid zero fails." |
| 1:05–1:15 | `ls -l /dev/gridguard`, `cat /dev/gridguard` | "The protection device is just a file. A technician can cat it, and a dashboard can read it." |
| 1:15–1:50 | Left: `ggmon` live line. Right: `python3 tools/udp_sender.py <qnx-ip>`, then press **o**, then **s** (with `reset` in between), then **p** | "Now the sensor data comes over the network, like my ESP32 node. Normal load... Overload: 7.5 amps on a 5-amp circuit. The thermal budget fills up, and it trips on thermal overload. Reset. A short circuit trips on the very next sample. Reset. Now I pull the sensor: after half a second without data it fails safe, SENSOR-STALE." |
| 1:50–2:25 | `ggmon -b 200`, then `ggload -t 15 &` and `ggmon -b 200` again. Zoom on avg/max | "Here's why it has to be QNX. Two hundred short circuits on an idle system: about 25 microseconds on average. Now every CPU core is busy with load, and I repeat. All 200 alarms still arrive, about 50 microseconds on average and under half a millisecond in the worst case. Mains needs 10 milliseconds for half a cycle." (Our runs: idle avg 22–25 / max 92–167 µs; loaded avg 46–49 / max 208–430 µs. Don't point at "min", because on a VM it can show 0.0.) |
| 2:25–2:40 | README section "QNX-specific technology used" | "Resource manager, message passing, real-time scheduling, security policy and boot customization. The README maps each one to the file and function that uses it, and there's a codelab for writing your first QNX driver." |
| 2:40–2:50 | GitHub repo page | "Next: a Raspberry Pi 5 reading the INA219 directly and driving a real relay. The code is MIT on GitHub. Thanks!" |

**Commands for the UDP part** (driver started with `-s udp`; on the boot
image, restart it as root with
`slay gridguardd; /system/bin/gridguardd -s udp -U 520:520 &`):

```
python3 tools/udp_sender.py <qnx-ip>
o  Enter   -> THERMAL-OVERLOAD     (then on QNX: echo reset > /dev/gridguard)
s  Enter   -> SHORT-CIRCUIT        (reset again)
p  Enter   -> SENSOR-STALE after 0.5 s
```

**Upload:** YouTube, visibility **Public** (the rules require it to be publicly visible; not Unlisted, not Private).
Keep it under 3:00, because judges may stop watching at 3:00.
