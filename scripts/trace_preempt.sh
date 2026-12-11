#!/bin/sh
# Kernel-trace evidence: while a misbehaving AI (ggai --hog 4) keeps every
# CPU busy, GridGuard's relay thread (priority 60) is woken by the driver's
# pulse and runs at once. Needs procnto-instr (the GridGuard image uses
# procnto-smp-instr). Run as root:
#     sh trace_preempt.sh 2>&1 | tee trace_preempt.log
#
# Output is an ORDER of kernel events for GridGuard's own threads, with the
# timestamps removed: it shows what GridGuard's software did, not how fast
# QNX is (QNX licence 4.6(i)).
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
T=/tmp/gg_trace; mkdir -p $T; rm -f $T/*

echo "== start a CPU-hogging AI (4 busy threads at priority 8)"
slay -f ggai >/dev/null 2>&1
ggai -U 521:521 --hog 4 > /dev/null 2>&1 < /dev/null &
AI=$!
sleep 3

echo "== trace 3 s of kernel events while 5 short circuits are forced"
tracelogger -s 3 -f $T/gg.kev > $T/tracelogger.out 2>&1 &
TL=$!
sleep 0.5
ggmon -b 5 > $T/ggmon.txt 2>&1 &
MON=$!
wait $MON
wait $TL
kill $AI 2>/dev/null

echo "== decode"
traceprinter -f $T/gg.kev > $T/trace.txt 2>&1
echo "   kernel events recorded: $(wc -l < $T/trace.txt)"
cat $T/ggmon.txt | grep -E "alarms received|deadline"

# Thread-state events carry only pid:/tid:, not program names, so match by pid.
echo "== GridGuard threads seen in the trace"
echo "   ggmon (pid $MON): $(grep -c "pid:$MON " $T/trace.txt) event lines"
echo "   ggai  (pid $AI): $(grep -c "pid:$AI " $T/trace.txt) event lines"

echo "== excerpt: thread state changes of ggmon (relay, prio 60) and ggai (hog, prio 8)"
echo "   (timestamps removed; read top to bottom as the order of events)"
grep -E "THRUNNING|THREADY|THRECEIVE|THREPLY|THSIGWAITINFO|PULSE" $T/trace.txt \
  | grep -E "pid:($MON|$AI) " \
  | grep -B 2 "pid:$MON " \
  | sed -E 's/^t:0x[0-9a-fA-F]+ *//; s/[0-9]+\.[0-9]+ *(us|ms|s)//g' \
  | head -n 60 > $T/excerpt.txt
cat $T/excerpt.txt
echo
echo "Full decoded trace: $T/trace.txt (keep it local; publish only the excerpt)"
