#!/bin/sh
# Install msime-macos and migrate only this project's previous bundle name.
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:-$repo/build-release}"
src="${1:-$build/app/msime-macos.app}"
tool="$(dirname "$src")/msime-input-source"
root="$HOME/Library/Input Methods"
dest="$root/msime-macos.app"
legacy="$root/MetasequoiaIME.app"
bundle_id=com.metasequoiaime.inputmethod.MetasequoiaIME
bundle_identifier() {
    plutil -extract CFBundleIdentifier raw "$1/Contents/Info.plist" 2>/dev/null || true
}
if [ "$(bundle_identifier "$src")" != "$bundle_id" ] || [ ! -x "$src/Contents/MacOS/msime-macos" ]; then
    echo "Expected msime-macos.app at $src" >&2
    exit 1
fi
if [ -L "$dest" ] || { [ -e "$dest" ] && [ "$(bundle_identifier "$dest")" != "$bundle_id" ]; }; then
    echo "Another application owns $dest" >&2
    exit 1
fi
mkdir -p "$root"
stage="$(mktemp -d "$HOME/Library/.msime-install-XXXXXX")"
cleanup_install() {
    if [ ! -e "$dest" ] && [ -d "$stage/previous" ]; then mv "$stage/previous" "$dest" || return; fi
    rm -rf "$stage"
}
trap cleanup_install EXIT
identity="${SIGN_IDENTITY:-$(security find-identity -v -p codesigning 2>/dev/null | awk '/Apple Development:/ {print $2; exit}')}"
ditto "$src" "$stage/new.app"
codesign --force --deep --timestamp=none --sign "${identity:--}" "$stage/new.app"
codesign --verify --deep --strict "$stage/new.app"
if [ -d "$dest" ]; then
    pkill -f "^$dest/Contents/MacOS/msime-macos( |$)" 2>/dev/null || true
    pkill -f "^$dest/Contents/Helpers/MetasequoiaImeSettings.app/Contents/MacOS/MetasequoiaImeSettings( |$)" 2>/dev/null || true
    pkill -f "^$dest/Contents/Helpers/水杉输入法.app/Contents/MacOS/MetasequoiaImeSettings( |$)" 2>/dev/null || true
    mv "$dest" "$stage/previous"
fi
mv "$stage/new.app" "$dest"
if [ ! -L "$legacy" ] && [ "$(bundle_identifier "$legacy")" = "$bundle_id" ]; then
    pkill -f "^$legacy/Contents/MacOS/MetasequoiaIME( |$)" 2>/dev/null || true
    mv "$legacy" "$stage/legacy"
fi
if [ -x "$tool" ]; then
    "$tool" register "$dest" || echo 'Registration may require a new login.' >&2
    "$tool" enable || echo 'Enable 水杉 in Keyboard settings.' >&2
    "$tool" list || true
fi
# Start without taking focus. Adding -j also hides IMK's nonactivating candidate panels.
/usr/bin/open -g "$dest"
printf 'Installed %s\n在输入法菜单中选择“水杉”（msime-macos）。首次安装可能需要重新登录。\n' "$dest"
