#!/usr/bin/env python3
"""Run local Waygate qualification in a copy of a disposable initialized Wine prefix."""
import argparse
import os
from pathlib import Path
import select
import shutil
import subprocess
import tempfile


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--seed", required=True, type=Path, help="Initialized, QA-only Wine prefix")
    p.add_argument("--wine-bin", required=True, type=Path, help="Directory containing wine64, wineserver64, Xvfb")
    p.add_argument("command", nargs=argparse.REMAINDER)
    a = p.parse_args()
    command = a.command[1:] if a.command[:1] == ["--"] else a.command
    if not command:
        p.error("supply a test command after --")
    seed = a.seed.resolve(strict=True)
    if not (seed / "system.reg").is_file() or not (seed / "drive_c/users").is_dir():
        p.error("seed must be a pre-initialized QA prefix")
    if list((seed / "drive_c/users").glob("*/AppData/Local/Aevora/CaverWaygate/data/library.json")):
        p.error("QA seed already contains a Waygate registration")
    tools = a.wine_bin.resolve(strict=True)
    wine = tools / "wine64"
    server = tools / "wineserver64"
    xvfb = tools / "Xvfb"
    for tool in (wine, server, xvfb):
        if not tool.is_file() or not os.access(tool, os.X_OK):
            p.error(f"missing executable: {tool.name}")
    with tempfile.TemporaryDirectory(prefix="wg02_wine_") as tmp:
        root = Path(tmp)
        prefix = root / "prefix"
        home = root / "home"
        home.mkdir()
        # Preserve Wine DLL symlinks. Do not copy the input prefix out to its mapped drives.
        shutil.copytree(seed, prefix, symlinks=True)
        users = prefix / "drive_c/users"
        if users.is_symlink() or any(f.is_symlink() for f in users.glob("*/AppData")):
            p.error("test-account storage must be internal to the cloned prefix")
        env = {k: v for k, v in os.environ.items() if k not in
               ("DISPLAY", "WAYLAND_DISPLAY", "WINEDLLPATH", "XAUTHORITY", "WINEARCH")}
        env.update(HOME=str(home), WINEPREFIX=str(prefix), WINESERVER=str(server),
                   WINELOADER=str(wine), WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=",
                   TMPDIR=str(root), PATH=str(tools) + os.pathsep + env.get("PATH", ""),
                   SDL_AUDIODRIVER="dummy", ALSOFT_DRIVERS="null", LIBGL_ALWAYS_SOFTWARE="1")
        lavapipe = Path("/usr/share/vulkan/icd.d/lvp_icd.x86_64.json")
        if lavapipe.is_file():
            env["VK_DRIVER_FILES"] = str(lavapipe)
        read_fd, write_fd = os.pipe()
        try:
            with (root / "xvfb.log").open("wb") as log:
                child = subprocess.Popen([xvfb, "-displayfd", str(write_fd), "-nolisten", "tcp",
                                          "-screen", "0", "800x600x24"],
                                         stdout=log, stderr=log, pass_fds=(write_fd,))
                try:
                    if not select.select([read_fd], [], [], 5)[0]:
                        raise RuntimeError("private Xvfb did not start")
                    display = os.read(read_fd, 64).strip()
                    if not display.isdigit():
                        raise RuntimeError("private Xvfb did not allocate a display")
                    env["DISPLAY"] = ":" + display.decode("ascii")
                    subprocess.run([wine, "cmd.exe", "/d", "/c", "echo Wine fixture ready"],
                                   env=env, timeout=25, check=True)
                    return subprocess.run(command, env=env, timeout=600).returncode
                finally:
                    subprocess.run([server, "-k"], env=env, timeout=10,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    child.terminate()
                    child.wait(timeout=10)
        finally:
            os.close(read_fd)
            os.close(write_fd)


if __name__ == "__main__":
    raise SystemExit(main())
