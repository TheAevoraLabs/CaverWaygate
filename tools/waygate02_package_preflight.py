#!/usr/bin/env python3
"""Read-only validation of the local, frozen Waygate qualification package set."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import re
import zipfile


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(directory, expected):
    manifest = directory / "SHA256SUMS"
    raw = manifest.read_bytes()
    if hashlib.sha256(raw).hexdigest() != expected:
        raise ValueError("SHA256SUMS digest does not match the final-ready handoff")
    listed = {}
    for line in raw.decode("utf-8").splitlines():
        match = re.fullmatch(r"([a-fA-F0-9]{64}) [ *]([^/\\\\]+)", line)
        if not match:
            raise ValueError("Unsupported SHA256SUMS entry")
        checksum, name = match.groups()
        if name in (".", "..", "SHA256SUMS") or name in listed:
            raise ValueError("Duplicate or invalid manifest entry")
        listed[name] = checksum.lower()
    packages = {f.name for f in directory.iterdir() if f.suffix.lower() == ".zip"}
    if not packages or packages != {name for name in listed if name.lower().endswith(".zip")}:
        raise ValueError("ZIP file set differs from manifest")
    for name, checksum in sorted(listed.items()):
        artifact = directory / name
        if artifact.is_symlink() or not artifact.is_file() or digest(artifact) != checksum:
            raise ValueError(f"Missing, linked, or changed artifact: {name}")
        if name not in packages:
            continue
        with zipfile.ZipFile(artifact) as package:
            keys = set()
            for info in package.infolist():
                path = PurePosixPath(info.filename)
                key = path.as_posix().casefold()
                if (path.is_absolute() or ".." in path.parts or ":" in info.filename
                        or "\\\\" in info.filename or key in keys
                        or (info.external_attr >> 16) & 0o170000 == 0o120000):
                    raise ValueError(f"Unexpected path or entry in {name}")
                keys.add(key)
            if package.testzip() is not None or not keys:
                raise ValueError(f"Empty or corrupt ZIP: {name}")
        print(f"PASS {checksum} {name}")
    if manifest.read_bytes() != raw:
        raise ValueError("SHA256SUMS changed during validation")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("package_directory", type=Path)
    args.add_argument("manifest_sha256")
    parsed = args.parse_args()
    verify(parsed.package_directory, parsed.manifest_sha256.lower())
