#!/bin/bash
# Network conditions at 2, 3 and 4 players (Dam), one match per player count; results in
# $GE_COOP_RESULTS/netcond_n2|n3|n4.txt. Usage: qa_net.sh [hold seconds per condition]
set -u
S="$(cd "$(dirname "$0")" && pwd)"
M="${GE_COOP_TEST_DIR:-$S/../../../mp-test}"
M="$(cd "$M" && pwd -W 2>/dev/null || pwd)"
export HOLD="${1:-35}"
cd "$S" || exit 1
A="$M/COOPA"; B="$M/COOPB"; C="$M/COOPC"; D="$M/COOPD"
NET_STAGE=33 bash coopn.sh 2 n2 --ge_coop_test_god=true
python -I netcond.py n2 "0,50,100,150,250,100/80,250/120,50/0/1,50/0/3,50/0/5,100/40/3,out5000@1,out15000@1,out5000@0" "$A" "$B"
NET_STAGE=33 bash coopn.sh 3 n3 --ge_coop_test_god=true
python -I netcond.py n3 "0,100,250,100/80,50/0/5,out5000@2,out5000@0" "$A" "$B" "$C"
NET_STAGE=33 bash coopn.sh 4 n4 --ge_coop_test_god=true
python -I netcond.py n4 "0,100,250,100/80,50/0/5,out5000@3,out5000@0" "$A" "$B" "$C" "$D"
echo "qa_net finished"
