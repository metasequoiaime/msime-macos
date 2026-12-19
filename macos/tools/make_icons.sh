#!/bin/sh
set -eu
png="$1"
res="$2"
tmp="$3"
sips -z 512 512 -s format icns "$png" --out "$res/msime.icns" >/dev/null
xcrun clang++ -std=c++17 -fobjc-arc -framework AppKit -framework ImageIO -framework CoreGraphics "$(dirname "$0")/menu_icons.mm" -o "$tmp/menu_icons"
"$tmp/menu_icons" "$res" "$png"
