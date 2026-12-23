"""Exercise Waygate with two real engines in a fresh test account or Wine prefix."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("launcher", type=Path)
parser.add_argument("engines", type=Path)
parser.add_argument("resources", type=Path)
parser.add_argument("--wine", type=Path)
args = parser.parse_args()
env = os.environ.copy()
runner = []
if args.wine:
    runner = [str(args.wine.resolve())]
    prefix = Path(env["WINEPREFIX"])
    root = prefix / "drive_c/users" / env["USER"] / "AppData/Local/Aevora/CaverWaygate/data"
elif os.name == "nt":
    root = Path(env["LOCALAPPDATA"]) / "Aevora/CaverWaygate/data"
else:
    scratch = tempfile.TemporaryDirectory()
    env["XDG_DATA_HOME"] = scratch.name
    root = Path(scratch.name) / "caverwaygate"


def native(path):
    absolute = str(path.resolve(strict=True))
    return "Z:" + absolute.replace("/", chr(92)) if runner else absolute


env["RECAVER_HOME"] = native(args.engines)
assets = native(args.resources)
launcher = native(args.launcher)
root.mkdir(parents=True, exist_ok=False)
mod = root / "test mod"
mod.mkdir()
(mod / "mod.toml").write_text("""[mod]
id = "waygate_probe"
name = "Waygate probe"
version = "1.0.0"
[entry]
lua = "init.lua"
""")
(mod / "init.lua").write_text('print("WAYGATE_PROBE_LOADED")\n')
profiles = []
for i, name in enumerate(["Nightly", "Light"]):
    saves = root / f"profile-{i}/saves"
    saves.mkdir(parents=True)
    (saves / "render_backend.txt").write_text(["vulkan", "es1"][i])
    profiles.append(dict(title=name, mods=[native(mod)], light=bool(i)))
(root / "library.json").write_text(json.dumps(dict(
    profiles=profiles, selected=0, assets=assets, engines=["", ""]
)))
print(root, flush=True)
for edition in ("light", "nightly"):
    suffix = ".exe" if runner or os.name == "nt" else ""
    subprocess.run([*runner, launcher, "register-engine",
                    native(args.engines / f"ReCaver-{edition}{suffix}"), "--trust-exact"],
                   env=env, timeout=20, check=True)
result = subprocess.run([*runner, launcher, "smoke"], env=env, timeout=115,
                        stdout=subprocess.PIPE, text=True)
print(result.stdout)
result.check_returncode()
if result.stdout.splitlines().count("pong") != 2:
    raise SystemExit("Both profiles must complete RCSP ping")
for i, renderer in enumerate(["vulkan", "es1"]):
    profile = root / f"profile-{i}"
    log = (profile / "engine.log").read_text(errors="replace")
    if "loaded waygate_probe" not in log or f"Active backend {renderer}" not in log:
        raise SystemExit(f"Check renderer and Lua probe in {profile}")
    for directory in ("data", "saves", "cache"):
        if not (profile / directory).is_dir():
            raise SystemExit(f"Missing {directory} in {profile}")
