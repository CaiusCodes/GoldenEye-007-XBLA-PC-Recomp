#!/bin/bash
# run.sh <n> <tag> <stage> <script|-> [args]: deck.sh as a user unit (ge-coopt), so it outlives the SSH session.
export XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus
systemctl --user is-active -q ge-coopt && { echo "already running"; exit 1; }
systemctl --user reset-failed ge-coopt 2>/dev/null
systemd-run --user --unit=ge-coopt -q /bin/bash ~/ge-test/coop/deck.sh "$HOME/ge-coop/GoldenEye 007/resources/runtime" \
  "$HOME/ge-rel098f/GoldenEye 007/resources/assets" "$@"
