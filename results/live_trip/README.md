# Live trip: QNX opens a real relay (2026-12-13, 23:50 MYT)

Real 230 V current from the GridGuard board (ESP32 + PZEM-004T V3, 100 A
external CT) streamed into gridguardd on the QNX 8.0 VM over UDP. When
QNX tripped, gridguardd `-T` sent `OPEN,...` back through a Windows UDP
relay to the board, and the board's firmware opened its contactor.

Load: a small desk fan. The rating was **lowered for this demo** so the
fan's top speed counts as an overload:

    gridguardd -s udp -r 0.165 -k 0.01 -T <relay>:5006:<token> -U 520:520 -C 522

(the recorded panel shows `rated 0.17 A` because ggweb then printed two
decimals; it now prints three).

| file | what |
|---|---|
| `W_trip.jsonl` | ggweb `/status` at 10 Hz for 120 s (tools/web_capture.py), start-up error line removed |
| `W_trip_relay.log` | the Windows relay: OPEN #1-5 from the end-to-end test (injected short), #6-10 from this run; token masked |
| `W_fan.jsonl` | the night before: same fan, monitor only (no `-T`), low/medium/high then off |

Timeline in `W_trip.jsonl` (t in s from capture start):

| t | event |
|---|---|
| 0-32.6 | fan on low, 0.155-0.156 A, NORMAL |
| 32.95 | switched to high, 0.186 A, OVERLOAD, thermal budget filling |
| 34.27 | TRIPPED THERMAL-OVERLOAD (1.3-1.6 s after the overload began) |
| (23:51:23.914-.998) | relay forwards OPEN #6-10 to the board |
| 35.2 | 0.081 A (the meter refreshes about every 0.5-1 s) |
| 36.5 | 0.000 A until the end: contactor open, fan stopped |

Who did what: QNX (gridguardd) decided to trip; the ESP32 executed the
OPEN. The board's own 1.0 A protection never came near (max 0.186 A).
The AI advisor stayed at "ok" and did not take part in this trip.
The board firmware change (`GRIDGUARD_QNX_TRIP_IN`, off by default) lives
in the private GridGuard FYP firmware, not in this repository; it only
accepts a well-formed OPEN with the right token from the relay's address
and has no way to close the relay.
