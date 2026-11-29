# GoldenEye 007 XBLA PC Recomp

A native Windows PC port of **GoldenEye 007**, based on the unreleased Xbox 360 remaster by Rare and 4J Studios, built using [ReXGlue](https://github.com/rexglue/rexglue-sdk) static recompilation.

Play at **up to 4K and 60 FPS**, with 16:9 and 21:9 widescreen support, enhanced graphics, keyboard and mouse controls, and LAN / Virtual LAN multiplayer. Switch between the original N64 and remastered graphics at any time. No emulator required.

**Free and open-source.**

Like the recomp and want to support future projects? You can
tip me on [Ko-fi](https://ko-fi.com/caiuscodes).

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/caiuscodes)

![GoldenEye 007 Main Menu](docs/screenshots/main-menu.jpg)

> **You must provide your own copy of GoldenEye 007 XBLA.** No original game files or assets are distributed with this project. The launcher imports the required files from your Xbox 360 game package during first-time setup.

## Download & Installation

**[Download the latest release](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest)**, then pick the file for your system:

- **Windows:** [`GoldenEye-007-XBLA-PC-Recomp-vX.Y.Z.zip`](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest) (setup below)
- **Linux and Steam Deck (experimental):** [`GoldenEye-007-XBLA-PC-Recomp-vX.Y.Z-linux-x86_64.tar.gz`](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest) (see [Linux and Steam Deck](#linux-and-steam-deck-experimental))

### Windows

1. Download the latest ZIP and extract the **GoldenEye 007** folder.
2. Run `GoldenEye 007.exe`.
3. Select your GoldenEye 007 XBLA package using **Browse Package**, or place it alongside the executable for automatic detection.
4. Choose your preferred options, including fullscreen, desktop shortcut, optional 100% game completion and an optional folder of your own for saves and settings.
5. Click **Play**.

![Setup window](docs/screenshots/setup.png)

After setup, simply run `GoldenEye 007.exe` to play. Your original game package is no longer needed.

**To reopen setup:** Hold **Shift** while launching, or select **Help & Options → Other Settings → Run Setup Again**.

The installation is portable, with imported game files, saves and settings stored inside the game folder. Saves and settings can be kept in another folder instead (another drive or a synced folder): tick **Keep saves and settings in another folder** in setup.

### System Requirements

- Windows 10 or 11 (64-bit)
- Any 64-bit CPU that runs Windows 10 or 11
- DirectX 12 or Vulkan-compatible graphics card
- Integrated graphics supported, including Intel HD 620
- Your own GoldenEye 007 XBLA package (Title ID `584108A9`, supported build only)

### Linux and Steam Deck (experimental)

A native Linux build is available from the same [releases page](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases) (`...-linux-x86_64.tar.gz`). It runs without Proton.

1. Extract the download to a folder you can write to.
2. Run `GoldenEye 007.sh`. On first run it imports the game files from your package (it looks beside the script and in Downloads, or asks you to pick it).
3. After that, `GoldenEye 007.sh` starts the game straight away.

**Steam Deck:** in desktop mode, import once as above, then in Steam choose **Games → Add a Non-Steam Game to My Library**, browse to `GoldenEye 007.sh` (file type "All files") and add it. Do not set a Proton version for it. It then plays in Game Mode with the Deck's controls.

Requirements: 64-bit Linux with glibc 2.38 or newer (SteamOS 3.6+, current Arch / CachyOS, Fedora 39+, Ubuntu 24.04+), a Vulkan driver and Python 3 for the first import. So far it has only been tested on a Steam Deck OLED. The Windows release also runs under Proton.

## Features

### Graphics & Performance

- **Native PC Rendering:** DirectX 12 with automatic Vulkan fallback
- **Up to 4K resolution** with fullscreen and windowed modes
- **60 FPS** gameplay with V-Sync and optional FPS counter
- **Widescreen:** 4:3, 16:9 and 21:9 ultrawide
- **Render Scale:** 1x, 1.5x, 2x or 3x
- **AMD FSR** upscaling and texture filtering options
- **4x Anti-Aliasing** by default with the native renderer
- Color filters and Camera Bob toggle
- **Classic and Enhanced Graphics:** Switch instantly using F or RB

The native renderer PLUME significantly reduces CPU and GPU overhead compared with the previous renderer, making the game more accessible on older laptops and integrated graphics.

![GoldenEye 007 Ultrawide Gameplay](docs/screenshots/gameplay-ultrawide.jpg)

### Controls & Quality of Life

- Full **keyboard and mouse** support with rebindable keys and adjustable sensitivity
- **Xbox controller** support, with optional modern stick look (linear camera, adjustable deadzones, every pad in split-screen)
- Native PC settings menus
- Optional 100% completion unlocks for missions, difficulties and cheats
- Improved aiming, including mouse-controlled tank turret and sniper zoom
- Built-in update checker
- Portable installation with local saves and settings

### Multiplayer

- **LAN multiplayer** and online play through Virtual LAN services
- Compatible with Radmin VPN, ZeroTier and Hamachi (Tailscale doesn't pass on the broadcasts the game uses to find matches)
- Multiplayer music synchronised between players
- Fixes for map boundaries, collision, weapons and character selection

#### Playing over LAN or Radmin VPN

You don't enter any IP address or forward any ports: the game finds matches on the network by itself.

1. Every player runs the same version, joins the same network (for a virtual LAN, the same Radmin VPN / ZeroTier / Hamachi network) and can ping the others.
2. Tick **Allow LAN play through Windows Firewall** in setup (hold Shift while starting the game to open it) and press Play; Windows asks for permission once. Or, when Windows Firewall asks, allow GoldenEye 007 on **both Private and Public** networks (virtual LANs usually count as public). If you missed it: *Windows Security > Firewall & network protection > Allow an app through firewall*, then tick both for every GoldenEye 007 entry.
3. The host picks **Multiplayer > LAN or Virtual LAN > Create Match**. The others pick **Join Match** (the list keeps refreshing). In the lobby the host points the crosshair at **START** and presses A (E on the keyboard).

Still nothing? The game uses UDP ports 1000 and 1001, so other firewall or antivirus software must allow them too. **Help & Options > Online Settings** shows **This PC's Address**. On Automatic the game picks a Radmin VPN or Hamachi network itself; for other virtual LANs, or if it shows the wrong network, set **LAN Address** to your virtual LAN (the game restarts when you leave the page). Playing on a home network while Radmin VPN or Hamachi is connected? Disconnect it, or set **LAN Address** to the home network on that PC. In the newest log in `resources\runtime\logs`, the `[lan-check]` lines show the PC's networks and its Windows Firewall rules for the game, and the `[lan]` lines show which address the game used and whether anything arrived from the other PC. Please attach that log from each PC when you report a problem.

![GoldenEye 007 LAN Multiplayer](docs/screenshots/lan-match.jpg)

## Keyboard & Mouse Controls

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
| F | Toggle original / enhanced graphics |
| Ctrl | Crouch |
| Tab | Objectives / Scores |
| Esc / Enter | Pause |
| Arrow Keys | D-pad |

Keys can be customised under **Help & Options → Keyboard & Mouse** or through the in-game watch menu.

Xbox controllers use the original console controls. Turn on **Help & Options → Gamepad Look → Modern Stick Look** for a linear right-stick camera like the mouse: no acceleration ramp, no spring back to the middle when aiming or letting go, and your own deadzone, speed and response curve. It works for every controller in split-screen, and each player keeps their own Look Up/Down setting.

## Improvements & Fixes

Alongside the PC enhancements, several issues from the original unreleased build have been addressed:

- Fixed mission progression issues, including Cradle and Runway.
- Restored missing geometry and visual effects across several levels.
- Improved NPC behaviour, guard bodies and weapon effects.
- Fixed multiplayer collision issues in Bunker and Frigate.
- Fixed multiplayer shotgun damage and character selection problems.
- Corrected music playback, sound effects and menu issues.
- Improved performance and stability on integrated graphics.

For detailed changes, see the [GitHub Releases](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases).

## Updates

Check for new versions through **Help & Options → Check for Updates**.

Updates are downloaded and installed without affecting your imported game files, saves or settings.

Alternatively, download the latest release ZIP and extract it over your existing installation.

Older installations using a separate setup executable and `Game` folder can also be imported during setup.

## Known Limitations

- The Linux build is experimental and has only been tested on a Steam Deck OLED; it has no in-game updater (download the new release instead).
- Only the supported GoldenEye 007 XBLA build (Title ID `584108A9`) is accepted.
- Some issues inherited from the original incomplete unreleased build may remain.
- Windows SmartScreen may warn about the unsigned executable.
- Windows Firewall may request permission for multiplayer connections.

**Renderer compatibility:** If you experience issues with the native renderer, the previous renderer can be enabled by setting `gpu_native = false` in `resources\userdata\ge.toml`.

## Reporting Issues

Found a bug? [Open a GitHub Issue](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues) and include your latest log from:

`resources\runtime\logs\`

**For performance, stuttering or freezing issues:**

1. Open `resources\userdata\ge.toml`.
2. Set `performance_diagnostics = true`.
3. Reproduce the issue and close the game.
4. Attach the latest `ge_NNN.log` to your report.
5. Set diagnostics back to `false` afterwards.

For NPC pathfinding or mission progression problems, use `npc_path_log = true` instead.

## Building on Linux

You need clang 20 or newer, CMake, Ninja, Python 3, `patchelf` and a Vulkan driver; the SDK builds SDL3 itself. The release is built in an Ubuntu 24.04 container (`clang-20`), which keeps the glibc requirement at 2.38. On distributions where `clang` is older, pass `-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20` to the configure steps.

```bash
python3 tools/extract_stfs.py <your package> game
cmake --preset linux-amd64-release
cmake --build --preset linux-amd64-release --target ge_codegen
cmake --preset linux-amd64-release
cmake --build --preset linux-amd64-release
tools/make_linux_release.sh      # out/release/...-linux-x86_64.tar.gz
```

To run a development build directly, link the extracted game data beside it: `ln -sfn ../../../game "out/build/linux-amd64-release/assets"`.

## Development & Credits

This project builds upon the work of:

- [GoldenEye Recomp](https://github.com/SunJaycy/GoldenEye-Recomp) by SunJaycy – Original ReXGlue recompilation.
- [GoldenEye Recomp Watch Music Fix](https://github.com/mrfox-1/GoldenEye-Recomp-Watch-Music-Fix) by mrfox-1 and contributors – Community fixes.
- BeanTools Community Edition – Original XBLA fixes.
- [ReXGlue](https://github.com/rexglue/rexglue-sdk) by Tom Clay and contributors – Static recompilation framework.
- [Plume](https://github.com/zolaware/plume) and [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) – Native rendering and shader translation.

The project's own game-port code is released under [The Unlicense](LICENSE). The launcher includes GPL-3.0 components derived from [Velocity](https://github.com/hetelek/Velocity), and third-party dependencies retain their respective licences. See [packaging/licenses](packaging/licenses) and [packaging/licenses-native](packaging/licenses-native) for additional terms.

---

*GoldenEye 007, James Bond and Xbox are trademarks or property of their respective owners. This is an independent fan project and is not affiliated with or endorsed by the rights holders.*
