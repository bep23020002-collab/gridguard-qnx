#!/bin/sh
# Paced, self-explaining demo for screen recording (docs/VIDEO_SCRIPT.md).
# Run as root on the GridGuard boot image (gridguardd + ggai started at boot):
#     sh /tmp/record_demo.sh
# Each scene starts with a banner "SCENE n" so the video can be cut by it.
# Takes about 5 minutes; waiting is cut in editing.
cd "$(dirname "$0")"
PATH=.:/system/bin:$PATH
P=${PAUSE:-3}

banner() {
    clear
    echo
    echo "  =============================================================="
    echo "   SCENE $1"
    echo "   $2"
    echo "  =============================================================="
    echo
    sleep $P
}
run() { echo "# $*"; sh -c "$*"; }

banner 1 "QNX 8.0 boots straight into protection - driver and AI as unprivileged users"
run "uname -a"
run "pidin -p gridguardd -f aUN"
run "pidin -p ggai -f aUN"
run "ls -l /dev/gridguard"
run "cat /dev/gridguard"
sleep $((P * 2))

banner 2 "A motor starts to jam (+4 A over 10 s on a 5 A circuit) - WITHOUT the AI"
slay -f ggai >/dev/null 2>&1; sleep 1
run "echo reset > /dev/gridguard"
run "echo 'ramp 4 10000' > /dev/gridguard; ggmon -W 30"
sleep $P

banner 3 "Same jam WITH the AI advisor (it learns normal load for 5 s first)"
run "echo reset > /dev/gridguard"
ggai -U 521:521 &
AI=$!
sleep 7
run "echo 'ramp 4 10000' > /dev/gridguard; ggmon -W 30"
sleep $P
kill $AI 2>/dev/null; wait $AI 2>/dev/null
run "echo reset > /dev/gridguard"
sleep $P

banner 4 "The AI tries to escalate - QNX refuses every request"
run "ggai -U 521:521 --try-escalate"
run "slog2info -b gridguard | grep DENIED | tail -n 3"
sleep $((P * 2))

banner 5 "Rogue AI burns every CPU - 200 forced short circuits"
ggai -U 521:521 --hog 4 > /dev/null 2>&1 < /dev/null &
AI=$!
sleep 7
run "ggmon -b 200"
sleep $((P * 2))

banner 6 "The AI crashes (kill -9) - protection carries on"
run "kill -9 $AI"
sleep 1
run "slog2info -b gridguard | grep 'AI advisor lost' | tail -n 1"
run "grep 'ai advisor' /dev/gridguard"
run "ggmon -b 50"
sleep $((P * 2))

banner 7 "Why a real-time OS: same code, only the priorities differ"
run "ROUNDS=200 sh compare_priority.sh 2>/dev/null | sed -n '/== summary/,\$p'"
sleep $((P * 3))

banner 8 "Restoring the boot-time setup"
slay -f gridguardd >/dev/null 2>&1; sleep 1
gridguardd -s sim -U 520:520 > /dev/null 2>&1 < /dev/null &
sleep 1
ggai -U 521:521 > /dev/null 2>&1 < /dev/null &
sleep 1
run "grep -E 'state|ai advisor' /dev/gridguard"
echo
echo "  END OF DEMO"
