#!/bin/sh
# 把压缩包里的水杉输入法装到当前用户的 ~/Library/Input Methods。
#   sh install.sh --check    只检查能否安装，不做任何改动
#   sh install.sh            安装或升级，保留设置和词库
#   sh install.sh --adhoc    仅当原签名在这台 Mac 上不可用时：改用本机临时签名，之后可能要重新授权麦克风等权限
# 退出码：0 已安装并启用；1 没有安装，原有版本不变；3 已安装，但要重新登录或手动添加输入源。
set -eu
bundle_id=com.metasequoiaime.inputmethod.MetasequoiaIME
here="$(cd "$(dirname "$0")" && pwd)"
src="$here/msime-macos.app"
fail() { echo "错误：$*" >&2; exit 1; }
bundle_identifier() { /usr/bin/plutil -extract CFBundleIdentifier raw "$1/Contents/Info.plist" 2>/dev/null || true; }

check=0 adhoc=0
for arg in "$@"; do
    case "$arg" in
        --check) check=1 ;;
        --adhoc) adhoc=1 ;;
        -h|--help) sed -n '2,6s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) fail "不认识的参数 $arg" ;;
    esac
done

[ "$(id -u)" != 0 ] || fail "请用平时登录的账户运行，不要加 sudo"
[ "$(uname -s)" = Darwin ] || fail "只能在 macOS 上安装"
# uname -m reports x86_64 when the terminal runs under Rosetta.
[ "$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" = 1 ] || fail "只支持 Apple 芯片的 Mac"
[ "$(bundle_identifier "$src")" = "$bundle_id" ] || fail "$here 里没有水杉输入法，请重新解压整个压缩包"
[ -f "$here/msime-input-source" ] || fail "缺少 msime-input-source，请重新解压整个压缩包"
min_os="$(/usr/bin/plutil -extract LSMinimumSystemVersion raw "$src/Contents/Info.plist")"
os="$(sw_vers -productVersion)"
[ "${os%%.*}" -ge "${min_os%%.*}" ] || fail "需要 macOS $min_os 或更新版本，这台是 $os"
if [ "$adhoc" = 0 ]; then
    /usr/bin/codesign --verify --deep --strict "$src" || fail "应用签名校验失败，文件可能已损坏。请重新下载并核对 SHA-256"
fi

root="$HOME/Library/Input Methods"
dest="$root/msime-macos.app"
[ ! -L "$dest" ] || fail "$dest 是符号链接"
if [ -e "$dest" ] && [ "$(bundle_identifier "$dest")" != "$bundle_id" ]; then fail "$dest 是另一个应用"; fi
# Two copies with one bundle id confuse the system's input source list.
for other in "$root/"*.app "/Library/Input Methods/"*.app; do
    [ "$other" != "$dest" ] || continue
    [ "$(bundle_identifier "$other")" != "$bundle_id" ] || fail "已有另一份水杉输入法：${other}。请先移除它"
done
version="$(/usr/bin/plutil -extract CFBundleShortVersionString raw "$src/Contents/Info.plist")"
if [ "$check" = 1 ]; then
    echo "检查通过：可以把水杉输入法 $version 装到 $dest"
    exit 0
fi

mkdir -p "$root"
stage="$(mktemp -d "$HOME/Library/.msime-install-XXXXXX")"
cleanup() {
    # Put the old version back unless the new one is in place.
    if [ ! -e "$dest" ] && [ -d "$stage/previous" ]; then mv "$stage/previous" "$dest" || return; fi
    rm -rf "$stage"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
/usr/bin/ditto "$src" "$stage/new.app"
/usr/bin/ditto "$here/msime-input-source" "$stage/msime-input-source"
# The quarantine mark would block an app that is not notarized. ditto --noqtn does not remove it.
/usr/bin/xattr -dr com.apple.quarantine "$stage"
case "$(/usr/bin/xattr -r "$stage")" in *com.apple.quarantine*) fail "去不掉隔离标记" ;; esac
chmod 755 "$stage/msime-input-source"
if [ "$adhoc" = 1 ]; then
    /usr/bin/codesign --force --deep --timestamp=none --preserve-metadata=entitlements --sign - "$stage/new.app"
    /usr/bin/codesign --force --timestamp=none --sign - "$stage/msime-input-source"
fi
/usr/bin/codesign --verify --deep --strict "$stage/new.app" || fail "复制后的应用签名校验失败"

if [ -d "$dest" ]; then
    pkill -U "$(id -u)" -f "^$dest/Contents/" 2>/dev/null || true
    mv "$dest" "$stage/previous"
fi
mv "$stage/new.app" "$dest"

ready=1
"$stage/msime-input-source" register "$dest" || ready=0
"$stage/msime-input-source" enable || ready=0
"$stage/msime-input-source" list || ready=0
# Start without taking focus. Adding -j also hides IMK's nonactivating candidate panels.
open -g "$dest" || ready=0
if [ "$ready" = 0 ]; then
    echo "水杉输入法 $version 已装到 ${dest}，但系统还没有完全启用它。"
    echo "请退出登录后重新登录，再到「系统设置 → 键盘 → 文字输入 → 编辑」点「+」，在「简体中文」下添加「水杉」。"
    exit 3
fi
echo "水杉输入法 $version 已安装。点菜单栏的输入法图标，选择「水杉」。菜单里没有时，请退出登录后重新登录。"
