#!/usr/bin/env python3
"""Additional black-box archive/transaction checks for the Waygate 0.2 candidate."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from waygate02_asset_reliability import archive, data


def exercise(exe, work):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("WAYGATE_", "RECAVER_", "SWORDF_"))}
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_STATE_HOME",
                "XDG_CACHE_HOME", "TMPDIR"):
        path = work / key
        path.mkdir()
        env[key] = str(path)
    library = work / "XDG_DATA_HOME/caverwaygate/library.json"
    assets = library.parent / "assets"
    failures = []

    def do_import(name, payload):
        fixture = work / name
        fixture.write_bytes(payload)
        return subprocess.run([exe, "import", fixture], cwd=work, env=env,
                              capture_output=True, text=True, errors="replace", timeout=45)

    def check(name, condition):
        print(("PASS " if condition else "FAIL ") + name)
        if not condition:
            failures.append(name)

    def active():
        path = Path(json.loads(library.read_text(encoding="utf-8"))["assets"]).resolve()
        assert path.is_relative_to(work.resolve()), "registration escaped disposable root"
        return path

    first = do_import("baseline.apk", archive(data(b"baseline")))
    first.check_returncode()
    before = library.read_bytes()
    initial = active()
    original = (initial / "menu.scene").read_bytes()
    # Schema names intentionally match the current generic metadata contract.
    package = lambda version: json.dumps(
        {"package_name": "com.example.wgfixture", "version": version}).encode()
    base = archive({**data(b"replacement"), "manifest.json": package("1.0")})
    conflicting = archive({"manifest.json": package("2.0"), "res/raw/music_x.ogg": b"track"})
    too_deep = base
    for _ in range(9):
        too_deep = archive({"inner.data": too_deep})

    rejected = [
        ("cross-version.apkm", archive({"base.apk": base, "split_audio.apk": conflicting})),
        ("case-alias.apk", archive({**data(b"other"), "assets/resources/MENU.SCENE": b"duplicate"})),
        ("music-alias.apk", archive({**data(b"other"), "res/raw/music_track-name.ogg": b"A",
                                     "res/raw/music_track_name.OGG": b"B"})),
        ("reserved.apk", archive({**data(b"other"), "assets/resources/CON.txt": b"reserved"})),
        ("excess-depth.apks", too_deep),
    ]
    for name, fixture in rejected:
        result = do_import(name, fixture)
        unchanged = library.read_bytes() == before
        check(name + " rejected, old selection unchanged",
              result.returncode != 0 and unchanged and (initial / "menu.scene").read_bytes() == original)

    # A seeded staging directory represents a previous interrupted operation.
    # This does not exercise hard termination or power-loss durability itself.
    old_stage = assets / ".pending-12345"
    old_stage.mkdir()
    (old_stage / "abandoned-marker").write_bytes(b"old")
    unrelated = assets / ".pending-foreign"
    unrelated.mkdir()
    with (assets / "import.lock").open("a+b") as lock:
        fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        result = do_import("contended.apk", base)
        check("contended asset lock leaves old registration and staging untouched",
              result.returncode != 0 and "in progress" in result.stderr
              and library.read_bytes() == before and old_stage.is_dir())
    payload = archive({"info.json": package("1.0"), "payload.apk": base,
                       "split_lang.apk": archive({"res/values-fr/strings.xml": b"unused"})})
    result = do_import("renamed-package.data", payload)
    installed = active()
    check("renamed container retains resource and excludes irrelevant split from installed bytes",
          result.returncode == 0 and (installed / "menu.scene").read_bytes() == b"replacement"
          and not (installed / "res").exists())
    quarantine = list(assets.glob(".interrupted-12345-*"))
    check("abandoned numeric staging quarantined without touching unrelated directory",
          not old_stage.exists() and unrelated.is_dir() and len(quarantine) == 1
          and (quarantine[0] / "abandoned-marker").read_bytes() == b"old")
    inventory = installed.parent / "waygate-archive-v1.json"
    if inventory.is_file():
        report = json.loads(inventory.read_text(encoding="utf-8"))
        parents = report["entries"]
        check("archive inventory preserves package, version and nested ancestry",
              report.get("package") == "com.example.wgfixture" and report.get("version") == "1.0"
              and any(row.get("parentEntry") is not None and row["name"].endswith("menu.scene")
                      for row in parents))
    else:
        check("archive inventory exists on candidate", False)
    check("previous good tree preserved", (initial / "menu.scene").read_bytes() == original)
    return bool(failures)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Linux only; native Windows requires an isolated test account")
    with tempfile.TemporaryDirectory(prefix="wg02_extended_") as directory:
        sys.exit(exercise(args.launcher.resolve(strict=True), Path(directory)))
