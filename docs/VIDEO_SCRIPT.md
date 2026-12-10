# 3-minute demo video script (target 2:45)

Record the screen with QuickTime (File → New Screen Recording) and the mic on.
Use a big terminal font (≥ 20 pt). Narration is in English; the notes in
brackets say what is on screen.

| Time | Screen | Narration |
|---|---|---|
| 0:00–0:15 | Title slide: "GridGuard on QNX 8.0", photo of ESP32 GridGuard | "Hi, I'm ___ from UTS Sarawak. GridGuard is my power monitoring project. Monitoring can be late, but protection can't. This is the protection layer, rebuilt as a real-time driver on QNX 8.0." |
| 0:15–0:40 | Architecture diagram from the README | "gridguardd is a QNX resource manager. A kernel timer wakes a SCHED_FIFO sampler a thousand times a second. It checks for short circuits and integrates I-squared-t for thermal overload. When it trips, the kernel delivers a pulse straight to the relay controller. Nothing polls." |
| 0:40–1:00 | Terminal: `uname -a`, start `./gridguardd -s sim &`, `ls -l /dev/gridguard`, `cat /dev/gridguard` | "This is QNX 8.0 running in a VirtualBox VM. The protection device is just a file, so cat works, and so would any program or dashboard." |
| 1:00–1:30 | Split terminal: left `./ggmon`, right `echo "inject 4 10000" > /dev/gridguard` | "Now I put six amps on a five-amp circuit. The state changes to OVERLOAD and the thermal budget fills up, like a real breaker... and a few seconds later it trips on thermal overload, at 5.7 amps. The relay banner shows how many microseconds passed between detection and the relay thread running." |
| 1:30–1:45 | `echo reset > /dev/gridguard`, `echo "inject 20 50" > /dev/gridguard` | "A short circuit trips on the very next sample." |
| 1:45–2:20 | `./ggmon -b 200`, then `./ggload -t 15 &` and `./ggmon -b 200` again; zoom on the avg/max values | "Here's why it has to be QNX. First, 200 short circuits on an idle system: about 20 microseconds on average. Now I load every CPU core with busy work and repeat. All 200 alarms still arrive, about 50 microseconds on average and under half a millisecond in the worst case. The scheduler always runs the protection thread first." (Say the numbers your take actually shows. Our two test runs gave: idle avg 22–24 / max 92–162 µs, loaded avg 46–49 / max 208–430 µs. Don't point at "min", because on a VM it can show 0.0.) |
| 2:20–2:35 | Code: `src/sampler.c` `trip_locked()` and `tools/ggmon.c` `MsgRegisterEvent` | "The QNX-specific parts are a resource manager, timer pulses, MsgDeliverEvent with registered events, and ClockCycles for timing. The README maps each one to the file and function that uses it." |
| 2:35–2:45 | GitHub repo page | "The next step is the ESP32 node over UDP, and later a Pi 5 reading the INA219 directly. Code is MIT on GitHub. Thanks!" |

Tips
- Do one dry run with `scripts/demo.sh` so you know the numbers first.
- Cut silent waiting in iMovie. Keep it under 3:00, since judges may stop at 3:00.
- Upload to YouTube as **Public** or **Unlisted**, not Private.
