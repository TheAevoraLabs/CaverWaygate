#!/usr/bin/env python3
"""Check Waygate's import CLI and persisted selection on isolated Linux roots.

Never runs a game, reads live launcher state, or calls update servers. No game
data is included: menu.scene/gamedata are markers, not playable files.
--require-hardened turns two known baseline gaps into failing release gates.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def archive(entries):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as bundle:
        for name, content in entries.items():
            bundle.writestr(name, content)
    return buffer.getvalue()


def data(marker):
    return {"assets/resources/menu.scene": marker,
            "assets/resources/gamedata.gdata": b"metadata-marker",
            "assets/resources/mod/custom.scl": b"asset-marker"}


def run(exe, root, strict):
    print("sha256", hashlib.file_digest(exe.open("rb"), "sha256").hexdigest())
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("WAYGATE_", "RECAVER_", "SWORDF_"))}
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME",
                "XDG_STATE_HOME", "TMPDIR"):
        directory = root / key
        directory.mkdir()
        env[key] = str(directory)
    lib = root / "XDG_DATA_HOME/caverwaygate/library.json"
    saved_probe = lib.parent / "profile-0/saves/dot_test_marker"

    def call(*args):
        return subprocess.run([str(exe), *map(str, args)], env=env, cwd=root,
                              text=True, errors="replace", capture_output=True,
                              timeout=45, check=False)

    def fixture(name, content):
        p = root / name
        p.write_bytes(content)
        return p

    def active():
        dest = Path(json.loads(lib.read_text(encoding="utf-8"))["assets"]).resolve()
        assert dest.is_relative_to(root.resolve()), "Import escaped disposable root"
        return dest

    def passed(path, marker):
        result = call("import", path)
        assert result.returncode == 0, (path.name, result.stderr)
        target = active()
        assert (target / "menu.scene").read_bytes() == marker, path.name
        return target

    result = call("--version-json")
    result.check_returncode()
    print("version", result.stdout.strip())
    a = fixture("Example é தமிழ் 漢字.apk", archive(data(b"A")))
    original = passed(a, b"A")
    saved_probe.parent.mkdir(parents=True, exist_ok=True)
    saved_probe.write_bytes(b"unchanged-save")
    repeat = passed(a, b"A")
    print("same file creates a new registration root:", repeat != original)
    replacement = fixture("Same-version replacement.apk",
                          archive(data(b"B")))
    other = passed(replacement, b"B")
    assert other != repeat and (repeat / "menu.scene").read_bytes() == b"A"
    (other / "menu.scene").unlink()
    repaired = passed(replacement, b"B")
    assert repaired != other
    before = lib.read_bytes()
    broken = fixture("Corrupt.apk", b"not a zip")
    assert call("import", broken).returncode != 0
    assert lib.read_bytes() == before and active() == repaired
    print("PASS changed package, stale-file recovery and malformed replacement rollback")
    base = archive(data(b"SPLIT"))
    audio = archive({"res/raw/music_example-track.OGG": b"audio-marker"})
    one_layer = archive({"base-master.apk": base, "split_audio.apk": audio})
    for suffix in ("apkm", "apks", "xapk"):
        installed = passed(fixture(f"One layer.{suffix}", one_layer), b"SPLIT")
        assert (installed.parent / "music/example_track.ogg").read_bytes() == b"audio-marker"
    print("PASS recognized single-layer bundle extensions with split soundtrack")
    before = lib.read_bytes()
    partial = fixture("Only music.apk", audio)
    result = call("import", partial)
    assert result.returncode == 0
    selected_partial = active()
    assert selected_partial != installed and not (selected_partial / "menu.scene").is_file()
    assert (selected_partial.parent / "music/example_track.ogg").read_bytes() == b"audio-marker"
    assert (installed / "menu.scene").read_bytes() == b"SPLIT"
    assert "Missing menu.scene" in result.stdout
    print("PASS music-only package accepted, missing resources reported, prior generation preserved")
    nested = fixture("Nested.apkm", archive({"inner.container": one_layer}))
    result = call("import", nested)
    nested_supported = result.returncode == 0 and (active() / "menu.scene").read_bytes() == b"SPLIT"
    print(("PASS" if nested_supported else "GAP") + " content discovery across two nested levels")
    assert saved_probe.read_bytes() == b"unchanged-save"
    print("PASS isolated profile marker preserved")
    return int(strict and not nested_supported)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    parser.add_argument("--require-hardened", action="store_true")
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Linux only: native Windows needs a disposable user account")
    exe = args.launcher.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="wg02_asset_") as scratch:
        return run(exe, Path(scratch), args.require_hardened)


if __name__ == "__main__":
    sys.exit(main())
