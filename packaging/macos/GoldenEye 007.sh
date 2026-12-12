#!/usr/bin/env bash
# GoldenEye 007 XBLA PC Recomp - macOS launcher.
#
# First run (or --setup with a package): imports the game data from your own
# Xbox 360 GoldenEye 007 XBLA package (title ID 584108A9) into resources/assets
# with tools/extract_stfs.py, then starts the game. There is no separate
# "GoldenEye 007 Setup" binary on macOS: the game binary itself shows its
# setup window, and the package import is done here. Later runs start the
# game at once.
#
#   ./GoldenEye\ 007.sh                     start (import first if needed)
#   ./GoldenEye\ 007.sh --setup [package]   import from <package> if given,
#                                           then start the game
#   ./GoldenEye\ 007.sh --package <package> import from <package> if needed,
#                                           then start
#   ./GoldenEye\ 007.sh --prepare [--package=<package>]
#                                           RecompLauncher's setup step: import only,
#                                           no window, "progress" lines on stdout.
#                                           Exit code 0 imported (or already
#                                           imported), 1 failed, 2 several packages
#                                           found (pass --package), 3 none found.
#   ./GoldenEye\ 007.sh --update            macOS has no updater yet: explains that
#                                           and starts the game
#
# Under RecompLauncher (recomplauncher.json) --prepare imports once; after that
# it prints "progress 1 Already built" and needs no package.
#
# macOS notes: no kdialog/zenity here — dialogs use osascript when a GUI is
# available, otherwise the terminal. readlink has no -f on macOS, so this
# script's own folder is resolved portably below.

set -u
# Resolve this script's folder portably (macOS readlink has no -f).
SOURCE="${BASH_SOURCE[0]}"
while [ -h "$SOURCE" ]; do
  DIR="$(cd -P "$(dirname "$SOURCE")" && pwd)"
  SOURCE="$(readlink "$SOURCE")"
  [[ $SOURCE != /* ]] && SOURCE="$DIR/$SOURCE"
done
HERE="$(cd -P "$(dirname "$SOURCE")" && pwd)"
RES="$HERE/resources"
RUNTIME="$RES/runtime"
GAME="$RUNTIME/GoldenEye 007"
EXTRACT="$HERE/tools/extract_stfs.py"
TITLE="GoldenEye 007"

PREPARE=0  # --prepare: RecompLauncher's setup step, which shows what we print

say() {  # message box when a desktop is there, else the terminal
  local kind="$1"; shift
  if [ "$PREPARE" = 1 ]; then printf '%b\n' "$*"; return; fi
  if command -v osascript >/dev/null 2>&1; then
    if [ "$kind" = error ]; then
      osascript -e 'on run argv' -e 'display alert (item 1 of argv) message (item 2 of argv) as critical' -e 'end run' -- "$TITLE" "$(printf '%b' "$*")" 2>/dev/null && return
    else
      osascript -e 'on run argv' -e 'display dialog (item 1 of argv) with title (item 2 of argv) buttons {"OK"} default button "OK"' -e 'end run' -- "$(printf '%b' "$*")" "$TITLE" 2>/dev/null && return
    fi
  fi
  echo "$TITLE: $*" >&2
}

# --update: macOS has no updater yet (no ge_update.py). Under RecompLauncher
# updates come from the launcher itself; otherwise download a new release and
# extract it over this folder. Either way the refusal is only about the
# update: the game still starts, as in the Linux script.
run_update() {
  if [ "${RECOMPLAUNCHER:-}" = 1 ]; then
    say error "RecompLauncher keeps GoldenEye 007 up to date. Check for updates there."
  else
    say msgbox "There is no updater for macOS yet. Download the newest macOS release from GitHub and extract it over this folder; your imported game data, saves and settings stay."
  fi
  return 0
}

# The XBLA package file: the 30BA9271... file from your own Xbox 360. Looked
# for beside this script and in ~/Downloads, as the README suggests.
# Prints the one file found. Exit code 0 found, 2 several found, 3 none found.
find_package() {
  local found=() f
  for d in "$HERE" "$HOME/Downloads"; do
    for f in "$d"/30BA9271*; do
      [ -f "$f" ] && found+=("$f")
    done
  done
  if [ "${#found[@]}" -eq 1 ]; then printf '%s' "${found[0]}"; return 0; fi
  if [ "${#found[@]}" -gt 1 ]; then
    say error "Several GoldenEye 007 packages were found. Pass the one to use:\n./\"GoldenEye 007.sh\" --package /path/to/30BA92710985645EF623D4A6BA9E8EFFAEC62617"
    return 2
  fi
  return 3
}

# Import the game data from <package> into resources/assets with
# tools/extract_stfs.py (usage: extract_stfs.py <package> <output dir>).
# With no package given, one is looked for beside this script or in
# ~/Downloads. A package given as a folder is searched inside it.
# Exit code 0 imported, 1 failed, 2 several packages found, 3 none found.
do_import() {
  local package="$1"
  if [ -n "$package" ] && [ -d "$package" ]; then
    local inside=() f
    for f in "$package"/30BA9271*; do
      [ -f "$f" ] && inside+=("$f")
    done
    if [ "${#inside[@]}" -eq 1 ]; then package="${inside[0]}"; else
      say error "No GoldenEye 007 package (30BA9271...) was found in \"$package\"."
      return 3
    fi
  fi
  if [ -z "$package" ]; then
    package="$(find_package)"; rc=$?
    if [ "$rc" -eq 3 ]; then
      say error "No GoldenEye 007 package (30BA9271...) was found beside this script or in ~/Downloads. Put your package there, or pass it: ./\"GoldenEye 007.sh\" --package /path/to/30BA9271..."
      return 3
    elif [ "$rc" -ne 0 ]; then
      return "$rc"
    fi
  fi
  if [ ! -f "$package" ]; then
    say error "The package \"$package\" was not found."
    return 3
  fi
  if [ ! -f "$EXTRACT" ]; then
    say error "tools/extract_stfs.py is missing. Extract the whole download again."
    return 1
  fi
  if ! command -v python3 >/dev/null 2>&1; then
    say error "Importing needs Python 3 (python3), which was not found."
    return 1
  fi
  if [ -f "$RES/assets/.ge-import-ok" ]; then
    # Re-importing over imported data: start clean so stale files cannot linger.
    rm -rf "$RES/assets"
  fi
  mkdir -p "$RES/assets" "$RUNTIME/logs"
  if [ "$PREPARE" = 1 ]; then printf 'progress 0 Importing game data...\n'; fi
  local log="$RUNTIME/logs/extract.log" rc
  if [ "$PREPARE" = 1 ]; then
    # Keep the extractor's chatter out of stdout: RecompLauncher reads progress lines there.
    python3 "$EXTRACT" "$package" "$RES/assets" > "$log" 2>&1; rc=$?
  else
    python3 "$EXTRACT" "$package" "$RES/assets" 2>&1 | tee "$log"; rc=${PIPESTATUS[0]}
  fi
  if [ "$rc" -ne 0 ] || [ ! -f "$RES/assets/default.xex" ]; then
    say error "The import did not work (details: resources/runtime/logs/extract.log).\nCheck that the package is the GoldenEye 007 XBLA package (title ID 584108A9)."
    return 1
  fi
  touch "$RES/assets/.ge-import-ok"
  if [ "$PREPARE" = 1 ]; then printf 'progress 1 Import complete\n'; fi
  return 0
}

package="" update=0
args=()
while [ $# -gt 0 ]; do
  case "$1" in
    # --setup without a package is the same as a plain start on macOS: the
    # game itself shows its setup window. With a package it imports first.
    --setup) if [ $# -gt 1 ] && [ "${2#--}" = "$2" ]; then package="$2"; shift; fi ;;
    --package) package="${2:-}"; shift ;;
    --package=*) package="${1#--package=}" ;;
    --prepare) PREPARE=1 ;;
    --update) update=1 ;;
    *) args+=("$1") ;;
  esac
  shift
done

if [ ! -x "$GAME" ]; then
  say error "resources/runtime/GoldenEye 007 is missing. Extract the whole download again."
  exit 1
fi

# RecompLauncher's setup step: import only, no window, no game.
if [ "$PREPARE" = 1 ]; then
  if [ -f "$RES/assets/.ge-import-ok" ]; then
    printf 'progress 1 Already built\n'
    exit 0
  fi
  do_import "$package"; exit $?
fi

if [ "$update" = 1 ]; then
  run_update
  # Start the game through this launcher script, without --update.
  exec "$HERE/GoldenEye 007.sh" "${args[@]+"${args[@]}"}"
fi

# Import if the game data is not there yet, or if a package was named
# (--setup/--package with a fresh copy). Otherwise the game starts straight
# away and shows its own setup window. There is no separate Setup binary on
# macOS, so --setup without a package is the same as a plain start.
if [ ! -f "$RES/assets/.ge-import-ok" ] || [ -n "$package" ]; then
  do_import "$package" || exit $?
fi

cd "$RUNTIME" || exit 1
exec "$GAME" "${args[@]+"${args[@]}"}"
