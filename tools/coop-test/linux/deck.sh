#!/bin/bash
# On the Deck: deck.sh <runtime dir of an unpacked Linux release> <package assets dir> <n> <tag> <stage> <script|-> [args]
# Fresh copies in ~/ge-test/coop/M/COOPA.., one match on loopback, small windows on the desktop.
set -u
RUN=$1 ASSETS=$2 N=$3 TAG=$4 STAGE=$5 SCRIPT=$6; shift 6
export XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
export DISPLAY=:0 WAYLAND_DISPLAY=wayland-0 XAUTHORITY="$(ls /run/user/1000/xauth_* 2>/dev/null | head -1)"
T=~/ge-test/coop; M=$T/M; mkdir -p $M $T/out
for c in $(echo COOPA COOPB COOPC COOPD | cut -d' ' -f1-$N); do
  rm -rf "$M/$c"; mkdir -p "$M/$c"; cp -r "$RUN"/. "$M/$c/"; rm -rf "$M/$c/logs" "$M/$c/screenshots"
  mkdir -p "$M/$c/logs"; ln -s "$ASSETS" "$M/$c/assets"
done
NET_STAGE=$STAGE python3 $T/deckrun.py "$M" "$N" "$TAG" "$SCRIPT" "$@" > $T/out/$TAG.txt 2>&1
echo "== ended $(date)" >> $T/out/$TAG.txt
rm -f /dev/shm/xenia_memory_*
