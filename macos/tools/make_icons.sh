#!/bin/sh
# 由 PNG 生成 app 图标（.icns）与输入法菜单图标（16 + 32@2x 两页的 .tiff）。用法：make_icons.sh <png> <Resources目录> <临时目录>
set -eu
png="$1"; res="$2"; tmp="$3"
mkdir -p "$tmp" "$res"
sips -z 512 512 -s format icns "$png" --out "$res/MetasequoiaIME.icns" >/dev/null
sips -z 16 16 -s format tiff "$png" --out "$tmp/menu.tiff" >/dev/null
sips -z 32 32 -s format tiff "$png" --out "$tmp/menu@2x.tiff" >/dev/null
tiffutil -cathidpicheck "$tmp/menu.tiff" "$tmp/menu@2x.tiff" -out "$res/MetasequoiaIMEMenuIcon.tiff" >/dev/null 2>&1
