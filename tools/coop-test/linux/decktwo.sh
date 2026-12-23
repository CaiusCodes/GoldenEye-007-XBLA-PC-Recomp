#!/bin/bash
# On the Deck: decktwo.sh <runtime dir of an unpacked Linux release> <package assets dir> [game args...]
# A fresh copy in ~/ge-test/coop/M/COOPA, small window on the desktop, served over stdin/stdout by deckserve.py.
set -u
RUN=$1 ASSETS=$2; shift 2
export XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
export DISPLAY=:0 WAYLAND_DISPLAY=wayland-0 XAUTHORITY="$(ls /run/user/1000/xauth_* 2>/dev/null | head -1)"
T=~/ge-test/coop; C=$T/M/COOPA
rm -rf "$C"; mkdir -p "$C"; cp -r "$RUN"/. "$C/"; rm -rf "$C/logs" "$C/screenshots"; mkdir -p "$C/logs"
ln -s "$ASSETS" "$C/assets"
python3 $T/deckserve.py "$C" "$@"
rm -f /dev/shm/xenia_memory_*
