"""Acquire one published stable SDK and record the asset digest for offline tests."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
from urllib.request import urlopen


REPOSITORY = "LuganoPlanB/libffssw"


def acquire(directory, arch):
    with urlopen(f"https://api.github.com/repos/{REPOSITORY}/releases/latest", timeout=30) as response:
        release = json.load(response)
    tag = release["tag_name"]
    if not re.fullmatch(r"v\d+\.\d+\.\d+", tag) or release["draft"] or release["prerelease"]:
        raise ValueError(f"Unexpected stable release tag: {tag}")
    asset_name = f"libffssw-{tag[1:]}-windows-{arch}.zip"
    assets = [asset for asset in release["assets"] if asset["name"] == asset_name]
    if len(assets) != 1 or not re.fullmatch(r"sha256:[0-9a-f]{64}", assets[0].get("digest") or ""):
        raise ValueError(f"Missing SDK or SHA-256 digest for {asset_name}")
    digest = assets[0]["digest"][7:]
    directory.mkdir(parents=True, exist_ok=True)
    archive = directory / asset_name
    partial = archive.with_suffix(".partial")
    if not archive.is_file() or hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        url = f"https://github.com/{REPOSITORY}/releases/download/{tag}/{asset_name}"
        try:
            with urlopen(url, timeout=30) as response, partial.open("wb") as target:
                shutil.copyfileobj(response, target)
            if hashlib.sha256(partial.read_bytes()).hexdigest() != digest:
                raise ValueError(f"Checksum mismatch for {asset_name}")
            partial.replace(archive)
        finally:
            partial.unlink(missing_ok=True)
    receipt = directory / f"{arch}.json"
    receipt.write_text(json.dumps({"tag": tag, "sha256": digest}) + "\n", encoding="utf-8")
    print(f"Acquired {asset_name} (SHA-256 {digest})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("x64", "arm64"), required=True)
    parser.add_argument("--directory", type=Path, default=Path("out/github/latest"))
    args = parser.parse_args()
    try:
        acquire(args.directory, args.arch)
    except (OSError, ValueError, KeyError) as error:
        sys.exit(f"Stable SDK acquisition failed: {error}")
