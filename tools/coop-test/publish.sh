#!/bin/bash
# Puts this checkout's build out for the lanes (mp-test/COOPBUILD/<commit>-<time>, named in current.txt): a match
# started after this uses it, matches already running keep theirs.
set -eu
S="$(cd "$(dirname "$0")" && pwd)"
B="$S/../../out/build/win-amd64-release"
D="$(cd "$S/../../../mp-test" && pwd -W)/COOPBUILD"
N="$D/$(git -C "$S" rev-parse --short HEAD)-$(date +%H%M%S)"
mkdir -p "$N"
cp "$B/GoldenEye 007.exe" "$B"/*.dll "$N/"
echo "$N" > "$D/current.tmp" && mv "$D/current.tmp" "$D/current.txt"
echo "published $N"
