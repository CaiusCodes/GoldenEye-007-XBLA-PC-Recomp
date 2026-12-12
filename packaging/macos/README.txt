GOLDENEYE 007 XBLA PC RECOMP - macOS (Apple Silicon)

===================================================

Version @VERSION@


A native macOS build of GoldenEye 007 XBLA PC Recomp: the same game as the
Windows release, compiled for Apple Silicon. It runs without CrossOver, Wine
or Proton. It is experimental: tested on a Mac Mini (Apple M5 Pro).
Apple Silicon only (M1 or newer); Intel Macs are not supported.


IMPORTANT
---------

This download does not contain the original game files. You need your own
copy of the Xbox 360 package for

  GoldenEye 007 (Xbox LIVE Arcade)

  Xbox 360 Title ID: 584108A9

The first time you start the game it checks the package and imports the game
data from it into this folder. After that the package is not needed any more.


Requirements:

  An Apple Silicon Mac (M1 or newer) with a recent macOS, a Vulkan-capable
  graphics driver (MoltenVK is included in this download, nothing to install),
  and Python 3 for the first-time import (macOS ships python3; if it asks,
  install the Command Line Tools when prompted).


FIRST-TIME SETUP
----------------

1. Extract the download to a folder you can write to. You get one folder,
   "GoldenEye 007".

   Tip: put your package file (the 30BA9271... file) next to
   "GoldenEye 007.sh", or in your Downloads folder, and it is found
   automatically.

2. Run "GoldenEye 007.sh" (double-click it, or from a terminal:
   ./"GoldenEye 007.sh"). The game's own setup window opens. If your package
   was not found, pass it yourself:

     ./"GoldenEye 007.sh" --package /path/to/30BA92710985645EF623D4A6BA9E8EFFAEC62617

   There is no separate Setup program on macOS: the game binary itself shows
   the setup window.

3. The import takes a minute. Press Play. From then on the script starts the
   game straight away.

   "Start in fullscreen" is ticked to begin with; untick it to play in a
   window. You can switch at any time in Help & Options > Video Settings.

To open setup again (a new copy of the package, or a broken import):

  ./"GoldenEye 007.sh" --setup [package]

or in the game: Help & Options > Other Settings > Run Setup Again.

Without a window (over SSH, in a script), which imports and does not start
the game:

  ./"GoldenEye 007.sh" --prepare [--package <package>]


GATEKEEPER
----------

This release is not signed or notarized, so macOS may refuse to open it the
first time ("cannot be opened because the developer cannot be verified" or
"is damaged"). To allow it, right-click (Control-click) "GoldenEye 007.sh",
choose Open, then Open again; or remove the download quarantine flag with:

  xattr -dr com.apple.quarantine "GoldenEye 007"

Nothing else needs allowing: the game, its libraries and the Vulkan driver
are all inside this folder.


RECOMPLAUNCHER
--------------

You can also install this download from RecompLauncher: add the .zip as a new
game (or install it from the release page) and the launcher imports your
package with --prepare, then starts the game from its library. On macOS the
launcher only accepts .zip releases, which is what this is.


THE RENDERER
------------

This build uses the classic renderer (Vulkan through the included MoltenVK).
There is no native renderer on macOS yet, so there is no shader-compiler
step on first load and no libdxcompiler to install.


UPDATES
-------

There is no updater on macOS yet. To update, download the newest macOS
release and extract it over this folder, or update from RecompLauncher. Only
the program files are replaced; your imported game data, saves and settings
stay.


YOUR DATA
---------

Saves and settings are in resources/userdata (settings: resources/userdata/
ge.toml), the imported game data in resources/assets, logs in
resources/runtime/logs. Nothing is written outside this folder.


REPORTING ISSUES
----------------

https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues
Say that you use the macOS build, your Mac model and macOS version, and
attach the latest log from resources/runtime/logs.

Licences for the included open-source software are in the licenses folder.
