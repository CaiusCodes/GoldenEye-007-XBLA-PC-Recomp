#!/usr/bin/env bash
# GoldenEye 007 XBLA PC Recomp - Linux launcher.
#
# First run (or --setup): opens setup, which imports the game data from your own
# Xbox 360 GoldenEye 007 XBLA package (title ID 584108A9) into resources/assets
# and starts the game when you press Play. Later runs start the game at once.
#
#   ./GoldenEye\ 007.sh                     start (setup first if needed)
#   ./GoldenEye\ 007.sh --setup [package]   open setup again (importing from <package>)
#   ./GoldenEye\ 007.sh --package <package> set up from <package> if needed, then start
#   ./GoldenEye\ 007.sh --prepare [--package=<package>]
#                                           RecompLauncher's setup step: import only,
#                                           no window, "progress" lines on stdout
#
# Under RecompLauncher (recomplauncher.json) --prepare imports once; after that
# (and after every update) it prints "progress 1 Already built" and needs no package.
#
# Without a window, from a terminal (the game is not started):
#   ./GoldenEye\ 007.sh --unattended [--package <package>] [--extras fullscreen,shortcut,complete]
#   Exit code 0 imported, 1 failed, 2 several packages found (pass --package), 3 none found.
#
# Steam Deck / Steam: add this file as a non-Steam game. No Proton is needed.

set -u
HERE="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
RUNTIME="$HERE/resources/runtime"
GAME="$RUNTIME/GoldenEye 007"
SETUP="$RUNTIME/GoldenEye 007 Setup"
TITLE="GoldenEye 007"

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

setup=0 package=""
args=() setup_args=()
while [ $# -gt 0 ]; do
  case "$1" in
    --setup) setup=1; if [ $# -gt 1 ] && [ "${2#--}" = "$2" ]; then package="$2"; shift; fi ;;
    --package) package="${2:-}"; shift ;;
    --package=*) package="${1#--package=}" ;;
    --prepare) PREPARE=1; setup=1; setup_args+=("$1") ;;
    --unattended) setup=1; setup_args+=("$1") ;;
    --extras|--shortcut-folder) setup_args+=("$1" "${2:-}"); shift ;;
    *) args+=("$1") ;;
  esac
  shift
done

for program in "$GAME" "$SETUP"; do
  if [ ! -x "$program" ]; then
    say error "resources/runtime/${program##*/} is missing. Extract the whole download again."
    exit 1
  fi
done

# On a Wayland desktop (KDE Plasma, GNOME...) draw through Wayland directly. SDL
# otherwise picks its X11 driver there, and through that layer (Xwayland) the
# picture froze every few seconds on a Steam Deck in desktop mode while the game
# itself ran evenly. Steam's Game Mode (gamescope) keeps X11, which runs smoothly.
# Set SDL_VIDEO_DRIVER yourself (for example to x11) to choose otherwise.
if [ -z "${SDL_VIDEO_DRIVER:-}" ] && [ -n "${WAYLAND_DISPLAY:-}" ] &&
   [ -z "${GAMESCOPE_WAYLAND_DISPLAY:-}" ] && [ "${XDG_CURRENT_DESKTOP:-}" != gamescope ]; then
  export SDL_VIDEO_DRIVER=wayland,x11
fi

# Setup ("GoldenEye 007 Setup"): its window, the terminal with --unattended, or
# RecompLauncher's step with --prepare. Its Play button starts the game in place
# of setup, with the arguments meant for the game.
if [ "$setup" = 1 ] || [ ! -f "$HERE/resources/assets/.ge-import-ok" ]; then
  [ -z "$package" ] || setup_args+=(--package "$package")
  exec "$SETUP" ${setup_args[@]+"${setup_args[@]}"} ${args[@]+"${args[@]}"}
fi

cd "$RUNTIME" || exit 1
exec "$GAME" ${args[@]+"${args[@]}"}
