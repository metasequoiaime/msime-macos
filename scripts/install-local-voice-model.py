#!/usr/bin/env python3
"""Download and install an on-device voice model from resources/local-asr-models.json.

usage: scripts/install-local-voice-model.py list
       scripts/install-local-voice-model.py install <model-id> <destination-dir> [--from-cache <dir>]

The destination directory receives the model files plus the manifest msime-model.json
(verbatim copy of the catalog entry), written last so a half-installed directory is
never treated as usable by msime-voice-local.
"""
import argparse
import hashlib
import json
import shutil
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CATALOG = ROOT / "resources" / "local-asr-models.json"
EXTRA_RESOURCES = ROOT / "resources" / "voice-models"


def digest(path: Path) -> str:
    sha = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            sha.update(block)
    return sha.hexdigest()


def fetch(entry: dict, cache: Path) -> Path:
    name = entry.get("name") or Path(entry["url"]).name
    target = cache / name
    cache.mkdir(parents=True, exist_ok=True)
    if target.is_file() and target.stat().st_size == entry["size"] and digest(target) == entry["sha256"]:
        return target
    print(f"fetching {name} ({entry['size'] / 1e6:.1f} MB)", file=sys.stderr)
    with tempfile.NamedTemporaryFile(dir=cache, delete=False) as staged:
        staged_path = Path(staged.name)
        try:
            with urllib.request.urlopen(entry["url"], timeout=300) as response:
                copied = 0
                while block := response.read(1 << 20):
                    copied += len(block)
                    if copied > entry["size"]:
                        raise SystemExit(f"{name}: response larger than catalog size")
                    staged.write(block)
        except BaseException:
            staged_path.unlink(missing_ok=True)
            raise
    if staged_path.stat().st_size != entry["size"] or digest(staged_path) != entry["sha256"]:
        staged_path.unlink(missing_ok=True)
        raise SystemExit(f"{name}: digest/size mismatch")
    staged_path.replace(target)
    return target


def safe_member(name: str) -> bool:
    path = Path(name)
    return not path.is_absolute() and ".." not in path.parts


def install(args: argparse.Namespace) -> int:
    catalog = json.loads(CATALOG.read_text(encoding="utf-8"))
    entry = next((m for m in catalog["models"] if m["id"] == args.model_id), None)
    if entry is None:
        raise SystemExit(f"unknown model id: {args.model_id}")
    cache = Path(args.from_cache) if args.from_cache else Path(tempfile.gettempdir()) / "msime-voice-model-cache"
    archive = entry["archive"]
    downloaded = fetch({**archive, "name": archive.get("name") or Path(archive["url"]).name}, cache)
    destination = Path(args.destination).expanduser()
    destination.parent.mkdir(parents=True, exist_ok=True)
    staging = destination.parent / (destination.name + ".staging")
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    root = archive.get("root")
    with tarfile.open(downloaded, "r:bz2") as bundle:
        for member in bundle.getmembers():
            if hasattr(tarfile, "data_filter"):
                bundle.extract(member, staging, filter="data")
            else:
                if not safe_member(member.name):
                    raise SystemExit(f"unsafe archive member: {member.name}")
                bundle.extract(member, staging)
    source_root = staging / root if root else staging
    if not source_root.is_dir():
        raise SystemExit("archive did not contain the expected root directory")
    if destination.exists():
        shutil.rmtree(destination)
    shutil.move(str(source_root), str(destination))
    if staging.exists():
        shutil.rmtree(staging, ignore_errors=True)
    for extra in entry.get("extra", []):
        target = destination / extra["name"]
        local = EXTRA_RESOURCES / extra.get("resource", extra["name"])
        if local.is_file():
            shutil.copyfile(local, target)
        else:
            fetch(extra, cache)
            shutil.copyfile(cache / (extra.get("name") or Path(extra["url"]).name), target)
        if target.stat().st_size != extra["size"] or digest(target) != extra["sha256"]:
            raise SystemExit(f"{extra['name']}: digest/size mismatch")
    # Keep the manifest as the catalog entry verbatim (the installer writes it last).
    (destination / "msime-model.json").write_text(json.dumps(entry, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"installed {entry['id']} -> {destination}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list")
    install_parser = sub.add_parser("install")
    install_parser.add_argument("model_id")
    install_parser.add_argument("destination")
    install_parser.add_argument("--from-cache")
    args = parser.parse_args()
    if args.command == "list":
        catalog = json.loads(CATALOG.read_text(encoding="utf-8"))
        for model in catalog["models"]:
            print(f"{model['id']}\t{model['title']}\t{model.get('description', '')}")
        return 0
    return install(args)


if __name__ == "__main__":
    raise SystemExit(main())
