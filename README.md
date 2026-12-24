<div align="center">
  
# GoldenEye 007 XBLA PC Recomp

<img src="docs/screenshots/main-menu.jpg" alt="GoldenEye 007 main menu" width="100%">

A Windows and Linux PC port of **GoldenEye 007**, based on the unreleased Xbox 360 remaster.

Widescreen and ultrawide, up to 4K, **60 FPS**, classic and enhanced graphics with keyboard and mouse controls.

### [Download&nbsp;for&nbsp;Windows](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest/download/GoldenEye-007-Windows-x64.zip) &nbsp;·&nbsp; [Download&nbsp;for&nbsp;Linux](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest/download/GoldenEye-007-Linux-x64.tar.gz)

<sub>Always the latest version · [Release notes](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest)</sub>

<em>Requires your own copy of GoldenEye 007 XBLA.<br>No original game files or assets are included.</em>

Free and open-source.

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/caiuscodes)

</div>

## Features

### Graphics & Performance

- **Native renderer:** Plume on DirectX 12 (Vulkan on Linux), with fallbacks to Vulkan and the classic renderer.
- **Classic and enhanced graphics:** switch between the original N64 look and the remaster at any time with F or RB
- **Widescreen and ultrawide support:** 4:3, 16:9, 21:9 or 32:9, filling the whole width of super-ultrawide screens such as 5120x1440
- **Render scaling:** 1x, 1.5x, 2x or 3x the original 720p, up to 4K, with AMD FSR upscaling
- **Image quality:** 2x or 4x MSAA, FXAA and up to 16x anisotropic filtering
- **Display options:** fullscreen or windowed, V-Sync and FPS counter
- **Experimental high frame rates:** 90 to 240 FPS or Unlimited with frame smoothing (Help & Options → Video Settings → Frame Rate); the game itself still runs at 60
- **Visual options:** colour adjustments, vignette and scanlines; camera bob, weapon sway and a centre crosshair

### Controls & Quality of Life

- **Keyboard and mouse:** rebindable keys, adjustable sensitivity and mouse control
- **Controller support:** Xbox controllers and the Steam Deck with the original console controls
- **Modern Stick Look:** an optional linear right-stick camera with adjustable speed, response curve and deadzones
- **Vibration and volume:** turn controller rumble off for every controller (Help & Options → Gamepad Settings → Vibration), and set music and sound effects volume on their own Audio Settings page
- **Sound options:** Surround, Stereo or Mono speakers, bass in stereo, and mute when the window is not in focus (Help & Options → Audio Settings)
- **100% completion:** optional in setup, unlocks every mission, difficulty, 007 mode and all cheats
- **Portable installation:** saves and settings stay in the game folder, or in a folder of your choice on Windows

### Multiplayer

- **LAN and virtual LAN:** matches are found automatically, at home or through Radmin VPN, ZeroTier or Hamachi
- **Co-op missions (Experimental):** play the solo missions with up to four players over LAN or a virtual LAN, each on their own screen
- **Synchronised music:** every player now hears the same track
- **Match options:** Handicaps Allowed and No Radar restored

### Fixes

- **Missions and levels:** progression fixes including Cradle and Runway, restored geometry and effects, and graphics fixes in levels such as Aztec, Bunker 1, Control, Cradle, Egyptian, Jungle and Train
- **Characters and weapons:** improved NPC behaviour, guard bodies, bullet holes and weapon effects
- **Multiplayer:** collision fixes in Bunker and Frigate and corrected shotgun damage and character selection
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

1. Download the latest release for [Windows](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest/download/GoldenEye-007-Windows-x64.zip) or [Linux](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest/download/GoldenEye-007-Linux-x64.tar.gz) ([release notes](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest)) and extract the **GoldenEye 007** folder anywhere you can write to (not Program Files).
2. Run `GoldenEye 007.exe` on Windows or `GoldenEye 007.sh` on Linux.
3. Select your Xbox 360 GoldenEye 007 package (the file named `30BA9271...`), or the folder you extracted it to. A package placed in the GoldenEye 007 folder is found automatically.
4. Choose your options and click **Play**.

The first launch imports the game from your package and only happens once. Setup can also import an older install with a separate Setup and `Game` folder.

**To reopen setup:** choose **Help & Options → Other Settings → Run Setup Again**. You can also hold **Shift** while launching `GoldenEye 007.exe` on Windows, or run `./"GoldenEye 007.sh" --setup` from a terminal on Linux.

Playing on a Steam Deck? See [Steam Deck setup](docs/steam-deck.md).

Using [RecompLauncher](https://github.com/elripalda/RecompLauncher)? Its Easy Setup takes the same package file (it has no file type, so it isn't an .iso) or the folder you extracted it to, and RecompLauncher keeps the game up to date for you.

### System Requirements

- **Windows:** Windows 10 or 11 (64-bit), a CPU with SSE4.2 and a DirectX 12 or Vulkan graphics card. Integrated graphics such as Intel HD 620 work
- **Linux:** 64-bit (x86-64) with a Vulkan driver and glibc 2.38 or newer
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

Play LAN matches on your home network, or online through a virtual LAN such as Radmin VPN, ZeroTier or Hamachi. Matches are found automatically, so there's no IP address to enter and no port forwarding. See [Multiplayer setup](docs/multiplayer.md) for the steps, co-op missions and firewall help.

## Updates

**Help & Options → Check for Updates** installs a new version in a click, on Windows and on Linux (Linux needs Python 3 for this; from a terminal, `./"GoldenEye 007.sh" --update` does the same). You can also extract the new download over your GoldenEye 007 folder. Either way your imported game, saves and settings are kept. If you play through RecompLauncher, update there instead: the in-game check is turned off under it.

## Known Limitations

- Linux is experimental and mostly tested on the Steam Deck.
- The game runs at 60 FPS, its original speed. Frame Rate above 60 (Experimental, new renderer only) draws smoothed pictures in between; it is off in split-screen.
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

**macOS (community build):** you'll need an Apple Silicon Mac with the Xcode Command Line Tools, CMake, Ninja, Python 3 and the Vulkan SDK. Build with the `mac-arm64-release` preset, then run `tools/make_macos_release.sh` to package your own build. There is no official macOS download.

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
