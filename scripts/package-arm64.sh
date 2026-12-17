#!/bin/sh
# Package the verified Apple Silicon app without rebuilding a second architecture.
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"
export BUILD_DIR="${BUILD_DIR:-$repo/build-release}"
BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh
scripts/verify-macos.sh
out="$(cd "$BUILD_DIR" && pwd)"
archive=MetasequoiaIME-arm64.zip
stage="$(mktemp -d "$out/package-XXXXXX")"
trap 'rm -rf "$stage"' EXIT
ditto -c -k --keepParent "$out/app/MetasequoiaIME.app" "$stage/$archive"
(cd "$stage" && shasum -a 256 "$archive" > "$archive.sha256")
mv "$stage/$archive" "$stage/$archive.sha256" "$out/"
echo "Verified Apple Silicon package: $out/$archive"
