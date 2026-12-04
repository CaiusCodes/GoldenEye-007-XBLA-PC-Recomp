#!/usr/bin/env bash
# GoldenEye 007 XBLA PC Recomp - Linux launcher.
#
# First run (or --setup): imports the game data from your own Xbox 360
# GoldenEye 007 XBLA package (title ID 584108A9) into resources/assets, then
# starts the game. Later runs start the game at once.
#
#   ./GoldenEye\ 007.sh                     start (import first if needed)
#   ./GoldenEye\ 007.sh --setup [package]   import again (from <package>, or pick one)
#   ./GoldenEye\ 007.sh --package <package> import from <package> if needed, then start
#   ./GoldenEye\ 007.sh --prepare [--package=<package>]
#                                           RecompLauncher's setup step: import only,
#                                           no dialogs, "progress" lines on stdout
#
# Under RecompLauncher (recomplauncher.json) --prepare imports once; after that
# (and after every update) it prints "progress 1 Already built" and needs no package.
#
# Steam Deck / Steam: add this file as a non-Steam game. No Proton is needed.

set -u
HERE="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
RES="$HERE/resources"
RUNTIME="$RES/runtime"
ASSETS="$RES/assets"
GAME="$RUNTIME/GoldenEye 007"
TITLE="GoldenEye 007"
# The supported build's default.xex (XBLA LIVE package 30BA9271...).
XEX_SHA256="00b9197180cb044142dd78f2591ff721b1884f1b87aca5b566a325770054b8fa"

PREPARE=0  # --prepare: RecompLauncher's setup step, which shows what we print

say() {  # message box when a desktop is there, else the terminal
  local kind="$1"; shift
  if [ "$PREPARE" = 1 ]; then printf '%b\n' "$*"; return; fi
  if command -v kdialog >/dev/null 2>&1 && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    kdialog --title "$TITLE" "--$kind" "$*" 2>/dev/null && return
  elif command -v zenity >/dev/null 2>&1 && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    zenity --title="$TITLE" "--$kind" --no-wrap --text="$*" 2>/dev/null && return
  fi
  echo "$TITLE: $*" >&2
}

pick_package() {  # file chooser; prints the chosen path
  if command -v kdialog >/dev/null 2>&1 && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    kdialog --title "Select your GoldenEye 007 Xbox 360 package" --getopenfilename "$HOME" 2>/dev/null
  elif command -v zenity >/dev/null 2>&1 && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    zenity --title="Select your GoldenEye 007 Xbox 360 package" --file-selection 2>/dev/null
  fi
}

# An STFS package (LIVE / PIRS / CON) whose title ID is 584108A9.
is_ge_package() {
  [ -f "$1" ] || return 1
  local magic tid
  magic="$(head -c 4 "$1" 2>/dev/null)"
  case "$magic" in LIVE|PIRS|"CON ") ;; *) return 1 ;; esac
  tid="$(od -An -tx1 -j 0x360 -N 4 "$1" 2>/dev/null | tr -d ' \n')"
  [ "$tid" = "584108a9" ]
}

find_package() {  # the 30BA... file in the usual places
  local dir f
  for dir in "$HERE" "$HOME/Downloads" "$HOME/Desktop" "$HOME" "$HERE/.."; do
    [ -d "$dir" ] || continue
    for f in "$dir"/30BA92710985645EF623D4A6BA9E8EFFAEC62617 "$dir"/*/30BA92710985645EF623D4A6BA9E8EFFAEC62617; do
      if is_ge_package "$f"; then echo "$f"; return 0; fi
    done
  done
  return 1
}

bad_package() {  # the chosen package is the problem: RecompLauncher asks for another
  if [ "$PREPARE" = 1 ]; then echo "wrong-input game $*"; else say error "$*"; fi
}

progress() {  # a progress line for RecompLauncher's setup screen
  [ "$PREPARE" = 1 ] && echo "progress $*"
  return 0
}

import_package() {
  local pkg="$1" staging="$RES/.assets-import"
  if ! is_ge_package "$pkg"; then
    bad_package "This is not the GoldenEye 007 XBLA package (title ID 584108A9): $pkg"
    return 1
  fi
  if ! command -v python3 >/dev/null 2>&1; then
    say error "Importing needs Python 3 (python3), which was not found."
    return 1
  fi
  rm -rf "$staging"; mkdir -p "$staging"
  echo "$TITLE: importing from $pkg ..." >&2
  progress 0.05 Importing your game data
  if ! python3 "$RUNTIME/extract_stfs.py" "$pkg" "$staging" >&2; then
    rm -rf "$staging"
    bad_package "The package could not be read. Check that it is complete and try again."
    return 1
  fi
  progress 0.9 Checking the game build
  local got
  got="$(sha256sum "$staging/default.xex" 2>/dev/null | cut -d' ' -f1)"
  if [ "$got" != "$XEX_SHA256" ]; then
    rm -rf "$staging"
    bad_package "This package holds a different build of GoldenEye 007, which this version does not support."
    return 1
  fi
  : > "$staging/.ge-import-ok"
  rm -rf "$ASSETS.previous"
  [ -d "$ASSETS" ] && mv "$ASSETS" "$ASSETS.previous"
  mv "$staging" "$ASSETS" && rm -rf "$ASSETS.previous"
  mkdir -p "$RES/userdata"
  echo "$TITLE: game data imported." >&2
}

setup=0 package=""
args=()
while [ $# -gt 0 ]; do
  case "$1" in
    --setup) setup=1; if [ $# -gt 1 ] && [ "${2#--}" = "$2" ]; then package="$2"; shift; fi ;;
    --package) package="${2:-}"; shift ;;
    --package=*) package="${1#--package=}" ;;
    --prepare) PREPARE=1 ;;
    *) args+=("$1") ;;
  esac
  shift
done

if [ ! -x "$GAME" ]; then
  say error "resources/runtime/GoldenEye 007 is missing. Extract the whole download again."
  exit 1
fi

# RecompLauncher's setup step: import once, never start the game.
if [ "$PREPARE" = 1 ]; then
  if [ -f "$ASSETS/.ge-import-ok" ]; then
    echo "progress 1 Already built"
    exit 0
  fi
  if [ -z "$package" ]; then
    echo "Choose your GoldenEye 007 Xbox Live Arcade package (the file named 30BA92710985645EF623D4A6BA9E8EFFAEC62617) and set up again."
    exit 3
  fi
  import_package "$package" || exit 1
  echo "progress 1 Game data imported"
  exit 0
fi

if [ "$setup" = 1 ] || [ ! -f "$ASSETS/.ge-import-ok" ]; then
  [ -n "$package" ] || package="$(find_package)" || package=""
  if [ -z "$package" ]; then
    say msgbox "First run: select your Xbox 360 GoldenEye 007 XBLA package\n(the file named 30BA92710985645EF623D4A6BA9E8EFFAEC62617)."
    package="$(pick_package)"
  fi
  if [ -z "$package" ]; then
    say error "No package selected. Start again with:\n\"$HERE/GoldenEye 007.sh\" --package <your package>"
    exit 3
  fi
  import_package "$package" || exit 1
fi

# On a Wayland desktop (KDE Plasma, GNOME...) draw through Wayland directly. SDL
# otherwise picks its X11 driver there, and through that layer (Xwayland) the
# picture froze every few seconds on a Steam Deck in desktop mode while the game
# itself ran evenly. Steam's Game Mode (gamescope) keeps X11, which runs smoothly.
# Set SDL_VIDEO_DRIVER yourself (for example to x11) to choose otherwise.
if [ -z "${SDL_VIDEO_DRIVER:-}" ] && [ -n "${WAYLAND_DISPLAY:-}" ] &&
   [ -z "${GAMESCOPE_WAYLAND_DISPLAY:-}" ] && [ "${XDG_CURRENT_DESKTOP:-}" != gamescope ]; then
  export SDL_VIDEO_DRIVER=wayland,x11
fi

cd "$RUNTIME" || exit 1
exec "$GAME" ${args[@]+"${args[@]}"}
