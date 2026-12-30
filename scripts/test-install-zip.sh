#!/bin/sh
# 在临时 HOME 里测试压缩包的 install.sh / uninstall.sh。输入源工具和 open 用替身，不会改动真实的输入法。
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"
trap 'status=$?; rm -rf "$work"; [ "$status" = 0 ] || echo "压缩包安装脚本测试失败" >&2; exit "$status"' EXIT
export HOME="$work/home"
pkg="$work/水杉 包"
app="$pkg/msime-macos.app"
dest="$HOME/Library/Input Methods/msime-macos.app"
mkdir -p "$HOME/Library/Input Methods" "$work/bin" "$app/Contents/MacOS"
cp "$repo/macos/installer/zip/"*.sh "$pkg/"
printf '#!/bin/sh\necho "open $*" >> "%s/calls"\n' "$work" > "$work/bin/open"
cat > "$pkg/msime-input-source" <<'TOOL'
#!/bin/sh
echo "$*" >> "$HOME/../calls"
[ "$1" != list ] || echo "source enabled=1 selected=${FAKE_SELECTED:-0}"
[ "$1" != "${FAKE_FAIL:-}" ]
TOOL
chmod 755 "$work/bin/open" "$pkg/msime-input-source"
export PATH="$work/bin:$PATH"
make_app() {
    cp /usr/bin/true "$app/Contents/MacOS/msime-macos"
    cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>com.metasequoiaime.inputmethod.MetasequoiaIME</string>
<key>CFBundleExecutable</key><string>msime-macos</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>$1</string>
<key>LSMinimumSystemVersion</key><string>${2:-13.0}</string>
</dict></plist>
PLIST
    codesign --force --timestamp=none --sign - "$app" 2>/dev/null
}
installed() { plutil -extract CFBundleShortVersionString raw "$dest/Contents/Info.plist"; }
expect() { # expect <exit code> <command...>
    want="$1"; shift; got=0
    "$@" > "$work/out" 2>&1 || got=$?
    [ "$got" = "$want" ] || { echo "失败：$* 返回 ${got}，应为 $want" >&2; cat "$work/out" >&2; exit 1; }
    [ -z "$(find "$HOME/Library" -maxdepth 1 -name '.msime-install-*')" ] || { echo "失败：留下了临时目录" >&2; exit 1; }
}

make_app 1.0.0
xattr -w com.apple.quarantine '0081;00000000;Test;' "$app"
xattr -w com.apple.quarantine '0081;00000000;Test;' "$app/Contents/MacOS/msime-macos"
xattr -w com.apple.quarantine '0081;00000000;Test;' "$pkg/msime-input-source"
expect 0 sh "$pkg/install.sh" --check
[ ! -e "$dest" ]
[ ! -e "$work/calls" ]
expect 0 sh "$pkg/install.sh"
[ "$(installed)" = 1.0.0 ]
case "$(xattr -r "$dest")" in *quarantine*) echo "失败：隔离标记还在" >&2; exit 1 ;; esac
[ "$(cat "$work/calls")" = "register $dest
enable
list
open -g $dest" ]

# An upgrade replaces the app and drops files that the new version no longer has.
touch "$dest/Contents/stale"
make_app 1.1.0
expect 0 sh "$pkg/install.sh"
[ "$(installed)" = 1.1.0 ]
[ ! -e "$dest/Contents/stale" ]
make_app 1.2.0
expect 3 env FAKE_FAIL=enable sh "$pkg/install.sh"
[ "$(installed)" = 1.2.0 ]

# Failures leave the installed version alone.
make_app 9.0.0 99.0
expect 1 sh "$pkg/install.sh"
make_app 1.3.0
printf '#!/bin/sh\ncase "$1" in */new.app) exit 1 ;; esac\nexec /bin/mv "$@"\n' > "$work/bin/mv"
chmod 755 "$work/bin/mv"
expect 1 sh "$pkg/install.sh"
rm "$work/bin/mv"
[ "$(installed)" = 1.2.0 ]
echo x >> "$app/Contents/Info.plist"
expect 1 sh "$pkg/install.sh"
make_app 1.3.0
ditto "$app" "$HOME/Library/Input Methods/copy.app"
expect 1 sh "$pkg/install.sh"
rm -rf "$HOME/Library/Input Methods/copy.app"
expect 1 sh "$pkg/install.sh" --unknown
[ "$(installed)" = 1.2.0 ]
expect 0 sh "$pkg/install.sh" --adhoc
[ "$(installed)" = 1.3.0 ]
codesign --verify --deep --strict "$dest"

expect 1 env FAKE_SELECTED=1 sh "$pkg/uninstall.sh"
[ -d "$dest" ]
expect 0 sh "$pkg/uninstall.sh"
[ ! -e "$dest" ]
expect 0 sh "$pkg/uninstall.sh"
echo "压缩包安装脚本测试通过"
