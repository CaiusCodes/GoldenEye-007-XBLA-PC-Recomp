#!/bin/bash
# Fresh N-copy online co-op match (Git Bash): stop the test copies, copy the new build into
# mp-test/COOPA..D, reset their userdata from mp-test/HFS, start them in one System Link match (kept running).
# Usage: coopn.sh <n> <tag> [extra game args...]   env NET_STAGE (default 33 = Dam; 0 = the lobby's Co-op row)
# Test copies run windowed with --ge_mouselook_enable=false (netn.py); never while someone plays on this PC.
set -u
n=$1; tag=$2; shift 2
S="$(cd "$(dirname "$0")" && pwd)"
M="${GE_COOP_TEST_DIR:-$S/../../../mp-test}"
BUILD="${GE_COOP_BUILD:-$S/../../out/build/win-amd64-release/GoldenEye 007.exe}"
# In a lane (lane.sh): the build publish.sh put out last.
if [ -n "${GE_COOP_LANE:-}" ] && [ -z "${GE_COOP_BUILD:-}" ]; then BUILD="$(cat "$S/../../../mp-test/COOPBUILD/current.txt")/GoldenEye 007.exe"; fi
cd "$S" || exit 1
powershell -NoProfile -ExecutionPolicy Bypass -File stopcopies.ps1
sleep 1
for c in COOPA COOPB COOPC COOPD; do
  test -d "$M/$c" || continue
  # A stopped copy can hold its files for a few seconds more.
  for i in 1 2 3 4 5 6 7 8; do cp "$BUILD" "$(dirname "$BUILD")"/*.dll "$M/$c/" 2>/dev/null && break; sleep 2; done
  cmp -s "$BUILD" "$M/$c/GoldenEye 007.exe" || { echo "$c: the build could not be copied"; exit 1; }
  rm -rf "$M/$c/userdata" "$M/$c/screenshots"
  cp -r "$M/HFS/userdata" "$M/$c/" || exit 1
done
timeout 500 python -I netn.py "$n" "$tag" "$@" 2>&1 | grep -v "^$" | tail -14
