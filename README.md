<div align="center">

# GoldenEye 007 XBLA PC Recomp

<img src="docs/screenshots/main-menu.jpg" alt="GoldenEye 007 main menu" width="100%">

A native Windows and Linux PC port of **GoldenEye 007**, based on the unreleased Xbox 360 remaster by Rare and 4J Studios.

Widescreen and ultrawide, up to 4K, **60 FPS**, classic and enhanced graphics, keyboard and mouse controls and LAN multiplayer.

### [Download&nbsp;for&nbsp;Windows](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest) &nbsp;·&nbsp; [Download&nbsp;for&nbsp;Linux](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest)

<em>Requires your own copy of GoldenEye 007 XBLA.<br>No original game files or assets are included.</em>

Free and open-source.

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/caiuscodes)

</div>

## Features

### Graphics & Performance

- **Native renderer:** Plume on DirectX 12 (Vulkan on Linux), with fallbacks to Vulkan and the classic renderer. Light enough for older laptops and integrated graphics
- **Classic and enhanced graphics:** switch between the original N64 look and the remaster at any time with F or RB
- **Widescreen and ultrawide support:** 4:3, 16:9 or 21:9
- **Render scaling:** 1x, 1.5x, 2x or 3x the original 720p, up to 4K, with AMD FSR upscaling
- **Image quality:** 2x or 4x MSAA, FXAA and up to 16x anisotropic filtering
- **Display options:** fullscreen or windowed, V-Sync and FPS counter
- **Visual options:** colour adjustments, vignette and scanlines; camera bob, weapon sway and a centre crosshair dot can be turned on or off

### Controls & Quality of Life

- **Keyboard and mouse:** rebindable keys, adjustable sensitivity, and mouse control of the tank turret and sniper zoom
- **Controller support:** Xbox controllers and the Steam Deck, with the original console controls
- **Modern Stick Look:** an optional linear right-stick camera with adjustable speed, response curve and deadzones, for every player in split-screen
- **PC settings menus:** built into the game's own Help & Options
- **100% completion:** optional on Windows, unlocks every mission, difficulty, 007 mode and all cheats
- **Built-in update checker:** on Windows
- **Portable installation:** saves and settings stay in the game folder, or in a folder of your choice on Windows

### Multiplayer

- **LAN and virtual LAN:** matches are found automatically, at home or through Radmin VPN, ZeroTier or Hamachi
- **Synchronised music:** every player hears the same track
- **Match options:** Handicaps Allowed and No Radar restored

### Fixes

- **Missions and levels:** progression fixes including Cradle and Runway, and restored geometry and effects
- **Characters and weapons:** improved NPC behaviour, guard bodies, bullet holes and weapon effects
- **Multiplayer:** collision fixes in Bunker and Frigate, and corrected shotgun damage and character selection
- **Audio and menus:** music, sound effect and menu fixes

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/gameplay-ultrawide.jpg" alt="Dam in 21:9 ultrawide"></td>
    <td width="50%"><img src="docs/screenshots/lan-match.jpg" alt="A LAN match in the Temple"></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/help-options.jpg" alt="Help &amp; Options with the PC settings"></td>
    <td width="50%"><img src="docs/screenshots/lan-lobby.jpg" alt="A LAN match lobby"></td>
  </tr>
</table>

## Download & Installation

1. Download the [Windows or Linux release](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest) and extract the **GoldenEye 007** folder anywhere you can write to (not Program Files).
2. Run `GoldenEye 007.exe` on Windows or `GoldenEye 007.sh` on Linux.
3. Select your Xbox 360 GoldenEye 007 package (the file named `30BA9271...`). A package placed in the GoldenEye 007 folder is found automatically.
4. Choose your options and click **Play** (on Linux the game starts as soon as the import is done; all options are in **Help & Options**).

The first launch imports the game from your package and only happens once. Setup can also import an older install with a separate Setup and `Game` folder.

**To reopen setup:** on Windows, hold **Shift** while launching `GoldenEye 007.exe`, or choose **Help & Options → Other Settings → Run Setup Again**. On Linux, setup only imports the game; to import again, run `./"GoldenEye 007.sh" --setup` from a terminal.

Playing on a Steam Deck? See [Steam Deck setup](docs/steam-deck.md).

### System Requirements

- **Windows:** Windows 10 or 11 (64-bit), a CPU with SSE4.2 and a DirectX 12 or Vulkan graphics card. Integrated graphics such as Intel HD 620 work
- **Linux:** 64-bit (x86-64) with a Vulkan driver, glibc 2.38 or newer and Python 3 for the first import
- Your own Xbox 360 **GoldenEye 007** XBLA package (Title ID `584108A9`). Only the supported build is accepted; setup checks it

## Controls

PC settings are in **Help & Options** on the main menu, using the keyboard, mouse or a controller. Rebind keys under **Help & Options → Keyboard & Mouse**; controllers use the original console controls.

<details>
<summary><b>Default keyboard and mouse controls</b></summary>

<br>

| Key | Action |
|---|---|
| W, A, S, D | Move |
| Mouse | Look / Aim |
| Left Click | Fire |
| Right Click | Aim / Precise Aim |
| E | Interact |
| R | Reload |
| Q | Cycle gadgets |
| Mouse Wheel | Switch weapons / Sniper zoom |
| F | Toggle classic / enhanced graphics |
| Ctrl | Crouch |
| Tab | Objectives / Scores |
| Esc / Enter | Pause |
| Arrow Keys | D-pad |

</details>

## Multiplayer

Play LAN matches on your home network, or online through a virtual LAN such as Radmin VPN, ZeroTier or Hamachi. Matches are found automatically, so there's no IP address to enter and no port forwarding. See [Multiplayer setup](docs/multiplayer.md) for the steps and firewall help.

## Updates

On Windows, **Help & Options → Check for Updates** installs a new version in a click. On Linux, extract the new download over your GoldenEye 007 folder. Either way your imported game, saves and settings are kept.

## Known Limitations

- Linux is experimental and mostly tested on the Steam Deck.
- The game runs at 60 FPS, its original speed; higher frame rates aren't supported yet.
- Some issues from the original unfinished build may remain.
- Windows SmartScreen may warn about the unsigned executable.

## Reporting Issues

[Open a GitHub Issue](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues), describe what happened and attach the newest log from the GoldenEye 007 folder:

- **Windows:** `resources\runtime\logs`
- **Linux:** `resources/runtime/logs` (please mention your distribution and graphics card)

Stuttering, graphics problems or LAN trouble? See [Troubleshooting](docs/troubleshooting.md).

## Building from Source

**Windows:** you'll need Visual Studio 2022 or newer with the C++ workload, LLVM/Clang, CMake, Ninja, Python 3 and your own package. Build with the `win-amd64-release` preset, then run `Make Release.bat` for the release ZIP.

**Linux:** you'll need clang 20 or newer, CMake, Ninja, Python 3, `patchelf` and a Vulkan driver. Build with the `linux-amd64-release` preset, then run `tools/make_linux_release.sh` for the release archive.

Step-by-step instructions are in [docs/BUILDING.md](docs/BUILDING.md).

## Development & Credits

- [GoldenEye Recomp](https://github.com/SunJaycy/GoldenEye-Recomp) by SunJaycy – Original ReXGlue recompilation.
- [GoldenEye Recomp Watch Music Fix](https://github.com/mrfox-1/GoldenEye-Recomp-Watch-Music-Fix) by mrfox-1 and contributors – Community fixes.
- BeanTools Community Edition – Original XBLA fixes.
- [ReXGlue](https://github.com/rexglue/rexglue-sdk) by Tom Clay and contributors – Static recompilation framework, including code derived from [Xenia](https://xenia.jp).
- [Plume](https://github.com/zolaware/plume) and [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) – Native rendering and shader translation.

The project's own game-port code is released under [The Unlicense](LICENSE), and the community fixes under the [MIT licence](LICENSE-community-fixes-MIT.txt). The launcher includes GPL-3.0 components derived from [Velocity](https://github.com/hetelek/Velocity), and third-party dependencies keep their own licences; see [packaging/licenses](packaging/licenses) and [packaging/licenses-native](packaging/licenses-native).

---

*GoldenEye 007, James Bond and Xbox are trademarks or property of their respective owners. This is an independent fan project and is not affiliated with or endorsed by the rights holders.*
