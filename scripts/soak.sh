#!/bin/sh
# Soak test: hours of forced short circuits under changing load, counting
# GridGuard's own deadlines met / missed (no QNX timing figures, licence
# 4.6(i)). Run as root on the boot image, e.g. overnight:
#     HOURS=8 sh soak.sh > /tmp/soak.log 2>&1 &
# Each cycle: 1000 short circuits idle, 1000 with every CPU busy (ggload),
# 1000 with the AI hogging every CPU, then the AI is killed and restarted.
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
HOURS=${HOURS:-8}
T=/tmp/gg_soak; mkdir -p $T
end=$(( $(date +%s) + HOURS * 3600 ))
tot=0; miss=0; d1=0; d2=0; cyc=0

count() {   # $1 = ggmon output file
    r=$(sed -n 's/^alarms received: \([0-9]*\) of \([0-9]*\).*/\1 \2/p' "$1")
    m1=$(sed -n 's/^deadline 1 .*: \([0-9]*\) of \([0-9]*\) met.*/\1/p' "$1")
    m2=$(sed -n 's/^deadline 2 .*: \([0-9]*\) of \([0-9]*\) met.*/\1/p' "$1")
    set -- $r
    tot=$((tot + ${2:-0})); miss=$((miss + ${2:-0} - ${1:-0}))
    d1=$((d1 + ${m1:-0})); d2=$((d2 + ${m2:-0}))
}

while [ "$(date +%s)" -lt "$end" ]; do
    cyc=$((cyc + 1))
    ggmon -b 1000 > $T/idle.txt 2>/dev/null; count $T/idle.txt
    ggload > /dev/null 2>&1 < /dev/null & L=$!
    ggmon -b 1000 > $T/load.txt 2>/dev/null; count $T/load.txt
    kill $L; wait $L 2>/dev/null
    slay -f ggai >/dev/null 2>&1
    ggai -U 521:521 --hog 4 > /dev/null 2>&1 < /dev/null & A=$!
    sleep 2
    ggmon -b 1000 > $T/hog.txt 2>/dev/null; count $T/hog.txt
    kill -9 $A 2>/dev/null; wait $A 2>/dev/null
    ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
    echo "$(date '+%H:%M') cycle $cyc: $tot short circuits, $miss without alarm, deadline 1 met $d1, deadline 2 met $d2"
done
echo
echo "SOAK RESULT: $cyc cycles, $tot forced short circuits, alarms missing: $miss,"
echo "  deadline 1 (relay <= 1 ms after detection) met $d1 / $tot,"
echo "  deadline 2 (relay <= 10 ms after the fault) met $d2 / $tot"
slog2info -b gridguard | grep -c "AI advisor lost" | sed 's/^/  AI advisor crashes survived: /'
