# 3-minute demo video: shot list + English voice-over (target 2:50)

No hardware needed. Everything runs on the QNX 8.0 VirtualBox VM booted
from the GridGuard image (`scripts/mkimage.sh`), using the built-in
simulator.

## Rules that apply to the video (from qnx.devpost.com/rules)

- Under 3 minutes. Judges are not required to watch past 3:00.
- It must show the project **running on the device it was built for** (the
  QNX 8.0 VM).
- Upload to YouTube and set it to **Public**. The rules say "publicly
  visible", so Unlisted or Private is not enough.
- No third-party trademarks or copyrighted music without permission. Use no
  music, or music from YouTube's free Audio Library.
- Voice: the rules say nothing about who must speak or whether a
  synthetic voice is allowed. **Recommended: read it yourself**, since
  judges respond to the builder's voice and there is then no licence
  question. If you use a text-to-speech voice instead, use one whose terms
  allow publishing (for example Microsoft Clipchamp's built-in
  text-to-speech) and say "narrated with text-to-speech" in the
  description.

## Recording setup (Windows PC)

- Screen recording: OBS Studio (free) or Win + Alt + R (Xbox Game Bar, one
  window only).
- Terminal font of 20 pt or larger, dark background. Use two panes: left =
  `ggmon` live monitor, right = commands. Both are ssh sessions into the VM
  as root.
- Do a full dry run first (`sh test_ai_guard.sh`, `sh compare_priority.sh`)
  so you know the real numbers. **Say the numbers your recording shows**,
  not the ones written here.
- Record the voice afterwards in Clipchamp (free with Windows) over the
  screen recording. Cut every wait longer than about 1 s.

## Real hardware clip (film this on your phone)

- 5–8 seconds, landscape, 1080p, phone held still or propped up, good
  light, no music.
- Show the GridGuard board plugged into the 13 A socket. Switch an
  appliance on (kettle, fan) so the OLED voltage, current and PF readings
  visibly change. End on a close-up of the OLED.
- Keep it private: no faces, no address, no letters or documents, nothing
  that identifies the house.
- Optional line to add to the 0:00 narration: "This board has been
  measuring one socket in my home since July. That's the data the AI
  learned from."

## Shot list and voice-over

| Time | On screen | Voice-over (read at a calm pace, about 140 words per minute) |
|---|---|---|
| 0:00–0:15 | Title card: "GridGuard: AI-assisted power protection that QNX keeps on a leash", then the **real board clip** (5–8 s): the GridGuard board on the 13 A socket, an appliance switched on, the OLED readings changing | "In Malaysia, about sixty percent of house fires are blamed on electrical problems. More and more of the decision to cut the power now runs in software, and now those devices are getting AI. GridGuard asks: how do you add AI to a safety function without making it less safe?" |
| 0:15–0:35 | README architecture diagram, zoom on `ggai` beside `gridguardd` | "GridGuard is a power-protection driver for QNX 8.0. A real-time thread samples the current a thousand times a second and trips on fixed curves. Next to it runs an AI advisor that learns what this circuit normally looks like. The rule is simple: the AI can make the breaker more careful, but never less safe." |
| 0:35–0:45 | VM console booting; pause on "Starting gridguardd" and "Starting ggai" | "This is QNX 8.0 booting. The protection and the AI both start at boot, each as its own unprivileged user." |
| 0:45–1:20 | Right: `echo "ramp 4 10000" > /dev/gridguard` then `ggmon -W 30`. Left: `ggai` output going LEARNING → ok → WARN → REQUEST-TRIP. Then show the no-AI run result next to it | "Now a motor starts to jam: the current creeps up by four amps over ten seconds. The AI notices the rise is abnormal for this load, warns, and asks for a trip after about six seconds, before the current even reaches the rating. Without the AI, the fixed thermal curve trips after thirteen seconds. That's about seven seconds earlier." |
| *(alt. 0:45–1:20, real data, verified on the VM)* | Windows window: `python tools\replay_csv.py <qnx-ip> data_sample\gridguard_sample.csv --speed 60 --rated 13 --source "real readings from one 13 A socket at home (one anonymised day)"` showing `[REAL]`; QNX window: `ggai --profile` printing "normal for 18:00". Type `o` → label turns `[REAL + SYNTHETIC overload]`, ggai WARN → REQUEST-TRIP (≈9 s, trips at 11.8 A, below the 13 A rating). Then, **in this order**: `c` (clear the synthetic fault), `echo reset > /dev/gridguard`, then `s` → instant SHORT-CIRCUIT trip. Resetting before `c` trips again immediately | "This is a real evening recorded by my GridGuard board on one thirteen-amp socket at home, replayed into QNX. The AI learned from three months of my own recordings, about two hundred thousand readings, what is normal for each hour. Now I add a synthetic overload on top: the current creeps up, the AI warns within a second and asks for a trip after about nine, before the socket's rating is even reached. A synthetic short circuit trips instantly on the fixed curve, no AI needed." |
| 1:20–1:35 | `ggai --try-escalate` output: five lines ending in "Operation not permitted" | "But what if the AI is wrong, or hacked? It tries to raise the trip limit to a thousand amps, clear a trip, become root, raise its own priority. QNX refuses every single one. And the priority one? Our own test caught that QNX allows it by default, so the image now boots with a lower ceiling for unprivileged processes, and now it's refused too." |
| 1:35–1:55 | `ggai --hog 4 &` then `ggmon -b 200`; zoom on "alarms received: 200 of 200" and avg/max | "Now the AI goes rogue and burns every CPU core. Two hundred short circuits: all two hundred trip, well under a millisecond each. The AI only ever gets the CPU time the protection doesn't need." |
| 1:55–2:10 | `kill -9` the AI; `slog2info` line "AI advisor lost"; `ggmon -b 50` → 50 of 50 | "And if the AI crashes? The QNX kernel closes its connection, the driver logs it, and protection carries on with the fixed curves. Fifty out of fifty." |
| 2:10–2:30 | `compare_priority.sh` summary: rtos vs flat | "Why does this need a real-time OS? Same code, same machine. I only lower the protection to the same priority as the background load. The average goes from about sixty microseconds to two and a half milliseconds, about forty times slower, and the worst case approaches ten milliseconds. On QNX, with the right priorities, the bound holds even with every core busy." |
| 2:30–2:45 | README "QNX-specific technology used" table, then the tutorial page | "Under the hood: a resource manager, kernel pulses and message passing, real-time priorities, per-client security checks, locked-down abilities and boot customization. Every one is mapped to its source file, and there's a codelab for writing your first QNX driver." |
| 2:45–2:50 | GitHub repo page, with a small closing caption: "Narration: AI text-to-speech. All footage recorded on QNX 8.0 and the author's GridGuard board." | "GridGuard. Protection you can trust, with AI that can only help. Code's on GitHub, MIT licensed. Thanks for watching." |

## Commands, in recording order

Use pane R (right) for the commands and pane L (left) for the live views.

```sh
# pane R: before recording, make the AI visible in a terminal instead of the boot one
slay -f ggai; ggai -U 521:521          # (pane L) prints LEARNING ... ok ... WARN ...

# 0:45 jam
echo reset > /dev/gridguard
echo "ramp 4 10000" > /dev/gridguard; ggmon -W 30
#   (no-AI comparison: show the line from test_ai_guard.sh section 2, or record it before)

# 1:20 leash
ggai -U 521:521 --try-escalate

# 1:35 rogue AI
echo reset > /dev/gridguard
ggai -U 521:521 --hog 4 > /dev/null &  # after 7 s:
ggmon -b 200

# 1:55 crash
kill -9 %1        # the backgrounded ggai
slog2info -b gridguard | grep "AI advisor lost"
ggmon -b 50

# 2:10 priority comparison (takes a minute; cut the waiting)
sh compare_priority.sh
```

## Upload

YouTube → Create → Upload video → Visibility: **Public**. Title:
"GridGuard: AI-assisted power protection on QNX 8.0 (QNX Global
Hackathon)". Put the GitHub link in the description.
