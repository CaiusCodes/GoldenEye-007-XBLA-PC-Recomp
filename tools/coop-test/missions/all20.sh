#!/bin/bash
# All 20 missions by script, several matches side by side. missions/all20.sh <prefix> [lanes, default "1 2 4 7 8"]
# Each lane takes the next mission from the list. Results: mp-test/LANE<n>/results/<prefix><name>.txt + .COOPA/.COOPB.log,
# one line per mission in mp-test/<prefix>-summary.txt (last objectives and match state per PC, crashes).
# ONLY="name name" plays just those. JOIN=1: more lanes for a run already going (same prefix). Never a lane that is playing.
cd "$(dirname "$0")/.." || exit 1
pre=${1:?prefix}; lanes=${2:-1 2 4 7 8}
MP="$(cd ../../../mp-test && pwd)"; SUM="$MP/$pre-summary.txt"; Q="$MP/$pre-queue"; mkdir -p "$Q"
[ -n "$JOIN" ] || { : > "$SUM"; rm -f "$Q"/*; }
# name stage difficulty skip-intro script | groups of steps, split by ;
list='archives 24 2 true lane2/arch.py|HUNT=27,19,4,6,25 room out hunt;mish;die;safe;HUNT=8,7,24,16,17,28,29,18,12,11,27,2,9,10 hunt;lead;exit
bunker2 27 2 true lane2/bunk2.py|key door g18 lists tape;keys;safe;cams;death;nat exit
frigate 26 0 false lane1/frigate.py|
silo 20 2 false lane1/silo.py|
bunker1 9 2 true lane1/bunker1.py|
surface1 36 2 true lane8/surface1.py|
train 25 2 true lane3/m_train.py|brakes=guest death xenia
jungle 37 2 true lane3/m_jungle.py|die=both end=guest
cradle 41 2 true lane3/m_cradle.py|die=both end=host
statue 22 2 true lane8/statue.py|
egyptian 32 2 true lane8/egyptian.py|
aztec 28 2 true lane8/aztec.py|
depot 30 2 true lane8/depot.py|
control 23 2 true lane4/control.py|
caverns 39 2 true lane4/caverns.py|
surface2 43 2 true lane2/surf2.py|
streets 29 2 true lane3/m_streets.py|die=both end=host
runway 35 2 true ../objrun.py|
facility 34 2 true ../objfac.py|
dam 33 2 true ../objdam.py|'
[ -n "$JOIN" ] || { i=10; while IFS= read -r l; do n=${l%% *}; [ -n "$ONLY" ] && [[ " $ONLY " != *" $n "* ]] && continue; echo "$l" > "$Q/$i"; i=$((i+1)); done <<< "$list"; }
one() {  # lane, line
  local lane=$1 head=${2%%|*} steps=${2#*|}; set -- $head; local name=$1 st=$2 df=$3 skip=$4 sc=$5 tag=$pre$1
  source lane.sh "$lane" >/dev/null
  powershell -NoProfile -ExecutionPolicy Bypass -File stopcopies.ps1 >/dev/null 2>&1; sleep 2
  [[ $sc == lane* ]] && cp "missions/$(dirname "$sc")"/*.py "$R/"
  local t0=$SECONDS
  { echo "build $(cat "$MP/COOPBUILD/current.txt")"
    NET_STAGE=$st bash coopn.sh 2 "$tag" --ge_coop_test_difficulty="$df" --ge_coop_skip_intro="$skip" --ge_coop_test_god=true | tail -1
    if [[ $sc == ../* ]]; then timeout 900 python -u -I "${sc#../}" "$(cygpath -m "$M")"; echo "exit $?"
    else IFS=';' read -ra g <<< "${steps:-_}"
      for s in "${g[@]}"; do [ "$s" = _ ] && s=; local h=; [[ $s == HUNT=* ]] && { h=${s%% *}; h=${h#HUNT=}; s=${s#* }; }
        echo "#### ${s:-all}"; HUNT=$h timeout 1200 python -u -I "$R/$(basename "$sc")" "$TOOLS" "$M" "$R" "$tag" $s; echo "exit $?"; done
    fi; } > "$R/$tag.txt" 2>&1
  local out="$name lane $lane $((SECONDS-t0)) s exits $(grep -a '^exit ' "$R/$tag.txt" | cut -d' ' -f2 | tr '\n' ',')"
  for c in COOPA COOPB; do
    local f; f=$(ls -t "$M/$c"/logs/*.log | head -1); cp "$f" "$R/$tag.$c.log"
    out+=" | $c obj $(grep -a 'GECOOP objectives' "$f" | grep -ao 'status [0-9]*' | tail -1 | cut -d' ' -f2) crash $(grep -ac 'Game crashed' "$f") end $(grep -aic 'debrief\|closing scene\|mission report' "$f")"
  done
  echo "$out" >> "$SUM"
  powershell -NoProfile -ExecutionPolicy Bypass -File stopcopies.ps1 >/dev/null 2>&1
}
n=0
for lane in $lanes; do
  ( sleep $(( n * 8 ))
    while :; do
      got=; for f in "$Q"/[0-9][0-9]; do [ -e "$f" ] || break; mv "$f" "$Q/lane$lane" 2>/dev/null && { got=1; break; }; done
      [ -z "$got" ] && break
      ( one "$lane" "$(cat "$Q/lane$lane")" ); rm -f "$Q/lane$lane"
    done ) & n=$((n+1))
done
wait; [ -n "$JOIN" ] || echo "all done" >> "$SUM"; cat "$SUM"
