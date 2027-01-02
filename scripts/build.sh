#!/bin/sh
# 配置并编译 Release 版的 msime-macos.app（与输入源工具）。
#   scripts/build.sh            产物：$BUILD_DIR/app/msime-macos.app（BUILD_DIR 默认 build-release）
#   MSIME_VERSION=1.2.3 MSIME_VERSION_SUFFIX=-local scripts/build.sh   指定版本号（默认用 CMakeLists.txt 里的开发版本）
#   BUNDLE_DICTIONARIES=1 scripts/build.sh   在构建目录下载和校验出厂词库，随 app 一起分发
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:-$repo/build-release}"
cmake -S "$repo" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DMSIME_VOICE_OVERLAYS=ON \
    -DMSIME_APP_VERSION="${MSIME_VERSION:-}" \
    -DMSIME_PRODUCT_VERSION_OVERRIDE="${MSIME_VERSION:+$MSIME_VERSION${MSIME_VERSION_SUFFIX:-}}" \
    -DBUILD_TESTING="$( [ "${BUILD_TESTS:-0}" = 1 ] && echo ON || echo OFF )"
cmake --build "$build" --target MetasequoiaIME msime-input-source
if [ "${BUILD_TESTS:-0}" = 1 ]; then
    cmake --build "$build"
fi
app="$build/app/msime-macos.app"
resources="$app/Contents/Resources"
if [ "${BUNDLE_DICTIONARIES:-0}" = 1 ]; then
    # This cache is private to the build. Never package the user's data directory.
    factory="$build/factory-dictionaries"
    MSIME_SYMBOL_CACHE="$build/cache/symbol-sources" "$repo/scripts/fetch-dictionaries.sh" "$factory"
    /usr/bin/python3 -I "$repo/scripts/build-wubi.py" "$factory"
    /usr/bin/python3 -I - "$repo/macos/product-lock.json" "$factory" <<'PY'
import hashlib, json, pathlib, sqlite3, sys
assets = json.load(open(sys.argv[1]))['dictionary']['assets']
root = pathlib.Path(sys.argv[2])
# fetch-dictionaries.sh verifies msime.db against the pinned raw release digest before
# clearing the built-in quick phrases, so verify its cleaned table below instead.
for name, digest in assets.items():
    if name in ('SHA256SUMS.txt', 'msime.db', 'others.db'):
        continue
    if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
        raise SystemExit(f'Invalid factory dictionary asset {name}')
with sqlite3.connect(root / 'msime.db') as db:
    if db.execute('SELECT 1 FROM quick_parases LIMIT 1').fetchone():
        raise SystemExit('Invalid factory dictionary asset msime.db: built-in quick phrases remain')
with sqlite3.connect(root / 'others.db') as db:
    if db.execute('SELECT COUNT(*) FROM symbol_catalog').fetchone()[0] <= 0:
        raise SystemExit('Invalid factory dictionary asset others.db: symbol_catalog is empty')
    if db.execute('SELECT COUNT(*) FROM symbol_code').fetchone()[0] <= 0:
        raise SystemExit('Invalid factory dictionary asset others.db: symbol_code is empty')
PY
    mkdir -p "$resources/dictionaries"
    # 五笔、英文只带空表，日语、注音不带：用户在设置里按需下载。factory 里的完整词库给测试和词库包用。
    rm -rf "$resources/dictionaries"/*
    /usr/bin/python3 -I "$repo/scripts/build-dictionary-packs.py" slim "$factory" "$resources/dictionaries"
    for file in others.db dictionary-manifest.json; do
        cp "$factory/$file" "$resources/dictionaries/"
    done
    cp "$factory/mozc_dictionary_oss_README.txt" "$factory/msime-libchewing_data_LICENSE.txt" "$resources/"
else
    rm -rf "$resources/dictionaries"
fi
cp "$repo/LICENSE" "$repo/THIRD_PARTY_NOTICES.txt" "$resources/"
# Seal resources after staging dictionaries. Sign nested code first.
identity="${SIGN_IDENTITY:--}"
codesign --force --timestamp=none --sign "$identity" "$app/Contents/Helpers/水杉输入法.app"
codesign --force --timestamp=none --sign "$identity" "$app"
codesign --verify --deep --strict "$app"
echo "built: $app"
