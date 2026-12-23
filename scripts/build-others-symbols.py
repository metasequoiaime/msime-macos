#!/usr/bin/env python3
"""把 others.db 的符号表（symbol_catalog 与 symbol_code）更新为 msime-dictionary 源数据构建的结果。

release 词库里的 others.db 只有 emoji、颜文字和旧版 symbol_catalog，没有 S 模式与符号混输读取的
symbol_code。这里保留原有的 emoji / kaomoji / emoji_pinyin 表，只重建两张符号表：

    symbol_catalog  表情/符号面板的符号目录（小标题、父标签、搜索关键词）
    symbol_code     Shift+S 符号模式与普通拼音符号混输的编码表

符号源文件固定为 macos/symbol-sources.lock.json 里记录的 msime-dictionary 提交与摘要；没有本地
msime-dictionary 检出时自动下载到缓存目录。源数据只需要 stdlib，不依赖 pypinyin。

用法：
    python3 scripts/build-others-symbols.py others.db [--dictionary ../msime-dictionary] [--cache DIR]
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import sqlite3
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

from dictionary_build import others_db, symbols_db, textutil  # noqa: E402

LOCK_PATH = ROOT / "macos" / "symbol-sources.lock.json"
HEADING_PINYIN_PATH = Path(__file__).resolve().parent / "dictionary_build" / "symbol_heading_pinyin.json"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


class HeadingPinyin:
    """symbols_db.catalog_rows 只需要给固定的小标题/父标签求全拼与首字母，不需要 pypinyin。"""

    def __init__(self):
        self._map = json.loads(HEADING_PINYIN_PATH.read_text(encoding="utf-8"))

    def full_and_initials(self, text: str) -> tuple[str, str]:
        pair = self._map.get(text)
        if pair is None:
            raise KeyError(f"symbol_heading_pinyin.json 缺少小标题读音：{text}")
        return pair[0], pair[1]


def matches_lock(path: Path, entry: dict) -> bool:
    return path.is_file() and path.stat().st_size == entry["size"] and sha256(path) == entry["sha256"]


def local_source_root(explicit: Path | None) -> Path | None:
    candidates = []
    if explicit is not None:
        candidates.append(explicit)
    if os.environ.get("MSIME_DICTIONARY"):
        candidates.append(Path(os.environ["MSIME_DICTIONARY"]))
    candidates.append(ROOT.parent / "msime-dictionary")
    for candidate in candidates:
        if (candidate / "sources" / "symbols").is_dir():
            return candidate
    return None


def download_file(url: str, target: Path, entry: dict) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + ".part")
    last_error: Exception | None = None
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=30) as response, partial.open("wb") as stream:
                while True:
                    chunk = response.read(1 << 20)
                    if not chunk:
                        break
                    stream.write(chunk)
            if not matches_lock(partial, entry):
                raise ValueError(f"{target.name} 的大小或 SHA-256 与 symbol-sources.lock.json 不符")
            partial.replace(target)
            return
        except Exception as error:  # noqa: BLE001 - retry network/read failures
            last_error = error
            partial.unlink(missing_ok=True)
    raise last_error if last_error is not None else RuntimeError(f"failed to download {url}")


def resolve_symbol_sources(dictionary: Path | None, cache: Path | None) -> dict[str, Path]:
    lock = json.loads(LOCK_PATH.read_text(encoding="utf-8"))
    repository = lock["repository"]
    commit = lock["commit"]
    files = lock["files"]
    local = local_source_root(dictionary)
    paths: dict[str, Path] = {}
    missing = []
    if local is not None:
        for relative, entry in files.items():
            path = local / relative
            if matches_lock(path, entry):
                paths[relative] = path
            else:
                missing.append(relative)
    else:
        missing = list(files)

    if missing:
        if cache is None and os.environ.get("MSIME_SYMBOL_CACHE"):
            cache = Path(os.environ["MSIME_SYMBOL_CACHE"])
        if cache is None:
            cache = Path.home() / "Library" / "Caches" / "msime-macos" / "symbol-sources" / commit
        for relative in missing:
            entry = files[relative]
            target = cache / relative
            if not matches_lock(target, entry):
                url = f"https://raw.githubusercontent.com/{repository}/{commit}/{relative}"
                print(f"下载符号源 {relative} ...")
                download_file(url, target, entry)
            paths[relative] = target
    return paths


def build_symbols(database_path: Path, source_paths: dict[str, Path]) -> tuple[int, int, int]:
    if not database_path.is_file():
        raise ValueError(f"缺少基础词库：{database_path}")
    groups = symbols_db.parse_wanxiang(textutil.read(source_paths[symbols_db.WANXIANG]))
    codex = symbols_db.parse_codex(textutil.read(source_paths[symbols_db.CODEX]))
    excluded = symbols_db.parse_unrenderable(textutil.read(source_paths[symbols_db.UNRENDERABLE]))
    readings = symbols_db.parse_readings(textutil.read(source_paths[symbols_db.READINGS]))
    catalog = symbols_db.catalog_rows(HeadingPinyin(), groups, codex, excluded)
    codes = symbols_db.code_rows(groups, readings, codex, excluded)
    if not catalog or not codes:
        raise ValueError("符号源构建结果为空")

    connection = sqlite3.connect(database_path)
    try:
        tables = {row[0] for row in connection.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        for table in ("emoji", "kaomoji"):
            if table not in tables:
                raise ValueError(f"{database_path} 缺少 {table} 表，不是 others.db")
        symbols_db.build(connection, catalog, codes)
    finally:
        connection.close()
    textutil.freeze(database_path)

    connection = sqlite3.connect(database_path)
    try:
        textutil.integrity_check(connection)
        symbol_catalog_count = connection.execute("SELECT COUNT(*) FROM symbol_catalog").fetchone()[0]
        symbol_code_count = connection.execute("SELECT COUNT(*) FROM symbol_code").fetchone()[0]
        mixed_count = connection.execute("SELECT COUNT(*) FROM symbol_code WHERE mixed=1").fetchone()[0]
    finally:
        connection.close()
    if symbol_catalog_count != len(catalog) or symbol_code_count != len(codes):
        raise ValueError("写入后的符号表行数不符")
    return symbol_catalog_count, symbol_code_count, mixed_count


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("others_db", type=Path, help="要更新的 others.db 路径")
    parser.add_argument("--dictionary", type=Path, default=None,
                        help="msime-dictionary checkout（默认看 MSIME_DICTIONARY 或同级的 msime-dictionary）")
    parser.add_argument("--cache", type=Path, default=None, help="锁定版本符号源文件的缓存目录")
    args = parser.parse_args()
    try:
        sources = resolve_symbol_sources(args.dictionary, args.cache)
        catalog_count, code_count, mixed_count = build_symbols(args.others_db, sources)
    except (OSError, ValueError, KeyError, sqlite3.Error) as error:
        print(f"错误：{error}", file=sys.stderr)
        return 1
    print(f"符号表已更新：{args.others_db}（{catalog_count} 个面板符号，{code_count} 条编码，{mixed_count} 条可混输）")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
