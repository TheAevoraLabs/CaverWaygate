#!/usr/bin/env python3
"""Linux CLI reconciliation baseline. Uses synthetic data, never a live profile."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def run(exe, work, strict):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("RECAVER_", "WAYGATE_", "SWORDF_"))
           and k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME",
                "XDG_STATE_HOME", "TMPDIR"):
        directory = work / key
        directory.mkdir()
        env[key] = str(directory)
    root = Path(env["XDG_DATA_HOME"]) / "caverwaygate"
    ledger = root / "library.json"
    failures, gaps = [], []

    def call(*args, ok=None):
        result = subprocess.run([exe, *args], env=env, cwd=work, text=True,
                                capture_output=True, timeout=15)
        if ok is not None:
            assert (result.returncode == 0) == ok, (args[0], result.returncode)
        return result

    def check(label, passed, baseline_gap=False):
        print(("PASS " if passed else "GAP " if baseline_gap else "FAIL ") + label)
        if not passed:
            (gaps if baseline_gap else failures).append(label)

    def state():
        return json.loads(ledger.read_text(encoding="utf-8"))

    fresh = call("verify-assets", ok=False)
    expected = ["assets", "engines", "legacy-engine", "profile-0", "profile-0/saves",
                "profile-0/data", "profile-0/cache", "profile-0/mods"]
    missing = [name for name in expected if not (root / name).is_dir()]
    check("empty CLI initialization created canonical folders"
          + (": missing " + ", ".join(missing) if missing else ""), not missing, True)
    check("fresh state refuses asset verification promptly", fresh.returncode != 0)
    markers = {
        "profile-0/saves/fixture.gplayer": b"save",
        "profile-0/mods/synthetic/data/fixture.rd": b"mod",
        "profile-0/fixture.log": b"log",
        "profile-1/saves/fixture.gplayer": b"other profile",
    }
    for relative, content in markers.items():
        marker = root / relative
        marker.parent.mkdir(parents=True, exist_ok=True)
        marker.write_bytes(content)

    asset_parent = work / "manual fixtures"
    assets = asset_parent / "resources"
    assets.mkdir(parents=True)
    menu = assets / "menu.scene"
    menu.write_bytes(b"synthetic scene marker")
    (assets / "gamedata.gdata").write_bytes(b"synthetic data")
    call("register-assets", str(asset_parent), ok=True)
    base = state()
    assert Path(base["assets"]) == assets
    call("verify-assets", ok=True)
    menu.unlink()
    assert "Missing menu.scene" in call("verify-assets", ok=True).stdout
    assert state() == base
    menu.write_bytes(b"")
    assert "Missing menu.scene" in call("verify-assets", ok=True).stdout
    menu.write_bytes(b"restored marker")
    call("verify-assets", ok=True)
    assert state() == base
    check("deleted/empty startup scene reported; manual restore needs no reimport", True)

    moved = assets.with_name("resources-moved")
    assets.rename(moved)
    call("verify-assets", ok=False)
    assert state() == base
    moved.rename(assets)
    call("verify-assets", ok=True)
    assets.rename(moved)
    call("register-assets", str(moved), ok=True)
    assert Path(state()["assets"]) == moved
    check("external move keeps stale registration until restored or explicitly relocated", True)

    engines = work / "manual engines"
    engines.mkdir()
    bad = engines / "not-an-engine"
    bad.write_bytes(b"wrong executable format")
    bad.chmod(0o700)
    before = state()
    call("register-engine", str(bad), ok=False)
    assert state() == before
    good = engines / "fixture-engine"
    marker = work / "fixture-entered"
    env["DOT_FIXTURE_ENTERED"] = str(marker)
    good.write_text(
        "#!/bin/sh\n"
        'if [ "$1" = "--capabilities-json" ]; then\n'
        "  printf '%s\\n' '{\"rcsp\":1,\"explicitMods\":true,\"variant\":\"nightly\"}'\n"
        "  exit 0\nfi\n"
        ': > "$DOT_FIXTURE_ENTERED"\nexit 42\n',
        encoding="utf-8")
    good.chmod(0o700)
    call("register-engine", str(good), "--trust-exact", ok=True)
    registered = state()
    entry = registered["runtimes"]["registered"][0]
    assert Path(entry["path"]) == good and entry["sha256"] == hashlib.sha256(good.read_bytes()).hexdigest()
    parked = good.with_suffix(".bak")
    good.rename(parked)
    call("smoke", ok=False)
    assert not marker.exists() and state() == registered
    parked.rename(good)
    (moved / "menu.scene").unlink()
    rejected = call("smoke", ok=False)
    check("missing startup resource blocked before game child, with relevant message",
          not marker.exists() and any(word in rejected.stderr.lower() for word in
                                       ("asset", "scene", "resource")), True)
    assert state() == registered
    (moved / "menu.scene").write_bytes(b"restored marker")
    call("verify-assets", ok=True)
    check("explicit bad engine rejected; missing registered engine reported", True)

    # Keep valid capability JSON but change the registered binary's contents.
    before_replace = good.read_bytes()
    good.write_bytes(before_replace + b"\n# Different replacement fixture\n")
    marker.unlink(missing_ok=True)
    replacement = call("smoke", ok=False)
    check("changed registered engine awaits explicit confirmation before game execution",
          not marker.exists() and any(word in replacement.stderr.lower() for word in
                                      ("changed", "replac", "verif", "hash", "integrity", "confirmation")), True)
    assert state() == registered
    good.write_bytes(before_replace)

    # Seed only a conventional filename in a synthetic discovery directory.
    # This fake is safe to execute but should not run until expressly trusted.
    found = engines / "catalog" / "ReCaver-nightly"
    found.parent.mkdir()
    called = work / "untrusted-discovery-called"
    env["DOT_DISCOVERY_CALLED"] = str(called)
    found.write_text(before_replace.decode().replace(
        "if [", ': > "$DOT_DISCOVERY_CALLED"\nif [', 1), encoding="utf-8")
    found.chmod(0o700)
    env["RECAVER_HOME"] = str(found.parent)
    good.rename(parked)
    call("smoke", ok=False)
    check("file at conventional name did not substitute for a missing registered engine",
          not called.exists(), True)
    assert state() == registered
    parked.rename(good)
    env.pop("RECAVER_HOME")

    package = work / "managed-fixture.apk"
    with zipfile.ZipFile(package, "w") as bundle:
        bundle.writestr("assets/resources/menu.scene", b"managed menu")
        bundle.writestr("assets/resources/gamedata.gdata", b"managed data")
    call("import", str(package), ok=True)
    current = state()
    selected = Path(current["assets"])
    assert selected.is_relative_to(work)
    document = selected / "gamedata.gdata"
    document.write_bytes(b"changed data")
    call("verify-assets", ok=False)
    assert state() == current
    document.write_bytes(b"managed data")
    call("verify-assets", ok=True)
    check("managed content mutation fails integrity; restore passes without reimport", True)
    check("unrelated save, log, mod and other profile bytes unchanged",
          all((root / n).read_bytes() == b for n, b in markers.items())
          and current["runtimes"] == registered["runtimes"]
          and current["profiles"] == registered["profiles"])
    print("SKIP native companion libraries, Legacy loader, standalone writable paths, and live GPUI")
    return bool(failures or (strict and gaps))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("launcher", type=Path)
    parser.add_argument("--require-reconciliation", action="store_true")
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("Linux baseline only. Native Windows requires a disposable test account.")
    with tempfile.TemporaryDirectory(prefix="wg02_manual_") as directory:
        sys.exit(run(args.launcher.resolve(strict=True), Path(directory).resolve(),
                     args.require_reconciliation))
