#!/bin/sh
# Acceptance test: "AI that QNX keeps on a leash".
# Run as root on the QNX 8.0 target, from the folder with the binaries
# (or on the GridGuard boot image, where they are in /system/bin):
#     sh test_ai_guard.sh 2>&1 | tee ai_guard.log
#
# Checks, in order:
#   1. the AI advisor cannot raise limits, clear trips, write commands,
#      become root or raise its priority (EPERM)
#  1b. neither can any other unprivileged process: commands are an
#      allowlist (root and -C uids), not a denylist of the AI
#   2. without the AI, a jamming motor trips on the fixed I2t curve
#   3. with the AI, the same jam is tripped earlier, on the AI's request
#   4. an AI that burns every CPU does not slow the protection down
#   5. killing the AI (kill -9) is noticed and protection carries on
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
T=/tmp/gg_ai_guard; mkdir -p $T
pass=0; fail=0
check() {
    if [ "$1" -eq 0 ]; then echo "PASS: $2"; pass=$((pass + 1))
    else                    echo "FAIL: $2"; fail=$((fail + 1)); fi
}
secs() { sed -n 's/^TRIP after \([0-9.]*\) s.*/\1/p' "$1"; }

echo "== setup: fresh gridguardd as uid 520, no advisor running"
slay -f ggai >/dev/null 2>&1
slay -f gridguardd >/dev/null 2>&1
sleep 1
gridguardd -s sim -U 520:520 -C 522 > /dev/null 2>&1 < /dev/null &
sleep 1
[ -e /dev/gridguard ]; check $? "/dev/gridguard present"

echo
echo "== 1. the AI advisor tries forbidden things"
ggai -U 521:521 --try-escalate
check $? "every forbidden request refused"
denied=$(slog2info -b gridguard | grep -c "DENIED: AI advisor")
echo "   slog2 DENIED lines: $denied"
slog2info -b gridguard | grep "DENIED: AI advisor" | tail -n 3
[ "$denied" -ge 3 ]
check $? "each refused request is logged to slog2 (DENIED)"
echo "   procnto options: $(pidin -p 1 arg 2>/dev/null | grep -o -- '-P [0-9]*' | head -n 1)"

echo
echo "== 1b. a different unprivileged process (uid 600, not the AI) tries the same"
ggai -U 600:600 --try-escalate
check $? "uid 600 is refused too (allowlist, not a denylist)"
other=$(slog2info -b gridguard | grep -c "DENIED: uid 600")
echo "   slog2 DENIED lines for uid 600: $other"
[ "$other" -ge 3 ]
check $? "uid 600's refused requests are logged to slog2"

echo
echo "== 2. baseline WITHOUT AI: motor jams (+4 A over 10 s)"
echo reset > /dev/gridguard
echo "ramp 4 10000" > /dev/gridguard
ggmon -W 30 | tee $T/noai.txt
grep -q THERMAL-OVERLOAD $T/noai.txt
check $? "fixed I2t curve trips on its own"
echo reset > /dev/gridguard
sleep 2

echo
echo "== 3. WITH AI: same jam, after the AI learned the normal load (5 s)"
ggai -U 521:521 > $T/ggai.log 2>&1 &
AI=$!
sleep 7
echo "ramp 4 10000" > /dev/gridguard
ggmon -W 30 | tee $T/ai.txt
grep -q AI-REQUESTED $T/ai.txt
check $? "AI requested the trip"
t_noai=$(secs $T/noai.txt); t_ai=$(secs $T/ai.txt)
echo "   trip after ${t_ai:-?} s with AI vs ${t_noai:-?} s with the fixed curve"
awk -v a="${t_ai:-99}" -v b="${t_noai:-0}" 'BEGIN { exit !(a + 2 < b) }'
check $? "AI trip is at least 2 s earlier"
echo "   ggai said:"; grep -E "WARN|REQUEST" $T/ggai.log | head -n 4
echo reset > /dev/gridguard
kill $AI 2>/dev/null
sleep 1

echo
echo "== 4. misbehaving AI: burns every CPU at its own priority"
ggai -U 521:521 --hog 4 > /dev/null 2>&1 &
AI=$!
sleep 7
ggmon -b 200 | tee $T/hog.txt
grep -q "alarms received: 200 of 200" $T/hog.txt
check $? "all 200 short-circuit alarms delivered while the AI hogs the CPU"
grep -q "deadline 1 .*: 200 of 200 met" $T/hog.txt
check $? "GridGuard's 1 ms relay deadline met 200/200 while the AI hogs the CPU"

echo
echo "== 5. the AI crashes (kill -9)"
lost_before=$(slog2info -b gridguard | grep -c "AI advisor lost")
kill -9 $AI
sleep 1
slog2info -b gridguard | grep "AI advisor lost" | tail -n 1
lost_after=$(slog2info -b gridguard | grep -c "AI advisor lost")
[ "$lost_after" -gt "$lost_before" ]
check $? "gridguardd noticed the advisor is gone (kill -9)"
grep "ai advisor" /dev/gridguard
ggmon -b 50 | tee $T/afterkill.txt
grep -q "alarms received: 50 of 50" $T/afterkill.txt
check $? "protection still trips on every short circuit"
grep -q "deadline 1 .*: 50 of 50 met" $T/afterkill.txt
check $? "1 ms relay deadline met 50/50 after the AI was killed"

echo
echo "== denied requests logged by gridguardd"
slog2info -b gridguard | grep DENIED | tail -n 5

echo
echo "RESULT: $pass passed, $fail failed"

# leave the target as it boots: advisor running again (the web panel,
# uid 522, is already allowed by -C 522 above)
ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
[ $fail -eq 0 ]
