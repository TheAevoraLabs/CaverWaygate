#!/usr/bin/env python3
"""Exercise competing Waygate library writers with temporary synthetic state."""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import zipfile


def run(exe, d, interruption=False, reverse=False):
    dirs = {k: d / k for k in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME",
                               "XDG_CACHE_HOME", "XDG_STATE_HOME", "TMPDIR")}
    for path in dirs.values():
        path.mkdir()
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("RECAVER_", "WAYGATE_", "SWORDF_"))}
    env.update({k: str(v) for k, v in dirs.items()})
    root = dirs["XDG_DATA_HOME"] / "caverwaygate"
    root.mkdir()
    game = d / "existing-resources"
    game.mkdir()
    (game / "menu.scene").write_bytes(b"baseline menu")
    library = root / "library.json"
    original = {"profiles":[{"title":"Fixture","mods":[],"light":False}],
                "selected":0,"assets":str(game),"engines":["",""]}
    library.write_text(json.dumps(original))
    probe = d / "fixture-engine"
    probe.write_text("#!/bin/sh\nprintf '%s\\n' "
                     "'{\"rcsp\":1,\"explicitMods\":true,\"variant\":\"nightly\"}'\n")
    probe.chmod(0o700)
    package = d / "in-flight.apk"
    with zipfile.ZipFile(package, "w", compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr("assets/resources/menu.scene", b"new menu")
        with z.open("assets/resources/slow-fixture.scl", "w") as out:
            block = b" " * (1 << 20)
            for _ in range(96):
                out.write(block)
    if reverse:
        entered = d / "probe-entered"
        env["WG_FIX_ENTERED"] = str(entered)
        probe.write_text('#!/bin/sh\n: > "$WG_FIX_ENTERED"\nexit 0\n', encoding="utf-8")
        # A sparse, valid manual wrapper provides a deterministic hash window
        # without running any unknown code or consuming disk space.
        os.truncate(probe, 256 << 20)
        registrar = subprocess.Popen([exe, "register-engine", probe], cwd=d, env=env,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            deadline = time.monotonic() + 5
            fd_dir = Path(f"/proc/{registrar.pid}/fd")
            while True:
                if registrar.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError("Could not observe engine identity hashing")
                try:
                    hashing = any(f.resolve() == probe for f in fd_dir.iterdir())
                except FileNotFoundError:
                    hashing = False
                if hashing:
                    os.kill(registrar.pid, signal.SIGSTOP)
                    pid, status = os.waitpid(registrar.pid, os.WUNTRACED)
                    assert pid == registrar.pid and os.WIFSTOPPED(status)
                    break
                time.sleep(.001)
            assert json.loads(library.read_text()) == original
            imported = subprocess.run([exe, "import", package], cwd=d, env=env,
                                      capture_output=True, text=True, timeout=20)
            imported.check_returncode()
            selected = Path(json.loads(library.read_text())["assets"]).resolve()
            assert selected.is_relative_to(d) and (selected / "menu.scene").read_bytes() == b"new menu"
            os.kill(registrar.pid, signal.SIGCONT)
            out, err = registrar.communicate(timeout=8)
            assert not entered.exists(), "registration executed an untrusted probe"
            conflicted = registrar.returncode != 0
            if conflicted:
                assert "Library changed in another session" in err, (out, err)
                after_refusal = json.loads(library.read_text())
                assert Path(after_refusal["assets"]).resolve() == selected
                assert not after_refusal.get("runtimes", {}).get("registered", [])
                retry = subprocess.run([exe, "register-engine", probe], cwd=d, env=env,
                                       capture_output=True, text=True, timeout=8)
                assert retry.returncode == 0, retry.stderr
            persisted = json.loads(library.read_text())
            assert len(persisted["runtimes"]["registered"]) == 1
            if Path(persisted["assets"]).resolve() != selected:
                print("FAIL: engine registration lost the intervening committed asset selection")
                return 1
            assert (game / "menu.scene").read_bytes() == b"baseline menu"
            if conflicted:
                print("PASS: stale engine registration refused explicitly; retry preserved both writes")
            else:
                print("PASS: engine registration and intervening asset selection both persisted")
            return 0
        finally:
            if registrar.poll() is None:
                registrar.kill()
                registrar.communicate(timeout=5)
    child = subprocess.Popen([exe, "import", package], cwd=d, env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        deadline = time.monotonic() + 6
        while not list((root / "assets").glob(".pending-*")):
            if child.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError("Did not observe candidate staging before the child exited")
            time.sleep(.001)
        os.kill(child.pid, signal.SIGSTOP)
        # Observe the stopped state rather than treating signal delivery as a barrier.
        stamp = time.monotonic() + 2
        while True:
            result, status = os.waitpid(child.pid, os.WUNTRACED | os.WNOHANG)
            if result == child.pid and os.WIFSTOPPED(status):
                break
            if result == child.pid or time.monotonic() > stamp:
                raise RuntimeError("Could not stop only the test child before activation")
            time.sleep(.002)
        assert json.loads(library.read_text())["assets"] == str(game), "Missed pre-commit window"
        if interruption:
            abandoned = next((root / "assets").glob(".pending-*"))
            stamp = abandoned.name.removeprefix(".pending-")
            child.kill()
            child.communicate(timeout=6)
            assert child.returncode == -signal.SIGKILL
            assert abandoned.is_dir() and json.loads(library.read_text()) == original
            assert (game / "menu.scene").read_bytes() == b"baseline menu"
            retry = subprocess.run([exe, "import", package], cwd=d, env=env,
                                   capture_output=True, text=True, timeout=20)
            retry.check_returncode()
            selected = Path(json.loads(library.read_text())["assets"]).resolve()
            assert selected.is_relative_to(d) and (selected / "menu.scene").read_bytes() == b"new menu"
            assert (game / "menu.scene").read_bytes() == b"baseline menu"
            assert not abandoned.exists()
            assert len(list((root / "assets").glob(f".interrupted-{stamp}-*"))) == 1
            print("PASS: killed importer preserved old registration and retry quarantined staging")
            return 0
        register = subprocess.run([exe, "register-engine", probe], cwd=d, env=env,
                                  capture_output=True, text=True, timeout=8)
        register.check_returncode()
        registered = json.loads(library.read_text())["runtimes"]["registered"]
        assert len(registered) == 1, registered
        os.kill(child.pid, signal.SIGCONT)
        out, err = child.communicate(timeout=20)
        assert child.returncode == 0, (out, err)
        persisted = json.loads(library.read_text())
        new_root = Path(persisted["assets"]).resolve()
        assert new_root.is_relative_to(d) and (new_root / "menu.scene").read_bytes() == b"new menu"
        if persisted["runtimes"]["registered"] != registered:
            print("FAIL: completed asset import lost an intervening persisted engine registration")
            return 1
        print("PASS: asset import and intervening engine registration both persisted")
        return 0
    finally:
        if child.poll() is None:
            child.kill()
            child.communicate(timeout=5)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("launcher", type=Path)
    order = p.add_mutually_exclusive_group()
    order.add_argument("--reverse", action="store_true", help="Commit the asset selection while the engine identity hash is in flight")
    order.add_argument("--interrupt", action="store_true", help="Kill only the isolated importer before activation and retry")
    a = p.parse_args()
    if sys.platform != "linux":
        p.error("Requires disposable Linux state and POSIX process signals")
    with tempfile.TemporaryDirectory(prefix="wg02_write_order_") as path:
        sys.exit(run(a.launcher.resolve(strict=True), Path(path), a.interrupt, a.reverse))
