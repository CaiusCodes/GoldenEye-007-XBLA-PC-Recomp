#!/usr/bin/env bash
# Builds the macOS (Apple Silicon) portable release in out/release:
#   GoldenEye-007-XBLA-PC-Recomp-v<VERSION>-macos-arm64.zip holding one folder
#   "GoldenEye 007/" = "GoldenEye 007.sh" (launcher: imports the game data on the
#   first run, then starts the game), README.txt, recomplauncher.json, licenses/,
#   tools/extract_stfs.py, resources/runtime/ (game, its .dylib files, vulkan/,
#   pictures, native_pipelines.txt, version.txt).
# Mirrors tools/make_linux_release.sh; differences from Linux are marked MACOS.
# Run after: cmake --build --preset mac-arm64-release
# Usage: tools/make_macos_release.sh [version]   (default: the VERSION file)
# Requires: the Vulkan SDK (VULKAN_SDK set, as for the build) — see the
# MoltenVK note below.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${1:-$(tr -d ' \r\n' < "$ROOT/VERSION")}"
BUILD="$ROOT/out/build/mac-arm64-release"
PKG="$ROOT/packaging"
OUT="$ROOT/out/release"
NAME="GoldenEye-007-XBLA-PC-Recomp-v$VERSION-macos-arm64"
# The same zip under a name that never changes, uploaded beside the versioned one: the
# README's download link (releases/latest/download/<this name>) always gets the latest release,
# and RecompLauncher picks a release's file for each system by the words in its name
# (Windows-x64 / Linux-x64 / macOS-arm64).
# MACOS: it MUST be a .zip, not a .tar.gz like Linux. RecompLauncher's own source
# (elripalda/RecompLauncher, src-tauri/src/assets.rs, usable()) only accepts zip, dmg,
# rar and 7z on macOS — a .tar.gz scores as unusable and the launcher ignores the
# release entirely. A .zip also scores best on macOS (+12 vs -20 for a .dmg, and the
# source comment says a ZIP keeps the app as it is). The name scores +50 for the
# "macos" word and +20 for "arm64", so the launcher picks it over the Windows/Linux
# assets with no catalog change needed.
# MACOS: there is no updater on macOS yet (no ge_update.py), so nothing here
# downloads the versioned name.
FIXED="GoldenEye-007-macOS-arm64.zip"
STAGE="$OUT/staging-macos/GoldenEye 007"
RUNTIME="$STAGE/resources/runtime"

# MACOS: the macOS launcher script and README live in packaging/macos/ (like
# packaging/linux/ on Linux). Both must exist before this script runs.
for f in "GoldenEye 007" librexruntime.dylib librexgpu-xenos.dylib; do
  [ -f "$BUILD/$f" ] || { echo "missing $BUILD/$f - build first" >&2; exit 1; }
done
# The Vulkan runtime the SDK stages next to the game at build time
# (rexglue's _rexglue_stage_macos_vulkan_runtime).
for f in vulkan/lib/libMoltenVK.dylib vulkan/lib/libvulkan.1.dylib vulkan/share/vulkan/icd.d/MoltenVK_icd.json; do
  [ -f "$BUILD/$f" ] || { echo "missing $BUILD/$f - build first (the Vulkan runtime is staged by the build)" >&2; exit 1; }
done
for f in "$PKG/macos/GoldenEye 007.sh" "$PKG/macos/README.txt"; do
  [ -f "$f" ] || { echo "missing $f - add it first (see packaging/linux/ for the model)" >&2; exit 1; }
done
# MACOS: the MoltenVK the build stages is the one rexglue-sdk builds from
# source (rexglue-sdk/thirdparty/moltenvk, ~5 MB, arm64-only) and it renders
# wrong on Apple Silicon (black setup window, solid-brown menu). The Vulkan
# SDK's libMoltenVK.dylib (~11 MB, fat x86_64+arm64) renders correctly, so
# the release ships that one instead. The staged ICD json already points at
# ../../../lib/libMoltenVK.dylib, so it needs no change.
if [ -z "${VULKAN_SDK:-}" ]; then
  echo "VULKAN_SDK is not set - it must point at the Vulkan SDK used for the build (e.g. ~/VulkanSDK/1.4.363.1)" >&2
  exit 1
fi
[ -f "$VULKAN_SDK/macOS/lib/libMoltenVK.dylib" ] || { echo "missing $VULKAN_SDK/macOS/lib/libMoltenVK.dylib - is VULKAN_SDK pointing at a Vulkan SDK?" >&2; exit 1; }

rm -rf "$OUT/staging-macos" "$OUT/$NAME.zip" "$OUT/$FIXED"
mkdir -p "$RUNTIME" "$STAGE/licenses" "$STAGE/tools"

install -m 755 "$PKG/macos/GoldenEye 007.sh" "$STAGE/GoldenEye 007.sh"
sed "s/@VERSION@/$VERSION/g" "$PKG/macos/README.txt" > "$STAGE/README.txt"
# RecompLauncher reads this from the top of the release (it never reads the repo's copy).
install -m 644 "$ROOT/recomplauncher.json" "$STAGE/recomplauncher.json"
cp "$PKG"/licenses/*.txt "$STAGE/licenses/"
# The package importer: the game binary has no --prepare handling and there is
# no macOS Setup binary, so the launcher script imports with this script.
install -m 755 "$ROOT/tools/extract_stfs.py" "$STAGE/tools/extract_stfs.py"

install -m 755 "$BUILD/GoldenEye 007" "$RUNTIME/"
install -m 644 "$BUILD/librexruntime.dylib" "$BUILD/librexgpu-xenos.dylib" "$RUNTIME/"
# The staged Vulkan runtime (loader + ICD), with the SDK's MoltenVK in place
# of the one the build staged (see the note above).
cp -R "$BUILD/vulkan" "$RUNTIME/"
install -m 755 "$VULKAN_SDK/macOS/lib/libMoltenVK.dylib" "$RUNTIME/vulkan/lib/libMoltenVK.dylib"
# MACOS: no native renderer on macOS yet (no dxcompiler on macOS), so the
# classic renderer is the only one; there is no libdxcompiler.dylib to ship
# and no licenses-native files to copy.
# The crosshair: the game window icon.
install -m 644 "$PKG/art/game-crosshair.png" "$RUNTIME/icon.png"
# MACOS: no ge_update.py on macOS yet (no updater); updates come from
# RecompLauncher or by downloading a new release.
for shape in 169 219; do
  [ -f "$PKG/menu-backdrop-$shape.png" ] && cp "$PKG/menu-backdrop-$shape.png" "$RUNTIME/"
done
for folder in textures portraits; do
  if [ -d "$PKG/$folder" ]; then mkdir -p "$RUNTIME/$folder"; cp "$PKG/$folder"/*.png "$RUNTIME/$folder/" 2>/dev/null || true; fi
done
# Pipeline recipes recorded playing the game (tools/export_pipeline_recipes.py).
[ -f "$PKG/native_pipelines.txt" ] && cp "$PKG/native_pipelines.txt" "$RUNTIME/"
printf '%s' "$VERSION" > "$RUNTIME/version.txt"

# Only relative search paths: the SDK build leaves its own build folder in
# librexgpu-xenos.dylib's search path (the Linux script clears it with
# patchelf --set-rpath '$ORIGIN'). On macOS the equivalent is install_name_tool:
# drop every absolute rpath, and make sure a relative one is left
# (@loader_path = the file's own folder, where its sibling libraries live).
# install_name_tool invalidates an ad-hoc signature, so re-sign ad-hoc after.
for f in "$RUNTIME/GoldenEye 007" "$RUNTIME"/*.dylib; do
  while IFS= read -r rp; do
    case "$rp" in
      /*) install_name_tool -delete_rpath "$rp" "$f" ;;
    esac
  done < <(otool -l "$f" | grep -A2 'LC_RPATH' | sed -n 's/^ *path \(.*\) (offset.*$/\1/p')
  if ! otool -l "$f" | grep -A2 'LC_RPATH' | grep -q 'path @loader_path\|path @executable_path'; then
    install_name_tool -add_rpath @loader_path "$f"
  fi
  if command -v codesign >/dev/null 2>&1; then codesign --force --sign - "$f" 2>/dev/null || true; fi
done

# The game binary carries the build machine's object-file paths in its symbol
# table (N_OSO entries, one per .o file, in __LINKEDIT) — strip it so the
# release ships no build-machine paths. Strip after install_name_tool and
# re-sign ad-hoc after, since strip invalidates the signature.
strip "$RUNTIME/GoldenEye 007"
if command -v codesign >/dev/null 2>&1; then codesign --force --sign - "$RUNTIME/GoldenEye 007" 2>/dev/null || true; fi

# Audit: no game data, no build-machine paths, nothing unexpected.
bad=0
for f in default.xex guest_image.bin; do
  if find "$STAGE" -name "$f" | grep -q .; then echo "AUDIT: $f must never ship" >&2; bad=1; fi
done
if grep -rlaF -- "$HOME" "$STAGE" >/dev/null 2>&1; then
  echo "AUDIT: the builder's home folder ($HOME) appears in:" >&2; grep -rlaF -- "$HOME" "$STAGE" >&2; bad=1
fi
# The shipped MoltenVK must be the SDK's, not the one the build staged.
if ! cmp -s "$VULKAN_SDK/macOS/lib/libMoltenVK.dylib" "$RUNTIME/vulkan/lib/libMoltenVK.dylib"; then
  echo "AUDIT: $RUNTIME/vulkan/lib/libMoltenVK.dylib is not the Vulkan SDK's copy" >&2; bad=1
fi
# The ICD json must point at the shipped library.
if ! grep -q "libMoltenVK.dylib" "$RUNTIME/vulkan/share/vulkan/icd.d/MoltenVK_icd.json"; then
  echo "AUDIT: MoltenVK_icd.json does not point at libMoltenVK.dylib" >&2; bad=1
fi
# MACOS: otool instead of readelf. No LC_RPATH may point at the build machine:
# every rpath must be @executable_path, @loader_path or @rpath relative, and no
# dependency may be a build-machine absolute path (only @rpath/@executable_path/
# @loader_path, /usr/lib and /System/Library are allowed).
for f in "$RUNTIME/GoldenEye 007" "$RUNTIME"/*.dylib; do
  while IFS= read -r rp; do
    case "$rp" in
      @executable_path*|@loader_path*|@rpath*) ;;
      *) echo "AUDIT: $f rpath $rp is not @executable_path/@loader_path/@rpath relative" >&2; bad=1 ;;
    esac
  done < <(otool -l "$f" | grep -A2 'LC_RPATH' | sed -n 's/^ *path \(.*\) (offset.*$/\1/p')
  while IFS= read -r dep; do
    case "$dep" in
      @rpath/*|@executable_path/*|@loader_path/*|/usr/lib/*|/System/Library/*) ;;
      *) echo "AUDIT: $f links $dep (absolute path, not a system library)" >&2; bad=1 ;;
    esac
  done < <(otool -L "$f" | tail -n +2 | sed 's/^[[:space:]]*\([^ ]*\) (.*$/\1/')
done
[ "$bad" = 0 ] || { echo "Release audit failed." >&2; exit 1; }

# MACOS: a .zip, not a .tar.gz (see the note at the top: the launcher ignores .tar.gz
# on macOS). Info-ZIP zip stores the Unix modes, and the launcher's unzip applies them
# (install.rs: mode & 0o777 | 0o600), so "GoldenEye 007" and "GoldenEye 007.sh" stay
# executable after install. -X drops the macOS extended attributes (no __MACOSX/._).
(cd "$OUT/staging-macos" && zip -r -X -q "$OUT/$NAME.zip" "GoldenEye 007")
cp "$OUT/$NAME.zip" "$OUT/$FIXED"
echo "ZIP:    $OUT/$NAME.zip"
echo "Same:   $OUT/$FIXED (upload both)"
echo "Size:   $(du -sh "$OUT/$NAME.zip" | cut -f1)"
if command -v shasum >/dev/null 2>&1; then
  echo "SHA256: $(shasum -a 256 "$OUT/$NAME.zip" | cut -d' ' -f1)"
else
  echo "SHA256: $(sha256sum "$OUT/$NAME.zip" | cut -d' ' -f1)"
fi
