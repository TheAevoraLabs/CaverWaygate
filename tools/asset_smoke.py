"""Test an original Swordigo APK and synthetic split layouts without distributing assets."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

exe = Path(sys.argv[1]).resolve()
apk = Path(sys.argv[2]) if len(sys.argv) > 2 else None
if sys.platform != "linux":
    raise SystemExit("Run in Linux with isolated XDG data")
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    env = dict(os.environ, XDG_DATA_HOME=temp)
    library = root / "caverwaygate/library.json"
    def load(path, valid=True):
        proc = subprocess.run([exe.resolve(), "import", path], env=env, capture_output=True)
        assert (proc.returncode == 0) == valid, (path, proc.stderr)
        return Path(json.loads(library.read_text())["assets"])

    if apk is not None:
        active = load(apk)
        with zipfile.ZipFile(apk) as original:
            candidates = [original]
            if apk.suffix.lower() != ".apk":
                candidates = [zipfile.ZipFile(io.BytesIO(original.read(n)))
                              for n in original.namelist() if n.lower().endswith(".apk")]
            imported = 0
            tracks = 0
            for candidate in candidates:
                for name in candidate.namelist():
                    if name.startswith("assets/resources/") and not name.endswith("/"):
                        assert (active / name.removeprefix("assets/resources/")).read_bytes() == candidate.read(name)
                        imported += 1
                    elif name.startswith("res/raw/music_") and name.lower().endswith((".mp3", ".ogg")):
                        stem, extension = name.removeprefix("res/raw/music_").rsplit(".", 1)
                        output = stem.replace("-", "_") + "." + extension.lower()
                        assert (active.parent / "music" / output).read_bytes() == candidate.read(name)
                        tracks += 1
                if candidate is not original:
                    candidate.close()
            assert imported, "No resources in the original APK fixture"
            assert len(json.loads(library.read_text())["profiles"]) == 1, "Bundle was treated as a mod"
            print(f"{apk.suffix}: {imported} resources and {tracks} music tracks matched exactly")
    partial = root / "partial.apk"
    with zipfile.ZipFile(partial, "w") as z:
        z.writestr("assets/resources/mod/custom.scl", b"scene fixture")
    if apk is not None:
        # Explicit partial selections are allowed; earlier generation remains.
        previous = active
        previous_menu = (previous / "menu.scene").read_bytes()
        partial_root = load(partial)
        assert partial_root != previous and (previous / "menu.scene").read_bytes() == previous_menu
    active = load(partial)
    assert (active / "mod/custom.scl").read_bytes() == b"scene fixture"
    assert not (active / "menu.scene").exists()
    assert not (active.parent / "music").exists()
    # The standalone-file picker routes through stock validation, not the ZIP
    # importer. A rejected library must not undo an assets-only import.
    invalid_native = root / "libswordigo.so"
    invalid_native.write_bytes(b"not an Android shared object")
    previous = library.read_bytes()
    rejected = subprocess.run([exe, "import", invalid_native], env=env, capture_output=True)
    version = json.loads(subprocess.check_output([exe, "--version-json"], env=env))
    expected = (b"AArch64 shared object" if version.get("legacySwordfare", True)
                else b"does not include Swordfare Legacy")
    assert rejected.returncode and expected in rejected.stderr, rejected.stderr
    if not version.get("legacySwordfare", True):
        assert not (library.parent / "legacy-engine").exists()
    assert library.read_bytes() == previous
    assert not list((library.parent / "legacy-engine").glob(".engine-*.tmp"))
    folder = root / "direct"
    folder.mkdir()
    (folder / "manual.scl").write_bytes(b"manual fixture")
    assert load(folder) == folder
    split = io.BytesIO()
    base = io.BytesIO()
    with zipfile.ZipFile(split, "w") as tracks, zipfile.ZipFile(base, "w") as main:
        tracks.writestr("res/raw/music_custom-track.OGG", b"optional audio")
        main.writestr("assets/resources/mod/custom.scl", b"scene fixture")
    for ext in ["xapk", "apks", "apkm"]:
        path = root / ("bundle." + ext)
        with zipfile.ZipFile(path,"w") as z:
            if ext == "apkm":
                # APKMirror metadata is not a Waygate mod manifest.
                z.writestr("info.json", '{"pname":"com.touchfoo.swordigo"}')
            z.writestr("splits/audio.apk",split.getvalue())
            z.writestr("splits/base-master.apk",base.getvalue())
        active = load(path)
        assert (active / "mod/custom.scl").read_bytes() == b"scene fixture"
        assert (active.parent / "music/custom_track.ogg").read_bytes() == b"optional audio"
        path.unlink()
    before = library.read_bytes()
    for name in ["../escape", "assets/resources/CON.txt", "bad.apk", "unrelated.txt"]:
        bad = root / "bad.apks"
        with zipfile.ZipFile(bad,"w") as z:
            z.writestr(name,b"broken")
        # A well-formed package with no recognized entries is a harmless no-op.
        # Unrecognized non-ZIP inner payloads are ignored; reserved names and
        # traversal remain errors, and the selected assets never change.
        assert load(bad, name in ("bad.apk", "unrelated.txt"))==active and library.read_bytes()==before
    invalid = root / "invalid.apks"
    invalid.write_bytes(b"not an archive")
    assert load(invalid,False)==active and library.read_bytes()==before
    assert not (root / "escape").exists()
    print("Partial APK, direct folder, XAPK/APKS/APKM, optional music and rollback passed")
