#!/bin/sh
# GridGuard demo on a QNX 8.0 target. Run as root, either from the
# directory that holds the binaries (sh demo.sh) or on an image built with
# scripts/mkimage.sh, where they are in /system/bin and gridguardd is
# already running from boot.
set -e
cd "$(dirname "$0")"
PATH=.:$PATH

echo "== uname";                uname -a
if [ -e /dev/gridguard ]; then
    echo "== resource manager already running (started at boot)"
else
    echo "== start resource manager"
    gridguardd -s sim &
    sleep 1
fi
echo "== it runs unprivileged: uid 520 / qnxuser, all abilities locked"
pidin -p gridguardd -f aUN | head -n 2

echo "== the device is a normal file in the QNX pathname space"
ls -l /dev/gridguard
cat /dev/gridguard

echo "== benchmark: idle system"
ggmon -b 200

echo "== benchmark: every CPU saturated by priority-10 load"
ggload -t 15 & LOAD=$!
sleep 1
ggmon -b 200
wait $LOAD

echo "== thermal overload: ~6 A on a 5 A circuit (inverse-time trip)"
echo "inject 4 10000" > /dev/gridguard
sleep 2
cat /dev/gridguard        # OVERLOAD, thermal budget filling
sleep 5
cat /dev/gridguard        # TRIPPED (THERMAL-OVERLOAD)
echo reset > /dev/gridguard

echo "== kernel log (slog2)"
slog2info -b gridguard | tail -n 10
