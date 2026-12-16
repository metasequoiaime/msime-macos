#!/bin/sh
# 安装到 ~/Library/Input Methods/MetasequoiaIME.app，结束旧进程，签名，注册并启用输入源。
#   scripts/install.sh [app路径]     默认 $BUILD_DIR/app/MetasequoiaIME.app（BUILD_DIR 默认 build-release）
#   SIGN_IDENTITY="Apple Development: ..."   代码签名身份；默认取钥匙串里第一个 Apple Development 身份
#
# 注意（参考仓库的经验）：ad-hoc 签名的输入法 bundle 系统不登记；新的 bundle id 第一次安装后有时要
# 注销再登录才会出现在「系统设置 → 键盘 → 输入法」里。
# 只动 com.metasequoiaime.inputmethod.MetasequoiaIME；同目录下别的输入法（例如 app.msime.macos 的「水杉输入法」）不碰。
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:-$repo/build-release}"
src="${1:-$build/app/MetasequoiaIME.app}"
tool="$(dirname "$src")/msime-input-source"
dest_dir="$HOME/Library/Input Methods"
dest="$dest_dir/MetasequoiaIME.app"
bundle_id="com.metasequoiaime.inputmethod.MetasequoiaIME"

[ -d "$src" ] || { echo "no app at $src (run scripts/build.sh first)" >&2; exit 1; }

identity="${SIGN_IDENTITY:-$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(Apple Development:[^"]*\)".*/\1/p' | head -1)}"

# 结束旧进程：只认这个 bundle 里的可执行文件。
pkill -f "$dest/Contents/MacOS/MetasequoiaIME" 2>/dev/null || true
sleep 0.5

mkdir -p "$dest_dir"
rm -rf "$dest"
ditto "$src" "$dest"
if [ -n "$identity" ]; then
    codesign --force --deep --timestamp=none --sign "$identity" "$dest"
    echo "signed with: $identity"
else
    echo "warning: no Apple Development signing identity found; ad-hoc signing (the system may refuse to register it)" >&2
    codesign --force --deep --sign - "$dest"
fi

if [ -x "$tool" ]; then
    "$tool" register "$dest" || true
    "$tool" enable || true
    "$tool" list || true
else
    echo "warning: $tool not found; register the input source manually" >&2
fi

cat <<MSG

Installed $dest
  1. 系统设置 → 键盘 → 输入法 → 编辑… → +，在「简体中文」下添加「水杉输入法」（若列表里还没有，注销再登录一次）。
  2. 在菜单栏输入法菜单里选中它，到任意文本框试打 nihao + 空格。
  3. 词库缺失时日志里会写明（~/Library/Logs/MetasequoiaIME/），运行 scripts/fetch-dictionaries.sh 补齐。
MSG
