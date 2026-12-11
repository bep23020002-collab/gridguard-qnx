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

## Shot list and voice-over (edited from recordings A and B)

Recording A is `scripts/record_demo.sh` (scenes 1–7, cut by their banners);
recording B is the real-data replay. The slides are in `video/build/`
(outside the repository). The voice-over is AI text-to-speech, disclosed
on the end card and in the YouTube description. Results are said as
**deadlines met**, never as QNX timing figures (QNX licence 4.6(i)).

| Time | On screen | Voice-over |
|---|---|---|
| 0:00–0:06 | Real board clip: GridGuard board on the socket, OLED readings change | "This is my GridGuard board. It has measured one socket in my home since July: two hundred thousand readings." |
| 0:06–0:13 | Slide: delivery robot wheel jams on a door threshold → current creeps up → "fixed curve: trips at ~13 s" | "Robots fail the same way: a wheel jams, the motor current creeps up, and a fixed thermal curve waits thirteen seconds to cut the power." |
| 0:13–0:23 | A2 scene 3, left pane ggpanel: AI ok → WARN → REQUEST TRIP, RELAY OPEN; caption "AI: ~6 s / fixed curve: ~13 s (simulated jam)" | "GridGuard runs on QNX 8.0. Its on-device AI learns what normal looks like, and asks for the trip about seven seconds earlier, before the current even reaches the rating." |
| 0:23–0:30 | Quick cuts: try-escalate all EPERM; "deadline 1 ... 200 of 200 met" with the AI hogging; "AI advisor lost - protection continues" | "And QNX makes sure the AI can only make it stop sooner: it can't raise a limit, it can't slow the relay, and if it dies, protection carries on." |
| 0:30–0:45 | Architecture slide | "Under the hood: a QNX resource manager samples the current a thousand times a second, with fixed protection curves. The AI has two small models: one learns the motor's normal current in seconds, one was trained on two hundred thousand real readings from my board. It may only warn or request a trip." |
| 0:45–0:55 | A, scene 1: uid 520 and 521, `cat /dev/gridguard` | "QNX boots straight into protection. The driver and the AI each run as their own unprivileged user." |
| 0:55–1:25 | A, scenes 2 and 3: jam without AI → TRIP after ~13 s; with AI → WARN, REQUEST-TRIP, TRIP after ~6 s | "A motor starts to jam. Without the AI, the fixed thermal curve trips after thirteen seconds. With the AI, it spots the abnormal rise, warns, and asks for a trip after about six seconds, before the current even reaches the rating." |
| 1:25–1:40 | A, scene 4: try-escalate, five lines of "Operation not permitted" | "What if the AI is wrong, or hacked? It tries to raise the trip limit, clear a trip, become root, raise its priority. QNX refuses every request, and each one is logged." |
| 1:40–1:55 | A, scene 5: hog, "deadline 1 ... 200 of 200 met" | "Now the AI goes rogue and burns every CPU core. Two hundred short circuits: GridGuard meets its one-millisecond deadline every single time." |
| 1:55–2:08 | A, scene 6: kill -9, "AI advisor lost", 50 of 50 | "And if the AI crashes, the kernel closes its connection, the driver logs it, and protection carries on." |
| 2:08–2:25 | A, scene 7: compare summary, rtos vs flat | "Why a real-time OS? Same code, same machine. Only the priorities change, and with flat priorities GridGuard meets its one-millisecond deadline only about forty times out of two hundred. With QNX priorities, every time." |
| 2:25–2:40 | B: [REAL] replay, then [REAL + SYNTHETIC overload] → REQUEST-TRIP → trip | "This is a real day from my board, replayed into QNX. The AI calls it normal. Add a synthetic overload, and it asks for the trip before the socket's rating is reached." |
| 2:40–2:50 | QNX technology slide, then end card | "Resource manager, message passing, real-time priorities, security policy and boot customization, all mapped to the code on GitHub. Thanks for watching." |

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
