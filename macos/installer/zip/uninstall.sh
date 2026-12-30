#!/bin/sh
# 卸载当前用户的水杉输入法，保留设置和词库。用法：sh uninstall.sh
set -eu
bundle_id=com.metasequoiaime.inputmethod.MetasequoiaIME
here="$(cd "$(dirname "$0")" && pwd)"
dest="$HOME/Library/Input Methods/msime-macos.app"
fail() { echo "错误：$*" >&2; exit 1; }
[ "$(id -u)" != 0 ] || fail "请用平时登录的账户运行，不要加 sudo"
[ ! -L "$dest" ] || fail "$dest 是符号链接"
[ -e "$dest" ] || { echo "没有安装水杉输入法。"; exit 0; }
[ "$(/usr/bin/plutil -extract CFBundleIdentifier raw "$dest/Contents/Info.plist" 2>/dev/null || true)" = "$bundle_id" ] ||
    fail "$dest 是另一个应用"
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
/usr/bin/ditto "$here/msime-input-source" "$stage/msime-input-source"
/usr/bin/xattr -dr com.apple.quarantine "$stage"
chmod 755 "$stage/msime-input-source"
status=0
sources="$("$stage/msime-input-source" list)" || status=$?
# 2 means that nothing is registered.
[ "$status" = 0 ] || [ "$status" = 2 ] || fail "读不到输入源状态，没有卸载"
case "$sources" in *selected=1*) fail "正在使用水杉，请先切换到其他输入法再卸载" ;; esac
pkill -U "$(id -u)" -f "^$dest/Contents/" 2>/dev/null || true
rm -rf "$dest"
echo "已卸载。设置和词库保留在 ~/Library/Application Support/metasequoiaime。"
echo "输入法列表里还有「水杉」时，请在「系统设置 → 键盘 → 文字输入 → 编辑」里移除，或重新登录。"
