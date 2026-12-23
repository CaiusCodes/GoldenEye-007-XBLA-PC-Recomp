# Several co-op matches side by side: each lane (1 to 8) has its own copies (mp-test/LANE<n>/COOPA..), loopback
# group (127.0.<n>.5 up, so matches never see each other), window row and results folder.
# Usage: source lane.sh <n>   then coopn.sh and the test scripts as usual (they read these variables).
_L="${1:?lane 1-8}"
_T="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -W)"
_MP="$(cd "$_T/../../../mp-test" && pwd -W)"
export GE_COOP_LANE="$_L"
export GE_COOP_TEST_DIR="$_MP/LANE$_L"
export GE_COOP_RESULTS="$_MP/LANE$_L/results"
export TOOLS="$_T" M="$GE_COOP_TEST_DIR" R="$GE_COOP_RESULTS"
mkdir -p "$GE_COOP_RESULTS" "$M/HFS"
test -d "$M/HFS/userdata" || cp -r "$_MP/HFS/userdata" "$M/HFS/"
for _c in COOPA COOPB; do
  test -d "$M/$_c" && continue
  mkdir -p "$M/$_c"
  for _f in "$_MP/COOPA"/*; do
    case "$(basename "$_f")" in assets|logs|screenshots|userdata|*-net.txt|*-rig.txt|pipe.txt) ;; *) cp -r "$_f" "$M/$_c/" ;; esac
  done
  mkdir -p "$M/$_c/logs"
  powershell -NoProfile -Command "New-Item -ItemType Junction -Path '$M/$_c/assets' -Target '$(cd "$_MP/../extracted/package" && pwd -W)' | Out-Null"
done
echo "lane $_L: copies in $M, results in $R"
