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
FAULT_MS=${FAULT_MS:-20}   # length of each forced short circuit (ggmon -L)
T=/tmp/gg_soak; mkdir -p $T
end=$(( $(date +%s) + HOURS * 3600 ))
tot=0; miss=0; d1=0; d2=0; cyc=0
: > $T/misses.log
for ph in idle load hog; do eval "t_$ph=0 m_$ph=0 a_$ph=0 b_$ph=0"; done

count() {   # $1 = ggmon output file, $2 = phase name
    r=$(sed -n 's/^alarms received: \([0-9]*\) of \([0-9]*\).*/\1 \2/p' "$1")
    m1=$(sed -n 's/^deadline 1 .*: \([0-9]*\) of \([0-9]*\) met.*/\1/p' "$1")
    m2=$(sed -n 's/^deadline 2 .*: \([0-9]*\) of \([0-9]*\) met.*/\1/p' "$1")
    f=$1; ph=$2
    set -- $r
    n=${2:-0}; got=${1:-0}
    tot=$((tot + n)); miss=$((miss + n - got))
    d1=$((d1 + ${m1:-0})); d2=$((d2 + ${m2:-0}))
    eval "t_$ph=\$((t_$ph + n)) m_$ph=\$((m_$ph + n - got)) a_$ph=\$((a_$ph + ${m1:-0})) b_$ph=\$((b_$ph + ${m2:-0}))"
    # keep the details of any round that was not perfect
    if [ $((n - got)) -ne 0 ] || [ "${m1:-0}" -ne "$n" ] || [ "${m2:-0}" -ne "$n" ]; then
        { echo "== cycle $cyc phase $ph"; cat "$f"; cat "$f.err" 2>/dev/null; } >> $T/misses.log
    fi
}

while [ "$(date +%s)" -lt "$end" ]; do
    cyc=$((cyc + 1))
    ggmon -b 1000 -L $FAULT_MS > $T/idle.txt 2>$T/idle.txt.err; count $T/idle.txt idle
    ggload > /dev/null 2>&1 < /dev/null & L=$!
    ggmon -b 1000 -L $FAULT_MS > $T/load.txt 2>$T/load.txt.err; count $T/load.txt load
    kill $L; wait $L 2>/dev/null
    slay -f ggai >/dev/null 2>&1
    ggai -U 521:521 --hog 4 > /dev/null 2>&1 < /dev/null & A=$!
    sleep 2
    ggmon -b 1000 -L $FAULT_MS > $T/hog.txt 2>$T/hog.txt.err; count $T/hog.txt hog
    kill -9 $A 2>/dev/null; wait $A 2>/dev/null
    ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
    echo "$(date '+%H:%M') cycle $cyc: $tot short circuits, $miss without alarm, deadline 1 met $d1, deadline 2 met $d2"
done
echo
echo "SOAK RESULT ($FAULT_MS ms faults): $cyc cycles, $tot forced short circuits, alarms missing: $miss,"
echo "  deadline 1 (relay <= 1 ms after detection) met $d1 / $tot,"
echo "  deadline 2 (relay <= 10 ms after the fault) met $d2 / $tot"
for ph in idle load hog; do
    eval "echo \"  $ph: \$t_$ph faults, \$m_$ph without alarm, deadline 1 met \$a_$ph, deadline 2 met \$b_$ph\""
done
echo "  details of every imperfect round: $T/misses.log"
slog2info -b gridguard | grep -c "AI advisor lost" | sed 's/^/  "AI advisor lost" lines still in the slog2 buffer: /'
