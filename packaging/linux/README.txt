GOLDENEYE 007 XBLA PC RECOMP - LINUX (EXPERIMENTAL)
===================================================
Version @VERSION@

A native Linux build of GoldenEye 007 XBLA PC Recomp: the same game as the
Windows release, compiled for Linux. It runs without Proton or Wine. It is
experimental: tested on the Steam Deck (SteamOS 3.8). The Windows release
also runs well under Proton if this build gives you trouble.

IMPORTANT
---------

This download does not contain the original game files. You need your own
copy of the Xbox 360 package for

  GoldenEye 007 (Xbox LIVE Arcade)
  Xbox 360 Title ID: 584108A9

The first time you start the game it checks the package and imports the game
data from it into this folder. After that the package is not needed any more.

Requirements:
  64-bit Linux with glibc 2.38 or newer (SteamOS 3.6+, current Arch / CachyOS,
  Fedora 39+, Ubuntu 24.04+), a Vulkan graphics driver (Mesa or NVIDIA), and
  Python 3 for updates (most desktops and SteamOS have it).

FIRST-TIME SETUP
----------------

1. Extract the download to a folder you can write to. You get one folder,
   "GoldenEye 007".
   Tip: put your package file (the 30BA9271... file) next to
   "GoldenEye 007.sh", or in your Downloads folder, and it is found
   automatically.
2. Run "GoldenEye 007.sh" (double-click it, or from a terminal:
   ./"GoldenEye 007.sh"). The setup window opens. If your package was not
   found, drop it (or the folder you extracted it to) onto the window or
   choose Browse Package. You can also name it yourself:
     ./"GoldenEye 007.sh" --package /path/to/30BA92710985645EF623D4A6BA9E8EFFAEC62617
3. The import takes a minute. Tick the extras you want (start in fullscreen,
   GoldenEye 007 in your desktop's application menu, 100% game completion)
   and press Play. From then on the script starts the game straight away.
   "Start in fullscreen" is ticked to begin with; untick it to play in a
   window. You can switch at any time in Help & Options > Display.

To open setup again (your extras, a new copy of the package, or a broken
import):
  ./"GoldenEye 007.sh" --setup [package]
or in the game: Help & Options > Run Setup Again.

Without a window (over SSH, in a script), which imports and does not start
the game:
  ./"GoldenEye 007.sh" --unattended [--package <package>]

Coming from another copy of the game? Extract this download beside the old
folder (a Linux release, or the Windows release you played through Proton):
setup finds it and carries the game data and your saves over, so the package
is not needed again.

STEAM DECK
----------

In desktop mode: extract the download, run "GoldenEye 007.sh" once and let
setup import the game data, then in Steam choose Games > Add a Non-Steam Game
to My Library, click Browse, set the file type to "All files" and pick
"GoldenEye 007.sh". Back in Game Mode it is in your library. Do not set a
Proton version for it: it is a Linux program.

The game runs at 60 frames per second. On a Steam Deck OLED (90 Hz screen),
set the refresh rate to 60 Hz in the Quick Access menu (Performance) while
playing for the smoothest motion. Frame Rate (Experimental) in Help &
Options > Display is meant for desktop PCs above 60: in busy levels
the Steam Deck's processor has room for only some of the extra pictures, so
keep it at 60 there.

THE OLD AND NEW RENDERERS
-------------------------

This build starts with the native renderer (Vulkan), as the Windows release
does. The first time each level loads, its shaders are translated on your
PC (a few seconds; they are kept in resources/userdata/native_shaders).
If something looks wrong, the previous (classic) renderer is one line away:
add  gpu_native = false  to resources/userdata/ge.toml.

Intel graphics from before Skylake (2015; such as HD 4000 and HD 5500) start
with the classic renderer by themselves, as the native one hangs on a black
screen with their driver.

UPDATES
-------

In the game, Help & Options > Check for Updates asks GitHub for a newer
release. Update Now closes the game, downloads the Linux release, checks it
against GitHub's checksum, installs it and starts the game again. Only the
program files are replaced; your imported game data, saves and settings stay.
The same from a terminal:
  ./"GoldenEye 007.sh" --update
Or download the new release and extract it over this folder.

YOUR DATA
---------

Saves and settings are in resources/userdata (settings: resources/userdata/
ge.toml), the imported game data in resources/assets, logs in
resources/runtime/logs. Your own music files go in resources/music (READ ME.txt
there lists the names) and texture packs in resources/texture-packs. Nothing is written outside this folder, except the
application menu entry if you tick that extra
(~/.local/share/applications/goldeneye-007-xbla-pc-recomp.desktop).

REPORTING ISSUES
----------------

https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues
Say that you use the Linux build, your distribution and graphics card, and
attach the latest log from resources/runtime/logs.

Licences for the included open-source software are in the licenses folder.
