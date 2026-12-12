#!/bin/sh
# Test of the optional trip output (gridguardd -T ip:port[:token]).
# Run as root on the QNX 8.0 target, like test_ai_guard.sh:
#     sh test_tripout.sh 2>&1 | tee tripout.log
#
#   1. a bad -T argument is refused at start-up
#   2. without -T nothing is sent (the option is off by default)
#   3. with -T, a trip sends "OPEN,..." 5 times, logged to slog2
# At the end the boot-image settings are restored (sim, -C 522, ggai).
# To see the packets themselves, point -T at a listener, e.g. the
# Windows relay (tools/udp_relay.py) or "nc -lu 5006" on another host.
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
pass=0; fail=0
check() {
    if [ "$1" -eq 0 ]; then echo "PASS: $2"; pass=$((pass + 1))
    else                    echo "FAIL: $2"; fail=$((fail + 1)); fi
}
sent_lines() { slog2info -b gridguard 2>/dev/null | grep -c "trip output: OPEN"; }
restart() {
    slay -f gridguardd >/dev/null 2>&1; sleep 1
    gridguardd -s sim -U 520:520 -C 522 "$@" > /dev/null 2>&1 < /dev/null &
    sleep 1
}

slay -f ggai >/dev/null 2>&1

echo "== 1. bad -T arguments are refused"
bad=0
for a in "nohost" "10.0.0.1" "10.0.0.1:0" "10.0.0.1:99999" "x.y:5006" "10.0.0.1:5006:" "10.0.0.1:5006:a,b"; do
    # a rejected -T exits at once; an accepted one would keep running
    gridguardd -s sim -T "$a" -U 520:520 > /dev/null 2>&1 < /dev/null &
    p=$!; sleep 1
    if kill -0 $p 2>/dev/null; then echo "   accepted: $a"; bad=1; kill $p; fi
done
[ $bad -eq 0 ]; check $? "every malformed -T is rejected (usage, exit 1)"

echo
echo "== 2. default: no -T, a trip sends nothing"
restart
before=$(sent_lines)
echo "inject 40 200" > /dev/gridguard; sleep 1
after=$(sent_lines)
echo "   'trip output' slog2 lines: $before -> $after"
[ "$after" -eq "$before" ]; check $? "no trip output without -T"
echo reset > /dev/gridguard

echo
echo "== 3. -T 127.0.0.1:5006:test, a short circuit trips"
restart -T 127.0.0.1:5006:test
slog2info -b gridguard | grep "trip output enabled" | tail -n 1
before=$(sent_lines)
echo "inject 40 200" > /dev/gridguard; sleep 1
after=$(sent_lines)
slog2info -b gridguard | grep "trip output: OPEN" | tail -n 1
[ "$after" -eq $((before + 1)) ]; check $? "one OPEN burst per trip"
slog2info -b gridguard | grep "trip output: OPEN" | tail -n 1 | grep -q "SHORT-CIRCUIT, trip 1) sent 5/5"
check $? "the burst names the reason and was sent 5/5"
echo reset > /dev/gridguard; sleep 1
echo "inject 40 200" > /dev/gridguard; sleep 1
slog2info -b gridguard | grep "trip output: OPEN" | tail -n 1 | grep -q "trip 2) sent 5/5"
check $? "the next trip sends again (trip 2)"

echo
echo "== restore boot settings"
echo reset > /dev/gridguard
restart
ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
sleep 1
echo
echo "RESULT: $pass passed, $fail failed"
[ $fail -eq 0 ]
