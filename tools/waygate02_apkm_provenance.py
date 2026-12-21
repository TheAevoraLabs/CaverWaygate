#!/usr/bin/env python3
"""Compare a locally supplied APKMirror 1.4.13 fixture and its isolated import."""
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


def run(binary, bundle, work):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("RECAVER_", "WAYGATE_", "SWORDF_"))
           and k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME",
                "XDG_STATE_HOME", "TMPDIR"):
        env[key] = str(work / key)
        (work / key).mkdir()
    app = Path(env["XDG_DATA_HOME"]) / "caverwaygate"
    result = subprocess.run([binary, "import", bundle], cwd=work, env=env,
                            capture_output=True, timeout=90)
    if result.returncode:
        raise RuntimeError(f"Isolated import failed (exit {result.returncode})")
    assets = Path(json.loads((app / "library.json").read_text())["assets"]).resolve()
    assert assets.is_relative_to(work) and assets.is_dir()
    inventory = json.loads((assets.parent / "waygate-archive-v1.json").read_text())
    n_assets = n_music = 0
    arm = set()
    with zipfile.ZipFile(bundle) as z:
        base = json.loads(z.read("info.json"))
        assert (base["pname"], base["release_version"], str(base["versioncode"])) == (
            "com.touchfoo.swordigo", "1.4.13", "49"), "Not the expected local APKM fixture"
        for member in z.namelist():
            if not member.lower().endswith(".apk"):
                continue
            with zipfile.ZipFile(io.BytesIO(z.read(member))) as split:
                for name in split.namelist():
                    if name.startswith("assets/resources/") and not name.endswith("/"):
                        assert (assets / name.removeprefix("assets/resources/")).read_bytes() == split.read(name)
                        n_assets += 1
                    if name.startswith("res/raw/music_") and name.lower().endswith((".mp3", ".ogg")):
                        stem, ext = name.removeprefix("res/raw/music_").rsplit(".", 1)
                        track = stem.replace("-", "_") + "." + ext.lower()
                        assert (assets.parent / "music" / track).read_bytes() == split.read(name)
                        n_music += 1
                    if name == "lib/arm64-v8a/libswordigo.so":
                        arm.add(hashlib.sha256(split.read(name)).hexdigest())
    assert (n_assets, n_music, len(arm)) == (928, 9, 1)
    print(f"PASS: {n_assets} resources, {n_music} music tracks byte-matched")
    build = json.loads(subprocess.check_output([binary, "--version-json"], env=env, cwd=work, timeout=10))
    if build.get("legacySwordfare", True):
        saved = {hashlib.sha256(p.read_bytes()).hexdigest() for p in (app / "legacy-engine").rglob("*.so")}
        assert arm <= saved, "Stored ARM64 library did not match the source"
        print("PASS: exact ARM64 identity")
    else:
        print("SKIP: target does not include Legacy")
    if (inventory.get("package"), inventory.get("version")) != (base["pname"], base["release_version"]):
        print("FAIL: APKM inventory did not preserve declared package name and release version")
        return 1
    print("PASS: declared package name and release version")
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    parser.add_argument("local_apkm", type=Path)
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Use Linux CLI; Windows requires a disposable test account")
    with tempfile.TemporaryDirectory(prefix="wg02_apkm_") as scratch:
        sys.exit(run(args.launcher.resolve(strict=True), args.local_apkm.resolve(strict=True),
                     Path(scratch).resolve()))
