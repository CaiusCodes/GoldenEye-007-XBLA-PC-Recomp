#!/usr/bin/env bash
# Builds the Linux portable release in out/release:
#   GoldenEye-007-XBLA-PC-Recomp-v<VERSION>-linux-x86_64.tar.gz holding one folder
#   "GoldenEye 007/" = "GoldenEye 007.sh" (launcher: opens setup on the first run,
#   which imports the player's package), README.txt, recomplauncher.json, licenses/,
#   resources/runtime/ (game, setup, its .so files, pictures, ge_update.py, version.txt).
# Run after: cmake --build --preset linux-amd64-release
# Usage: tools/make_linux_release.sh [version]   (default: the VERSION file)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${1:-$(tr -d ' \r\n' < "$ROOT/VERSION")}"
BUILD="$ROOT/out/build/linux-amd64-release"
PKG="$ROOT/packaging"
OUT="$ROOT/out/release"
NAME="GoldenEye-007-XBLA-PC-Recomp-v$VERSION-linux-x86_64"
# The same tarball under a name that never changes, uploaded beside the versioned one: the
# README's download link (releases/latest/download/<this name>) always gets the latest release,
# and RecompLauncher picks a release's file for each system by the words Windows-x64 / Linux-x64.
# The updater (ge_update.py) keeps downloading the versioned name.
FIXED="GoldenEye-007-Linux-x64.tar.gz"
STAGE="$OUT/staging-linux/GoldenEye 007"
RUNTIME="$STAGE/resources/runtime"

for f in "GoldenEye 007" "GoldenEye 007 Setup" librexruntime.so librexgpu-xenos.so; do
  [ -f "$BUILD/$f" ] || { echo "missing $BUILD/$f - build first" >&2; exit 1; }
done

rm -rf "$OUT/staging-linux" "$OUT/$NAME.tar.gz" "$OUT/$FIXED"
mkdir -p "$RUNTIME" "$STAGE/licenses"

install -m 755 "$PKG/linux/GoldenEye 007.sh" "$STAGE/GoldenEye 007.sh"
sed "s/@VERSION@/$VERSION/g" "$PKG/linux/README.txt" > "$STAGE/README.txt"
# RecompLauncher reads this from the top of the release (it never reads the repo's copy).
install -m 644 "$ROOT/recomplauncher.json" "$STAGE/recomplauncher.json"
cp "$PKG"/licenses/*.txt "$STAGE/licenses/"

install -m 755 "$BUILD/GoldenEye 007" "$BUILD/GoldenEye 007 Setup" "$RUNTIME/"
install -m 644 "$BUILD/librexruntime.so" "$BUILD/librexgpu-xenos.so" "$RUNTIME/"
# The native renderer's shader compiler (DXC, HLSL -> SPIR-V on the player's PC):
# without it the game falls back to the classic renderer.
if [ -f "$BUILD/libdxcompiler.so" ]; then
  install -m 644 "$BUILD/libdxcompiler.so" "$RUNTIME/"
  for f in LICENSE-DirectXShaderCompiler.txt LICENSE-MIT-DirectXShaderCompiler.txt ThirdPartyNotices-DirectXShaderCompiler.txt; do
    [ -f "$PKG/licenses-native/$f" ] && cp "$PKG/licenses-native/$f" "$STAGE/licenses/"
  done
else
  echo "note: no libdxcompiler.so in the build: this release has the classic renderer only" >&2
fi
# Only $ORIGIN: the SDK build leaves its own build folder in librexgpu-xenos.so's search path.
if command -v patchelf >/dev/null 2>&1; then
  for f in "$RUNTIME/GoldenEye 007" "$RUNTIME"/*.so; do patchelf --set-rpath '$ORIGIN' "$f"; done
else
  echo "patchelf not found: install it (it clears build paths from the libraries' search path)" >&2; exit 1
fi
# The crosshair: setup's window icon and the application menu entry it can make.
install -m 644 "$PKG/art/game-crosshair.png" "$RUNTIME/icon.png"
# Check for Updates and "GoldenEye 007.sh --update" (download, checksum, install).
install -m 644 "$ROOT/tools/ge_update.py" "$RUNTIME/"
for shape in 169 219; do
  [ -f "$PKG/menu-backdrop-$shape.png" ] && cp "$PKG/menu-backdrop-$shape.png" "$RUNTIME/"
done
for folder in textures portraits; do
  if [ -d "$PKG/$folder" ]; then mkdir -p "$RUNTIME/$folder"; cp "$PKG/$folder"/*.png "$RUNTIME/$folder/" 2>/dev/null || true; fi
done
# Pipeline recipes recorded playing the game (tools/export_pipeline_recipes.py).
[ -f "$PKG/native_pipelines.txt" ] && cp "$PKG/native_pipelines.txt" "$RUNTIME/"
printf '%s' "$VERSION" > "$RUNTIME/version.txt"

# Audit: no game data, no build-machine paths, nothing unexpected.
bad=0
for f in default.xex guest_image.bin; do
  if find "$STAGE" -name "$f" | grep -q .; then echo "AUDIT: $f must never ship" >&2; bad=1; fi
done
if grep -rlaF -- "$HOME" "$STAGE" >/dev/null 2>&1; then
  echo "AUDIT: the builder's home folder ($HOME) appears in:" >&2; grep -rlaF -- "$HOME" "$STAGE" >&2; bad=1
fi
for f in "$RUNTIME/GoldenEye 007" "$RUNTIME/GoldenEye 007 Setup" "$RUNTIME"/*.so; do
  rp="$(readelf -d "$f" | sed -n 's/.*\(RPATH\|RUNPATH\).*\[\(.*\)\]/\2/p')"
  [ -z "$rp" ] || [ "$rp" = '$ORIGIN' ] || { echo "AUDIT: $f search path $rp" >&2; bad=1; }
done
[ "$bad" = 0 ] || { echo "Release audit failed." >&2; exit 1; }

(cd "$OUT/staging-linux" && tar --owner=0 --group=0 -czf "$OUT/$NAME.tar.gz" "GoldenEye 007")
cp "$OUT/$NAME.tar.gz" "$OUT/$FIXED"
echo "TAR:    $OUT/$NAME.tar.gz"
echo "Same:   $OUT/$FIXED (upload both)"
echo "Size:   $(du -sh "$OUT/$NAME.tar.gz" | cut -f1)"
echo "SHA256: $(sha256sum "$OUT/$NAME.tar.gz" | cut -d' ' -f1)"
