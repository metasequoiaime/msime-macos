#!/bin/sh
# Build both slices, share factory data, and verify the merged offline package.
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
case "$(uname -m)" in
    arm64) other=x86_64; cross="$repo/build-intel" ;;
    x86_64) other=arm64; cross="$repo/build-arm64" ;;
    *) echo 'Unsupported build host' >&2; exit 1 ;;
esac
export BUILD_DIR="${BUILD_DIR:-$repo/build-release}"
BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh
cmake -S . -B "$cross" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DCMAKE_OSX_ARCHITECTURES="$other" -DMSIME_VOICE_OVERLAYS=ON \
    -DFETCHCONTENT_SOURCE_DIR_MSIME_ZSTD="$(cd "$BUILD_DIR/_deps/msime_zstd-src" && pwd)"
cmake --build "$cross" --target MetasequoiaIME msime-input-source
out="$repo/build-universal"
mkdir -p "$out"
stage="$(mktemp -d "$out/stage-XXXXXX")"
trap 'rm -rf "$stage"' EXIT
app=MetasequoiaIME.app
helper="$app/Contents/Helpers/MetasequoiaImeSettings.app"
ditto "$BUILD_DIR/app/$app" "$stage/$app"
for path in "$app/Contents/MacOS/MetasequoiaIME" "$helper/Contents/MacOS/MetasequoiaImeSettings" msime-input-source; do
    lipo -create "$BUILD_DIR/app/$path" "$cross/app/$path" -output "$stage/$path"
    lipo "$stage/$path" -verify_arch arm64 x86_64
done
for path in msime-input-source "$helper" "$app"; do
    codesign --force --timestamp=none --sign "${SIGN_IDENTITY:--}" "$stage/$path"
done
APP_DIR="$stage" scripts/verify-macos.sh
archive=MetasequoiaIME-universal.zip
(cd "$stage" && ditto -c -k --keepParent "$app" "$archive")
# Replace only the dedicated outputs after the staged package has passed verification.
rm -rf "$out/$app"
mv "$stage/$app" "$stage/msime-input-source" "$stage/$archive" "$out/"
(cd "$out" && shasum -a 256 "$archive" > "$archive.sha256")
echo "Verified universal build in $out"
