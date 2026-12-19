#!/usr/bin/env python3
"""Copy only game resources and music into an owned, empty diagnostic directory."""
import argparse
import io
from pathlib import Path, PurePosixPath
import shutil
import zipfile

MAX_FILE = 64 << 20
MAX_TOTAL = 512 << 20


def stage(apk: zipfile.ZipFile, target: Path) -> tuple[int, int]:
    resources = tracks = total = 0
    for member in apk.infolist():
        if member.is_dir():
            continue
        src = member.filename
        if src.startswith("assets/resources/"):
            rel = src.removeprefix("assets/")
            resources += 1
        elif src.startswith("res/raw/music_") and src.endswith(".mp3"):
            rel = "music/" + src.removeprefix("res/raw/")
            if rel.count("/") != 1:
                raise ValueError("Nested music entry")
            tracks += 1
        else:
            continue
        parts = rel.split("/")
        if (len(rel) > 512 or any(p in {"", ".", ".."} for p in parts)
                or any(not c.isprintable() or c in "\\:\x00" for c in rel)
                or (member.external_attr >> 16) & 0o170000 == 0o120000):
            raise ValueError("Invalid asset path or link")
        total += member.file_size
        if member.file_size > MAX_FILE or total > MAX_TOTAL or resources + tracks > 20_000:
            raise ValueError("Too many asset bytes or entries")
        dest = target / PurePosixPath(rel)
        dest.parent.mkdir(parents=True, exist_ok=True)
        with apk.open(member) as source, dest.open("xb") as output:
            shutil.copyfileobj(source, output, 1 << 20)
    if not (target / "resources/menu.scene").is_file():
        raise ValueError("No menu.scene in base package")
    return resources, tracks


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("output", type=Path, help="new directory under a private, disposable workspace")
    args = parser.parse_args()
    with zipfile.ZipFile(args.package) as bundle:
        args.output.mkdir()
        try:
            if args.package.suffix.lower() in {".apkm", ".apks", ".xapk"}:
                member = bundle.getinfo("base.apk")
                if member.file_size > 128 << 20:
                    raise ValueError("Oversized base.apk")
                with zipfile.ZipFile(io.BytesIO(bundle.read(member))) as apk:
                    counts = stage(apk, args.output)
            else:
                counts = stage(bundle, args.output)
        except Exception:
            shutil.rmtree(args.output)
            raise
    print(f"stock_resource_files={counts[0]} stock_music_files={counts[1]}")


if __name__ == "__main__":
    main()
