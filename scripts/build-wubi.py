"""Extract the two extra Wubi tables without modifying the pinned base dictionary."""
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

URL = 'https://github.com/metasequoiaime/msime-dictionary/releases/download/dict-v2.1.19/msime-wubi.db'
SHA256 = '4e2cbf9143c67a9c19f700770a659decebdec8408072f0ffed368fe65077a3f6'


def valid(path):
    if not path.is_file():
        return False
    with path.open('rb') as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest() == SHA256


def build(root):
    source = root / 'msime-wubi.db'
    with tempfile.TemporaryDirectory(dir=root) as temp:
        if not valid(source):
            download = Path(temp) / source.name
            subprocess.run(['curl', '-fsSL', '--retry', '3', '-o', str(download), URL], check=True)
            if not valid(download):
                raise ValueError('Invalid Wubi dictionary checksum')
            download.replace(source)
        seed = Path(temp) / 'wubi-extra.db'
        db = sqlite3.connect(seed)
        try:
            db.execute('ATTACH DATABASE ? AS factory', (str(source),))
            for table in ('wubi98', 'wubixsj'):
                db.execute(f'CREATE TABLE {table} AS SELECT key,value,weight FROM factory.{table} ORDER BY key,value')
        finally:
            db.close()
        seed.replace(root / seed.name)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
