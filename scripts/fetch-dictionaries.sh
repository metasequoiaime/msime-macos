#!/bin/sh
# 下载四个发布词库并校验 SHA-256，另从固定版本的源数据构建注音词库。
# 版本锁定在 macos/product-lock.json（照搬参考实现的 product-lock.json：metasequoiaime/MSIME-Engine 的 dict-v1.0.0）。
#
#   scripts/fetch-dictionaries.sh [目标目录]
#
# 目标目录默认是 $METASEQUOIA_IME_DATA_DIR，否则 ~/Library/Application Support/metasequoiaime。
# 已存在且摘要匹配的文件跳过；摘要不符的文件不会覆盖已有文件（先下载到临时目录，校验通过才移动）。
# msime.db 校验原始发布包后清空 quick_parases，出厂不带内置快捷短语（与 Windows 本地构建一致）。
# FORCE=1 时即使已有同名文件也替换（会覆盖用户的 msime.db 学习结果，慎用）。
set -eu
repo="$(cd "$(dirname "$0")/.." && pwd)"
lock="$repo/macos/product-lock.json"
target="${1:-${METASEQUOIA_IME_DATA_DIR:-$HOME/Library/Application Support/metasequoiaime}}"

read_lock() {
    /usr/bin/python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1]))["dictionary"]; print(d[sys.argv[2]])' "$lock" "$1"
}
digest_of() {
    /usr/bin/python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["dictionary"]["assets"][sys.argv[2]])' "$lock" "$1"
}

repository="$(read_lock repository)"
tag="$(read_lock tag)"
base="https://github.com/$repository/releases/download/$tag"
mkdir -p "$target"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

clean_quick_phrases() {
    /usr/bin/sqlite3 "$1" 'DELETE FROM quick_parases;'
}
quick_phrases_empty() {
    [ "$(/usr/bin/sqlite3 "$1" 'SELECT COUNT(*) FROM quick_parases;' 2>/dev/null || printf x)" = 0 ]
}
symbol_tables_ready() {
    code="$(/usr/bin/sqlite3 "$1" 'SELECT COUNT(*) FROM symbol_code;' 2>/dev/null || printf x)"
    catalog="$(/usr/bin/sqlite3 "$1" 'SELECT COUNT(*) FROM symbol_catalog;' 2>/dev/null || printf x)"
    [ "$code" != x ] && [ "$catalog" != x ] && [ "${code:-0}" -gt 0 ] && [ "${catalog:-0}" -gt 0 ]
}
build_symbol_tables() {
    if [ -n "${MSIME_SYMBOL_CACHE:-}" ]; then
        /usr/bin/python3 -I "$repo/scripts/build-others-symbols.py" "$1" --cache "$MSIME_SYMBOL_CACHE"
    else
        /usr/bin/python3 -I "$repo/scripts/build-others-symbols.py" "$1"
    fi
}

status=0
for name in msime.db english.db others.db dict_japanese.dat dictionary-manifest.json mozc_dictionary_oss_README.txt; do
    want="$(digest_of "$name")"
    if [ -f "$target/$name" ] && [ "${FORCE:-0}" != 1 ]; then
        if [ "$name" = others.db ] && symbol_tables_ready "$target/$name"; then
            echo "ok       $name (already present, symbol tables ready)"
            continue
        fi
        have="$(shasum -a 256 "$target/$name" | cut -d' ' -f1)"
        if [ "$have" = "$want" ]; then
            if [ "$name" = msime.db ]; then
                if clean_quick_phrases "$target/$name"; then
                    echo "ok       $name (already present, built-in quick phrases removed)"
                else
                    echo "error    $name: could not remove built-in quick phrases" >&2
                    status=1
                fi
            elif [ "$name" = others.db ]; then
                if build_symbol_tables "$target/$name"; then
                    echo "ok       $name (already present, symbol tables built)"
                else
                    echo "error    $name: could not build symbol tables" >&2
                    status=1
                fi
            else
                echo "ok       $name (already present, digest matches)"
            fi
        elif [ "$name" = msime.db ] && quick_phrases_empty "$target/$name"; then
            echo "ok       $name (already present, built-in quick phrases removed)"
        else
            echo "kept     $name (present but differs from $tag: user dictionary data is never overwritten; FORCE=1 to replace)"
        fi
        continue
    fi
    echo "download $name ($base/$name)"
    if ! curl -fL --retry 3 -o "$tmp/$name" "$base/$name"; then
        echo "error    $name: download failed" >&2
        status=1
        continue
    fi
    have="$(shasum -a 256 "$tmp/$name" | cut -d' ' -f1)"
    if [ "$have" != "$want" ]; then
        echo "error    $name: SHA-256 mismatch (got $have, want $want)" >&2
        status=1
        continue
    fi
    if [ "$name" = msime.db ]; then
        # Match the locally built dictionary: ship the schema but no built-in quick phrases.
        if ! clean_quick_phrases "$tmp/$name"; then
            echo "error    $name: could not remove built-in quick phrases" >&2
            status=1
            continue
        fi
    fi
    if [ "$name" = others.db ] && ! build_symbol_tables "$tmp/$name"; then
        echo "error    $name: could not build symbol tables" >&2
        status=1
        continue
    fi
    mv -f "$tmp/$name" "$target/$name"
    echo "ok       $name"
done
/usr/bin/python3 -B "$repo/scripts/build-zhuyin.py" "$target" || status=1
exit $status
