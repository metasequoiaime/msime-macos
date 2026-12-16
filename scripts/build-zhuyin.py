#!/usr/bin/env python3
"""Build the optional Traditional Chinese dictionary from pinned, verified source files."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from dictionary_build import zhuyin_db as db

REVISION = '864af0c905534cedc4643e21c9f7f69c085d0499'
LIBCHEWING = 'c44e81aef24b06f1509f19e1be54c99812d0c43f'
DIGESTS = {
    db.PHRASES: 'c889a1ac3ae1901b3f8f62748bc41b958f010bf995f7f88dbaf9e3494f341428',
    db.CHARACTERS: 'da55b8e599c1389bc486453554f3410cf9c621d0ffff0ce38855698d26b3892a',
    db.SUPPLEMENT: '6f299a0bb4e5e1d80e6597ffb4ceb01b8ede19fe337126c743afdaa5ebe54ac0',
    db.OCCURRENCES: 'dcd11597090b2bef88fb385bdd567e235ccd916728c84b8d0d3f8069ccfc7b8d',
}


def read_source(name, checkout):
    if checkout:
        data = (checkout / name).read_bytes()
    else:
        url = f'https://raw.githubusercontent.com/metasequoiaime/msime-dictionary/{REVISION}/{name}'
        data = subprocess.check_output(['curl', '-fsSL', '--retry', '3', url])
    if hashlib.sha256(data).hexdigest() != DIGESTS[name]:
        raise ValueError(f'Unexpected SHA-256 for {name}')
    return data.decode('utf-8-sig')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('target', type=Path)
    parser.add_argument('--source', type=Path, help='Local msime-dictionary checkout')
    args = parser.parse_args()
    args.target.mkdir(parents=True, exist_ok=True)
    destination = args.target / db.DATABASE_NAME
    if destination.exists() and os.getenv('FORCE') != '1':
        counts = db.verify(destination)
        if not (args.target / db.LICENSE_NAME).exists():
            shutil.copyfile(db.LICENSE_SOURCE, args.target / db.LICENSE_NAME)
        print('kept', destination, counts)
        return
    rows = []
    for name in (db.PHRASES, db.CHARACTERS, db.SUPPLEMENT):
        rows.extend(db.parse_rows(read_source(name, args.source), name))
    occurrences = db.parse_occurrences(read_source(db.OCCURRENCES, args.source))
    with tempfile.TemporaryDirectory(dir=args.target) as folder:
        staged = Path(folder) / db.DATABASE_NAME
        db.write(db.build_dictionary(rows, occurrences), staged, LIBCHEWING)
        counts = db.verify(staged)
        shutil.copyfile(db.LICENSE_SOURCE, args.target / db.LICENSE_NAME)
        staged.replace(destination)
        print('built', destination, counts)


if __name__ == '__main__':
    main()
