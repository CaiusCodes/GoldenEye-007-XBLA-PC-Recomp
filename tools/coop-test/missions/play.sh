#!/bin/bash
# One mission played by its script, two copies on this PC (three for lane4's fac3, depot3, dec3, alec3: COPIES=3).
# missions/play.sh <lane 1-8> <stage> <difficulty 0-2> <tag> <laneN/script.py> [script args]    env EXTRA = more game args, SKIP=false = play the intro, GOD=false
cd "$(dirname "$0")/.." || exit 1
lane=$1 stage=$2 diff=$3 tag=$4 script=$5; shift 5
source lane.sh "$lane" >/dev/null
powershell -NoProfile -ExecutionPolicy Bypass -File stopcopies.ps1 >/dev/null 2>&1; sleep 2
cp "missions/$(dirname "$script")"/*.py "$R/"
NET_STAGE=$stage bash coopn.sh "${COPIES:-2}" "$tag" --ge_coop_test_difficulty="$diff" --ge_coop_skip_intro="${SKIP:-true}" --ge_coop_test_god="${GOD:-true}" $EXTRA | tail -1
python -u -I "$R/$(basename "$script")" "$TOOLS" "$M" "$R" "$tag" "$@" 2>&1 | tee "$R/$tag.txt"
