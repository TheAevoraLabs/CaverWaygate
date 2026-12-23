#!/usr/bin/env python3
"""Test Waygate RCSP startup as an isolated Linux subprocess, without a game."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ENGINE = r'''
import json, os, subprocess, sys

if "--capabilities-json" in sys.argv:
    print(json.dumps(dict(rcsp=1, explicitMods=True, variant="nightly")))
    raise SystemExit(0)
mode = os.environ["WG_FIX_MODE"]
root = sys.argv[sys.argv.index("--assets") + 1]
render = sys.argv[sys.argv.index("--backend") + 1]
def rcsp(line):
    print("RCSP/1 " + line, flush=True)
def event(phase, id=None, **fields):
    rcsp("startup-v1 "+json.dumps(dict(phase=phase, id=id or os.environ["WAYGATE_LAUNCH_ID"], **fields)))
print("[Renderer] Active backend " + render, file=sys.stderr, flush=True)
if mode == "held-pipes":
    event("resources", category="assets", argument=root+"-different", resolved=root, detail="fixture exit")
    subprocess.Popen([sys.executable, "-c", "import time; time.sleep(1.5)"])
    raise SystemExit(6)
if mode == "mismatch":
    event("resources", category="assets", argument=root+"-different", resolved=root, detail="fixture exit")
    raise SystemExit(6)
if mode != "old":
    event("resources", argument=root, resolved=root)
if mode == "foreign":
    event("first-frame", id="different-id")
if mode in ("malformed-recover", "malformed-only"):
    rcsp('startup-v1 {"phase":"first-frame",BROKEN')
    rcsp("startup-v1 "+json.dumps(dict(id=os.environ["WAYGATE_LAUNCH_ID"],
                                       phase=["first-frame"])))
rcsp("ready")
if sys.stdin.buffer.read(1) != b"?":
    raise SystemExit("ping mismatch")
rcsp("pong")
if mode in ("new", "malformed-recover"):
    event("first-frame")
if mode in ("foreign", "malformed-only"):
    raise SystemExit(7)
if sys.stdin.buffer.read(1) != b"Q":
    raise SystemExit("shutdown command mismatch")
'''

def exercise(launcher, work, mode):
    root = work / mode
    root.mkdir()
    exe = root / "fixture-engine"
    exe.write_text("#!" + sys.executable + "\n" + ENGINE, encoding="utf-8")
    exe.chmod(0o700)
    store = root / "data/caverwaygate"
    store.mkdir(parents=True)
    assets = root / "é தமிழ் assets"
    assets.mkdir()
    (assets / "menu.scene").write_bytes(b"fixture-menu")
    (store / "library.json").write_text(json.dumps(dict(
        profiles=[dict(title="Disposable", mods=[], light=False)], selected=0, assets=str(assets),
        engines=[str(exe), ""],
    )), encoding="utf-8")
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("WAYGATE_", "RECAVER_", "SWORDF_"))}
    env.update(HOME=str(root), XDG_DATA_HOME=str(root / "data"),
               XDG_CONFIG_HOME=str(root / "config"), XDG_CACHE_HOME=str(root / "cache"),
               XDG_STATE_HOME=str(root / "state"), TMPDIR=str(root), WG_FIX_MODE=mode)
    subprocess.run([launcher, "register-engine", exe, "--trust-exact"], env=env, cwd=root,
                   text=True, capture_output=True, timeout=12, check=True)
    started = time.monotonic()
    r = subprocess.run([launcher, "smoke"], env=env, cwd=root, text=True,
                       capture_output=True, timeout=12)
    connected = "pong" in r.stdout.splitlines()
    log_path = store / "profile-0/engine.log"
    assert log_path.is_file(), (r.returncode, r.stdout, r.stderr)
    log = log_path.read_text(encoding="utf-8")
    if mode in ("old", "new", "malformed-recover"):
        assert r.returncode == 0 and connected, r.stderr
        assert ("first-frame" in log) == (mode != "old"), log
    elif mode in ("mismatch", "held-pipes"):
        assert r.returncode and not connected and "different asset argument" in r.stderr, r.stderr
    else:
        assert r.returncode and not connected and "first-frame" not in log, (r.stderr, log)
    elapsed = time.monotonic() - started
    if mode == "held-pipes":
        print(f"OBSERVE {mode}: failure returned after {elapsed:.3f} s; descendant kept pipes open for 1.5 s")
    else:
        print("PASS " + mode)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Linux only; requires a disposable data directory")
    launcher = args.launcher.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="wg02_protocol_") as d:
        for scenario in ("old", "new", "mismatch", "foreign", "malformed-recover", "malformed-only", "held-pipes"):
            exercise(launcher, Path(d), scenario)
