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
  Python 3 for the first-time import.

FIRST-TIME SETUP
----------------

1. Extract the download to a folder you can write to. You get one folder,
   "GoldenEye 007".
   Tip: put your package file (the 30BA9271... file) next to
   "GoldenEye 007.sh", or in your Downloads folder, and it is found
   automatically.
2. Run "GoldenEye 007.sh" (double-click it, or from a terminal:
   ./"GoldenEye 007.sh"). If the package was not found, a window asks you to
   pick it. You can also name it yourself:
     ./"GoldenEye 007.sh" --package /path/to/30BA92710985645EF623D4A6BA9E8EFFAEC62617
3. The import takes a minute, then the game starts. From then on the script
   starts the game straight away.

To import again (a new copy of the package, or a broken import):
  ./"GoldenEye 007.sh" --setup [package]

STEAM DECK
----------

In desktop mode: extract the download, run "GoldenEye 007.sh" once to import
the game data, then in Steam choose Games > Add a Non-Steam Game to My Library,
click Browse, set the file type to "All files" and pick "GoldenEye 007.sh".
Back in Game Mode it is in your library. Do not set a Proton version for it:
it is a Linux program.

The game runs at 60 frames per second. On a Steam Deck OLED (90 Hz screen),
set the refresh rate to 60 Hz in the Quick Access menu (Performance) while
playing for the smoothest motion.

THE OLD AND NEW RENDERERS
-------------------------

This build starts with the native renderer (Vulkan), as the Windows release
does. The first time each level loads, its shaders are translated on your
PC (a few seconds; they are kept in resources/userdata/native_shaders).
If something looks wrong, the previous (classic) renderer is one line away:
add  gpu_native = false  to resources/userdata/ge.toml.

YOUR DATA
---------

Saves and settings are in resources/userdata (settings: resources/userdata/
ge.toml), the imported game data in resources/assets, logs in
resources/runtime/logs. Nothing is written outside this folder.

REPORTING ISSUES
----------------

https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues
Say that you use the Linux build, your distribution and graphics card, and
attach the latest log from resources/runtime/logs.

Licences for the included open-source software are in the licenses folder.
