#!/bin/sh
# The AI advisor against a standard motor-protection curve.
# Restarts gridguardd with the IEC class-10 style thermal image (-c class10),
# then runs the same simulated jam (+4 A over 10 s on a 5 A motor) twice:
# without the AI (the class-10 curve trips on its own, after minutes) and
# with the AI. Run as root; takes about 6 minutes.
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
T=/tmp/gg_class10; mkdir -p $T
secs() { sed -n 's/^TRIP after \([0-9.]*\) s.*/\1/p' "$1"; }

slay -f ggai >/dev/null 2>&1
slay -f gridguardd >/dev/null 2>&1
sleep 1
gridguardd -s sim -c class10 -U 520:520 > /dev/null 2>&1 < /dev/null &
sleep 2
grep -E "limits" /dev/gridguard

echo "== jam WITHOUT the AI: wait for the class-10 curve (up to 8 min)"
echo reset > /dev/gridguard
echo "ramp 4 10000" > /dev/gridguard
ggmon -W 480 | tee $T/noai.txt
echo reset > /dev/gridguard
sleep 5

echo "== same jam WITH the AI"
ggai -U 521:521 > $T/ggai.log 2>&1 < /dev/null &
AI=$!
sleep 7
echo "ramp 4 10000" > /dev/gridguard
ggmon -W 60 | tee $T/ai.txt
kill $AI 2>/dev/null

a=$(secs $T/ai.txt); b=$(secs $T/noai.txt)
echo
echo "RESULT: AI-requested trip after ${a:-?} s; class-10 curve alone after ${b:-?} s"

# restore the boot configuration
echo reset > /dev/gridguard
slay -f gridguardd >/dev/null 2>&1
sleep 1
gridguardd -s sim -U 520:520 > /dev/null 2>&1 < /dev/null &
sleep 1
ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
