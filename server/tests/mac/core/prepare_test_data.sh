#!/bin/sh
# 准备 server-core 测试用的数据根目录（对应参考实现 scripts/ci/test-server.ps1 往数据目录放的四样东西）：
#   SQLite 词库用在线备份保留已提交的 WAL 数据，dict_japanese.dat 用 APFS 克隆。
#   helpcodes/ —— 本机数据目录里的那一份（缺失时取 engine/helpcode/helpcodes），
#   server/assets/tables/* 与 server/assets/config/config.toml。
# 只读用户的真实数据目录，从不写它。用法：prepare_test_data.sh <输出目录> <仓库根>
set -eu
out="$1"
repo="$2"
src="${MSIME_TEST_DICT_SOURCE:-${METASEQUOIA_IME_DATA_DIR:-$HOME/Library/Application Support/metasequoiaime}}"
others="${MSIME_TEST_OTHERS_DB:-$src/others.db}"
[ "$src" != "$out" ] || { echo 'test output must differ from dictionary source' >&2; exit 1; }
# 每次 ctest 都重建，测试之间不互相污染。
rm -rf "$out"
# 两组 fixture 会并行运行，只有 server-core 用测试钥匙串。
if [ "$(basename "$out")" = metasequoiaime ]; then
    rm -f "$(dirname "$out")/server_core_tests.keychain-db" "$(dirname "$out")/server_core_platform.keychain-db"
fi
mkdir -p "$out"
copy() {
    if [ -f "$1" ]; then cp -c "$1" "$2" 2>/dev/null || cp "$1" "$2"; fi
}
copy "$src/dict_japanese.dat" "$out/dict_japanese.dat"
copy "$src/msime-zhuyin.db" "$out/msime-zhuyin.db"
/usr/bin/python3 -I - "$src" "$out" "$others" <<'PY'
import pathlib, sqlite3, sys
src, out, others = map(pathlib.Path, sys.argv[1:])
for source, name in [(src / 'msime.db', 'msime.db'), (src / 'english.db', 'english.db'), (others, 'others.db')]:
    if not source.is_file():
        continue
    # A detached WAL database without its sidecars may fail on a read-only open.
    uri = source.resolve().as_uri() + '?mode=ro'
    if not pathlib.Path(str(source) + '-wal').exists():
        uri += '&immutable=1'
    with sqlite3.connect(uri, uri=True) as reader, sqlite3.connect(out / name) as writer:
        reader.backup(writer)
        writer.execute('PRAGMA journal_mode=DELETE').fetchone()
PY
if [ ! -d "$out/helpcodes" ]; then
    if [ -d "$src/helpcodes" ]; then cp -R "$src/helpcodes" "$out/helpcodes";
    elif [ -d "$repo/engine/helpcode/helpcodes" ]; then cp -R "$repo/engine/helpcode/helpcodes" "$out/helpcodes"; fi
fi
for f in "$repo"/server/assets/tables/*; do copy "$f" "$out/$(basename "$f")"; done
copy "$repo/server/assets/config/config.toml" "$out/config.toml"
