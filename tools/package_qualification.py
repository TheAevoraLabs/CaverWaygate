#!/usr/bin/env python3
"""Build a private full Waygate installation ZIP, never a self-update package."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
RUNNER_NOTICES = {
    "Dynarmic": "LICENSE.txt", "fmt": "externals/fmt/LICENSE.rst",
    "MCL": "externals/mcl/LICENSE", "robin-map": "externals/robin-map/LICENSE",
    "biscuit": "externals/biscuit/LICENSE.md", "oaknut": "externals/oaknut/LICENSE",
    "Xbyak": "externals/xbyak/COPYRIGHT", "Zydis": "externals/zydis/LICENSE",
    "Zycore": "externals/zycore/LICENSE",
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def executable(path, windows):
    with path.open("rb") as stream:
        head = stream.read(4096)
    if windows:
        offset = int.from_bytes(head[60:64], "little")
        if head[:2] != b"MZ" or head[offset:offset+6] != b"PE\0\0d\x86":
            raise ValueError("Expected x64 PE")
    elif head[:6] != b"\x7fELF\x02\x01" or head[18:20] != b">\0":
        raise ValueError("Expected x64 ELF")


def archive(args):
    windows = args.platform == "windows-x86_64"
    names = {"waygate.exe" if windows else "waygate": args.launcher}
    if windows and args.runner:
        raise ValueError("Legacy runner is not supported on Windows")
    if not windows:
        if args.runner is None:
            raise ValueError("Full Linux package requires swordfare-runner")
        names["swordfare-runner"] = args.runner
    for path in names.values():
        executable(path, windows)
    version = subprocess.check_output(
        ["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip()
    # Windows has no executable runtime available on Linux: bind an explicit
    # Cargo output/PE inspection receipt to its exact binary, not a fabricated run.
    if windows:
        if not args.windows_receipt:
            raise ValueError("Windows requires a compile/link receipt")
        receipt = json.loads(args.windows_receipt.read_text())
        if receipt["sha256"] != digest(args.launcher):
            raise ValueError("Wrong Windows binary for receipt")
        meta = receipt["metadata"]
        qualification = "Cross-compiled and statically inspected; native Windows execution pending."
    else:
        meta = json.loads(subprocess.check_output([str(args.launcher.resolve()), "--version-json"], text=True))
        qualification = "Linux native version command verified; see separate runtime qualification evidence."
    import tomllib
    expected = tomllib.loads((ROOT / "Cargo.toml").read_text())["package"]["version"]
    release = int((ROOT / "release-build").read_text())
    target = "x86_64-pc-windows-msvc" if windows else "x86_64-unknown-linux-gnu"
    if (meta["version"], meta["build"], meta["target"], meta["legacySwordfare"]) != (
        expected, release, target, not windows
    ) or meta.get("product") != "waygate" or not isinstance(meta.get("absolute"), int) or meta["absolute"] <= 0:
        raise ValueError("Incorrect candidate identity")
    if not windows and release >= 7 and meta.get("swordfareRunnerSha256") != digest(args.runner):
        raise ValueError("Manual ZIP runner differs from the release executable's embedded runner")
    # The pinned dependency graph is unchanged since 0.2.1. Preserve the
    # verified notice bundle from the earlier full qualification package.
    with zipfile.ZipFile(args.prior_notices) as prior:
        notices = prior.read("LICENSE-ThirdParty.txt")
    notices = notices.replace(b"Waygate 0.2 candidate:", f"Waygate {expected}:".encode(), 1)
    docs = {"LICENSE-Waygate.txt": (ROOT / "LICENSE").read_bytes(), "LICENSE-ThirdParty.txt": notices}
    if not windows:
        docs["LICENSE-Swordfare-ThirdParty.txt"] = b"".join(
            ("\n===== " + label + " =====\n").encode() + (args.dynarmic / path).read_bytes() + b"\n"
            for label, path in RUNNER_NOTICES.items()
        )
        docs["LICENSE-Swordfare-ThirdParty.txt"] += (
            b"Runner uses system SDL3, mpg123, zlib, EGL/GLES, OpenAL and C/C++ runtime.\n"
        )
    docs["README.txt"] = (f"Waygate {expected} ({args.platform}) - PRIVATE QUALIFICATION\n"
                          "Extract into a new folder. Import your own compatible engine and assets.\n"
                          "No game assets, saves, mods, private keys or engine executables included.\n"
                          + ("Requires Windows 10/11, D3D11 and Visual C++ x64 runtime. Legacy unsupported.\n"
                             if windows else "Keep executable swordfare-runner beside waygate for Linux Legacy.\n"
                             "Legacy requires SDL3 3.2+, EGL/GLES1, OpenAL Soft, mpg123 and zlib.\n")
                          + qualification + "\n"
                          "Complete manual installation ZIP; automatic updates separately transport the embedded runner. ECHO guest plugin integration remains experimental.\n").encode()
    source = {"source_commit": version, "metadata": meta, "qualification": qualification,
              "sha256": {name: digest(path) for name,path in names.items()}}
    docs["SOURCE.txt"] = (json.dumps(source, indent=2, sort_keys=True)+"\n").encode()
    args.output.mkdir(parents=True, exist_ok=True)
    final = args.output / f"Waygate-{expected}-{args.platform}-qualification.zip"
    if final.exists():
        raise FileExistsError("Refusing to overwrite existing candidate")
    with tempfile.TemporaryDirectory(dir=args.output) as work:
        temp = Path(work) / final.name
        with zipfile.ZipFile(temp, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for name, path in names.items():
                entry = zipfile.ZipInfo(name, date_time=(1980,1,1,0,0,0))
                entry.compress_type = zipfile.ZIP_DEFLATED
                entry.create_system = 3
                entry.external_attr = 0o100755 << 16
                with path.open("rb") as inp, z.open(entry,"w") as out:
                    while chunk := inp.read(1<<20):
                        out.write(chunk)
            for name, content in docs.items():
                entry = zipfile.ZipInfo(name, date_time=(1980,1,1,0,0,0))
                entry.compress_type = zipfile.ZIP_DEFLATED
                entry.create_system = 3
                entry.external_attr = 0o100644 << 16
                z.writestr(entry,content)
        with zipfile.ZipFile(temp) as z:
            assert z.testzip() is None and set(z.namelist()) == set(names)|set(docs)
            for name, sha in source["sha256"].items():
                assert z.getinfo(name).external_attr >> 16 == 0o100755
                with z.open(name) as f:
                    assert hashlib.file_digest(f,"sha256").hexdigest() == sha
        os.link(temp,final)  # no overwrite even if a concurrent operator creates it
    print(json.dumps({"package":str(final),"size":final.stat().st_size,"package_sha256":digest(final),**source},indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform",choices=("linux-x86_64","windows-x86_64"),required=True)
    parser.add_argument("--launcher",type=Path,required=True)
    parser.add_argument("--runner",type=Path)
    parser.add_argument("--windows-receipt",type=Path)
    parser.add_argument("--prior-notices",type=Path,required=True)
    parser.add_argument("--dynarmic",type=Path,default=ROOT/"deps/dynarmic")
    parser.add_argument("--output",type=Path,required=True)
    archive(parser.parse_args())


if __name__ == "__main__":
    main()
