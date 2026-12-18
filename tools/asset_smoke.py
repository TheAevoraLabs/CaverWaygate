"""Test an original Swordigo APK and synthetic split layouts without distributing assets."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

exe, apk = map(Path, sys.argv[1:])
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

    active = load(apk)
    with zipfile.ZipFile(apk) as original:
        music = "res/raw/music_1_boss23.mp3"
        assert (active.parent / "music/1_boss23.mp3").read_bytes() == original.read(music)
        split = io.BytesIO()
        base = io.BytesIO()
        with zipfile.ZipFile(split,"w") as tracks, zipfile.ZipFile(base,"w") as main:
            for name in original.namelist():
                if name.startswith("res/raw/music_"):
                    tracks.writestr(name, original.read(name))
                elif name.startswith("assets/resources/"):
                    main.writestr(name, original.read(name))
    for ext in ["xapk","apks"]:
        path = root / ("bundle." + ext)
        with zipfile.ZipFile(path,"w") as z:
            z.writestr("splits/audio.apk",split.getvalue())
            z.writestr("splits/base-master.apk",base.getvalue())
        active = load(path)
        assert (active / "menu.scene").is_file()
        path.unlink()
    before = library.read_bytes()
    for name in ["../escape","assets/resources/CON.txt","assets/resources/menu.scene","bad.apk"]:
        bad = root / "bad.apks"
        with zipfile.ZipFile(bad,"w") as z:
            z.writestr(name,b"broken")
        assert load(bad,False)==active and library.read_bytes()==before
    assert not (root / "escape").exists()
    print("APK, split XAPK/APKS, music mapping and failed import preservation passed")
