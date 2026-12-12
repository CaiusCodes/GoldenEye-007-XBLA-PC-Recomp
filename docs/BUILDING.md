# Building from source

Both platforms need your own GoldenEye 007 XBLA package (Title ID `584108A9`, the supported build). The recompiled code is generated from your own `default.xex`, so it's never committed, and the release packages never contain game data.

ReXGlue is the `rexglue-sdk` submodule, pinned to upstream v0.10.0. This project's changes to it are kept in `patches/rexglue.patch`, which CMake applies automatically. ReXGlue's dependencies are nested deeply, so clone with long paths enabled:

```
git -c core.longpaths=true clone --recurse-submodules --shallow-submodules https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp.git
```

## Windows

You'll need Git, CMake 3.25 or newer, Ninja, LLVM/Clang (installed in `C:\Program Files\LLVM`), Python 3, Windows PowerShell, and Visual Studio 2022 or newer with the C++ workload (for the Windows SDK and the Visual C++ runtime the release ships).

Extract your package into `game\`, generate the recompiled code, then build:

```powershell
.\tools\Extract-STFS.ps1 -Path <your package> -OutputDir game
cmake --preset win-amd64-release
cmake --build --preset win-amd64-release --target ge_codegen
cmake --preset win-amd64-release
cmake --build --preset win-amd64-release
```

The `ge_codegen` step builds ReXGlue's code generator and translates `game\default.xex` into C++ in `generated\`; the second configure picks that code up. Later builds rerun the generator by themselves when its inputs change. `ge_config.toml` holds the function addresses and hooks the generator uses.

The game is built to `out\build\win-amd64-release\GoldenEye 007.exe`. To run it from there, link the extracted package in as its `assets` folder:

```powershell
New-Item -ItemType Junction -Path "out\build\win-amd64-release\assets" -Target game
```

`Make Release.bat` (or `.\tools\Make-Release.ps1`) builds the launcher and the release ZIP in `out\release`. The version comes from the `VERSION` file.

## Linux

You'll need clang 20 or newer, CMake, Ninja, Python 3, `patchelf` and a Vulkan driver; the SDK builds SDL3 itself. The release is built in an Ubuntu 24.04 container (`clang-20`), which keeps the glibc requirement at 2.38. Where `clang` is older, pass `-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20` to the configure steps.

```bash
python3 tools/extract_stfs.py <your package> game
cmake --preset linux-amd64-release
cmake --build --preset linux-amd64-release --target ge_codegen
cmake --preset linux-amd64-release
cmake --build --preset linux-amd64-release
tools/make_linux_release.sh      # out/release/...-linux-x86_64.tar.gz
```

To run a development build directly, link the extracted game data beside it:

```bash
ln -sfn ../../../game "out/build/linux-amd64-release/assets"
```

## macOS

You'll need an Apple Silicon Mac (M1 or newer) with the Xcode Command Line Tools, CMake, Ninja, Python 3 and the Vulkan SDK 1.4.363.1 or newer, and your own package. The build is arm64 only; Intel Macs are not supported.

```bash
python3 tools/extract_stfs.py <your package> game
cmake --preset mac-arm64-release
cmake --build --preset mac-arm64-release --target ge_codegen
cmake --preset mac-arm64-release
cmake --build --preset mac-arm64-release
VULKAN_SDK=~/VulkanSDK/1.4.363.1 tools/make_macos_release.sh   # out/release/GoldenEye-007-macOS-arm64.zip
```

`tools/make_macos_release.sh` stages the release in `out/release`: the game, its libraries, the Vulkan runtime, the macOS launcher script (`packaging/macos/GoldenEye 007.sh`), the README and `recomplauncher.json`, and zips it as `GoldenEye-007-macOS-arm64.zip` (plus a versioned copy). The script replaces the MoltenVK the build stages — the one ReXGlue builds from source renders wrong on Apple Silicon (black setup window, solid-brown menu) — with the Vulkan SDK's, strips the build machine's paths from the game binary, and audits the result before packaging: every library search path must be relative and no file may contain the builder's home folder.

The zip is unsigned, so on first launch macOS Gatekeeper blocks each library once; allow them in System Settings → Privacy & Security, or clear the quarantine in one go with `xattr -dr com.apple.quarantine "GoldenEye 007"`. A signed release needs a Developer ID certificate and notarization, which the script does not do.

To install from RecompLauncher, extract the zip anywhere you can write to and adopt the `GoldenEye 007` folder (Settings → Bring your games → Choose a folder…), or install it from a GitHub release that carries the macOS zip. The first launch imports the game from your package and only happens once.

