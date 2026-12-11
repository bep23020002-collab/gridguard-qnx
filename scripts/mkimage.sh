#!/bin/bash
# Build a QNX 8.0 x86_64 VirtualBox image with GridGuard baked in:
# the binaries go into /system/bin and gridguardd starts at boot as an
# unprivileged user (boot customization through mkqnximage snippets).
#
#   source ~/qnx800/qnxsdp-env.sh        (Windows: run qnxsdp-env.bat, then bash)
#   scripts/mkimage.sh ~/qnxvm/gridguard  # an existing or new mkqnximage dir
#
# First build in a new dir also needs your ssh key, e.g.
#   EXTRA="--ssh-ident=$HOME/.ssh/id_ed25519.pub" scripts/mkimage.sh DIR
# Add --run to EXTRA to boot it right away.
set -e
repo=$(cd "$(dirname "$0")/.." && pwd)
dir=${1:?usage: scripts/mkimage.sh <mkqnximage-dir>}

make -C "$repo"
mkdir -p "$dir/local/snippets" "$dir/local/gridguard"
cp "$repo"/build/x86_64/gridguardd "$repo"/build/x86_64/ggmon \
   "$repo"/build/x86_64/ggload "$repo"/build/x86_64/ggai \
   "$repo"/build/x86_64/ggpanel "$repo"/build/x86_64/ggweb "$dir/local/gridguard/"
cp "$QNX_TARGET"/x86_64/usr/bin/traceprinter "$dir/local/gridguard/"
cp "$repo"/image/system_files.custom "$repo"/image/post_start.custom \
   "$repo"/image/options.gridguard "$dir/local/snippets/"

cd "$dir"
mkqnximage --type=vbox --arch=x86_64 --build $EXTRA
