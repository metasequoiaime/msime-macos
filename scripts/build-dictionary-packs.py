#!/usr/bin/env python3
"""把出厂词库拆成「随安装包的底库」和「设置里按需下载的词库包」。

  scripts/build-dictionary-packs.py slim  <出厂词库目录> <输出目录>   打包时用：五笔、英文只留空表
  scripts/build-dictionary-packs.py packs <出厂词库目录> <输出目录>   发布词库包时用：生成四个 .gz
  scripts/build-dictionary-packs.py full  <出厂词库目录> <数据目录>   测试时用：相当于四个词库包都装好

出厂词库目录由 fetch-dictionaries.sh 和 build-wubi.py 准备（见 build.sh）。packs 会从 msime-seed-dicts 的固定
提交下载中译英释义并进英文词库。打印的大小和 SHA-256 要写进 server/src/settings/dictionary_packs.cpp，文件上传到
其中 kReleaseTag 指的 release；已经发布的文件不要替换，内容变了就换新标签。
"""
import gzip
import hashlib
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile

SEED_COMMIT = 'c8fbcc844cd2ad486ad8726edd6f5156bb9eb74e'
SEED_FILES = {
    'sources/cn-en/machine-translations.txt': '3789f5325ca4a0165b314775f86bfeedb29e211c461d7a930abb12e13c0c65c6',
    'custom/translations.txt': 'd5054822fb34a809aabf7a9f213fcd691f18a853a4010f67be42b2c7d1f5bd08',
}
WUBI_TABLES = ('wubi86', 'wubi98', 'wubixsj')


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        while block := stream.read(1 << 20):
            value.update(block)
    return value.hexdigest()


def connect(path):
    return sqlite3.connect(path, isolation_level=None)


def create_wubi_table(db, name):
    # 与 app_data.cpp 的 EnsureWubiTables 相同。
    db.execute(f'CREATE TABLE IF NOT EXISTS {name}(key TEXT NOT NULL,value TEXT NOT NULL,'
               'weight INTEGER NOT NULL DEFAULT 0,UNIQUE(key,value))')
    db.execute(f'CREATE INDEX IF NOT EXISTS idx_{name}_key_weight ON {name}(key,weight DESC)')


def build_slim(factory, output):
    with tempfile.TemporaryDirectory(dir=output) as folder:
        staged = Path(folder)
        shutil.copyfile(factory / 'msime.db', staged / 'msime.db')
        shutil.copyfile(factory / 'english.db', staged / 'english.db')
        db = connect(staged / 'msime.db')
        for name in WUBI_TABLES:
            create_wubi_table(db, name)
            db.execute(f'DELETE FROM {name}')
        db.execute('VACUUM')
        db.close()
        db = connect(staged / 'english.db')
        for name in ('english_words', 'en_zh_glosses', 'zh_en_glosses'):
            db.execute(f'DELETE FROM {name}')
        db.execute('VACUUM')
        db.close()
        for name in ('msime.db', 'english.db'):
            (staged / name).replace(output / name)


def build_full(factory, output):
    for name in ('msime.db', 'english.db', 'dict_japanese.dat', 'msime-zhuyin.db'):
        shutil.copyfile(factory / name, output / name)
    db = connect(output / 'msime.db')
    db.execute('ATTACH ? AS extra', (str(factory / 'wubi-extra.db'),))
    for name in ('wubi98', 'wubixsj'):
        create_wubi_table(db, name)
        db.execute(f'INSERT INTO {name} SELECT key,value,weight FROM extra.{name}')
    db.close()


def seed_translations(cache):
    """后面的文件覆盖前面的；源词含非 ASCII 字符为中译英，否则为英译中。"""
    chinese, english = {}, {}
    for name, expected in SEED_FILES.items():
        path = cache / f'{SEED_COMMIT[:12]}-{Path(name).name}'
        if not path.is_file() or digest(path) != expected:
            url = f'https://raw.githubusercontent.com/metasequoiaime/msime-seed-dicts/{SEED_COMMIT}/{name}'
            subprocess.run(['curl', '-fsSL', '--retry', '3', '-o', str(path), url], check=True)
            if digest(path) != expected:
                raise SystemExit(f'{name} 的 SHA-256 不符：{digest(path)}')
        for line in path.read_text(encoding='utf-8-sig').splitlines():
            source, tab, gloss = (part.strip() for part in line.partition('\t'))
            if not source or source.startswith('#') or not gloss:
                continue
            (english if source.isascii() else chinese)[source] = gloss
    return chinese, english


def build_packs(factory, output):
    with tempfile.TemporaryDirectory(dir=output) as folder:
        staged = Path(folder)
        wubi = staged / 'msime-dict-wubi.db'
        db = connect(wubi)
        db.execute('ATTACH ? AS base', (str(factory / 'msime.db'),))
        db.execute('ATTACH ? AS extra', (str(factory / 'wubi-extra.db'),))
        db.execute('BEGIN')
        for name in WUBI_TABLES:
            source = 'base' if name == 'wubi86' else 'extra'
            db.execute(f'CREATE TABLE {name}(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL)')
            db.execute(f'INSERT INTO {name} SELECT key,value,weight FROM {source}.{name} ORDER BY key,value')
        db.execute('COMMIT')
        db.close()

        english = staged / 'msime-dict-english.db'
        shutil.copyfile(factory / 'english.db', english)
        chinese_glosses, english_glosses = seed_translations(output)
        db = connect(english)
        db.execute('BEGIN')
        db.executemany('INSERT OR REPLACE INTO zh_en_glosses VALUES(?,?)', chinese_glosses.items())
        db.executemany('INSERT OR REPLACE INTO en_zh_glosses VALUES(?,?)', english_glosses.items())
        db.execute('COMMIT')
        db.execute('VACUUM')
        db.close()

        shutil.copyfile(factory / 'dict_japanese.dat', staged / 'msime-dict-japanese.dat')
        shutil.copyfile(factory / 'msime-zhuyin.db', staged / 'msime-dict-zhuyin.db')

        for path in sorted(staged.glob('msime-dict-*')):
            packed = staged / (path.name + '.gz')
            with path.open('rb') as source, packed.open('wb') as raw, \
                    gzip.GzipFile(filename='', mode='wb', compresslevel=9, fileobj=raw, mtime=0) as target:
                shutil.copyfileobj(source, target, 1 << 20)
            print(f'{packed.name}: 下载 {packed.stat().st_size}，解压 {path.stat().st_size}，解压后 SHA-256 {digest(path)}')
            packed.replace(output / packed.name)


COMMANDS = {'slim': build_slim, 'packs': build_packs, 'full': build_full}

if __name__ == '__main__':
    if len(sys.argv) != 4 or sys.argv[1] not in COMMANDS:
        raise SystemExit(__doc__)
    output = Path(sys.argv[3])
    output.mkdir(parents=True, exist_ok=True)
    COMMANDS[sys.argv[1]](Path(sys.argv[2]), output)
