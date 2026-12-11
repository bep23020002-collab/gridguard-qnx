#!/bin/sh
# Same code, same system, only the priorities differ.
#
#   rtos : sampler SCHED_FIFO 50, relay 60, CPU load at 10   (GridGuard default)
#   flat : sampler and relay at 10, the same level as the CPU load
#          (what you get when protection is "just another process")
#
# Run as root on the QNX 8.0 target:
#     sh compare_priority.sh 2>&1 | tee compare_priority.log
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
T=/tmp/gg_compare; mkdir -p $T
ROUNDS=${ROUNDS:-200}

run() {   # $1 = name, $2 = sampler prio, $3 = relay prio
    echo
    echo "== $1: sampler prio $2, relay prio $3, every CPU busy at prio 10"
    slay -f ggai >/dev/null 2>&1
    slay -f gridguardd >/dev/null 2>&1
    sleep 1
    gridguardd -s sim -q $2 -U 520:520 > /dev/null 2>&1 < /dev/null &
    sleep 1
    ggload > /dev/null 2>&1 < /dev/null &
    LOAD=$!
    sleep 1
    ggmon -b $ROUNDS -q $3 2>$T/$1.err | tee $T/$1.txt
    kill $LOAD
    wait $LOAD 2>/dev/null
    echo "   missed rounds: $(grep -c MISSED $T/$1.err)"
}

run rtos 50 60
run flat 10 10

echo
echo "== summary (GridGuard deadlines met under full CPU load)"
for m in rtos flat; do
    echo "--- $m"
    grep -E "alarms received|deadline" $T/$m.txt
done

# leave the normal configuration running
slay -f gridguardd >/dev/null 2>&1
sleep 1
gridguardd -s sim -U 520:520 > /dev/null 2>&1 < /dev/null &
sleep 1
ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
echo
echo "gridguardd and ggai restarted with default priorities"
