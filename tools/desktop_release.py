"""Desktop-only release ledger. All network writes require an explicit CLI flag."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import time
from urllib.request import build_opener
import zipfile

ROOT = Path(__file__).resolve().parents[1]
ANDROID = Path(os.environ.get("RECAVER_SOURCE", ROOT.parent / "CaverEngine")) / "tools/relaunch_update"
sys.path.insert(0, str(ANDROID))
from github_delivery import (API, PAGES, REPOSITORY, GitHubAssetRedirects, NoRedirects,
                             gh, github_release, verified_catalog, verify_apk_bytes)
from release import signed_envelope
from engine_identity import SUFFIX, verify_identity


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def inspect(path, spec, require_identity=False):
    require(0 < path.stat().st_size <= 384 << 20, "Invalid package size")
    name = "waygate" if spec["product"] == "waygate" else "ReCaver-" + spec["edition"]
    windows = spec["platform"] == "windows-x86_64"
    name += ".exe" if windows else ""
    required = {name}
    if windows and spec["product"] == "recaver":
        required |= {"SDL3.dll", "LICENSE-LLVM.txt"}
    with zipfile.ZipFile(path) as z:
        names = set(z.namelist())
        require(len(names) == len(z.infolist()) <= 20 and required <= names, "Missing or duplicate files")
        require(sum(f.file_size for f in z.infolist()) <= 768 << 20, "Package too large")
        for f in z.infolist():
            require(f.filename in required or (spec["product"]=="recaver" and f.filename==name+SUFFIX) or re.fullmatch(r"LICENSE[\w.-]*\.txt", f.filename),
                    "Unexpected file " + f.filename)
            require(f.file_size and (f.external_attr >> 16) & 0o170000 != 0o120000, "Empty file or link")
        with z.open(name) as f:
            head = f.read(4096)
            if windows:
                pe = int.from_bytes(head[60:64], "little")
                require(head[:2] == b"MZ" and head[pe:pe+6] == b"PE\0\0d\x86", "Expected x64 PE")
            else:
                require(head[:6] == b"\x7fELF\x02\x01" and head[18:20] == b">\0", "Expected x64 ELF")
        require(z.testzip() is None, "Bad ZIP CRC")
        if spec["product"]=="recaver":
            sidecar=name+SUFFIX
            if sidecar in names:
                companions={}
                if windows:
                    companions["sdl3.dll"]=hashlib.sha256(z.read("SDL3.dll")).hexdigest()
                verify_identity(z.read(sidecar),public(spec["channel"]),channel=spec["channel"],
                    platform="windows" if windows else "linux",architecture="x86_64",edition=spec["edition"],
                    release_build=spec["build"],executable_sha=hashlib.sha256(z.read(name)).hexdigest(),companions=companions)
            else:
                require(not require_identity,"New ReCaver packages require a signed engine identity sidecar")
    with path.open("rb") as f:
        return dict(sha256=hashlib.file_digest(f, "sha256").hexdigest(), size=path.stat().st_size)


def feed(c):
    return "/".join(c[k] for k in ("product", "channel", "platform", "edition"))


def public(channel):
    key = ANDROID / "trust" / (channel + ".pem")
    pin = subprocess.check_output(["openssl","rsa","-pubin","-in",str(key),"-RSAPublicKey_out",
                                   "-outform","DER"], stderr=subprocess.DEVNULL)
    require(pin == (ROOT / "assets/trust" / (channel + ".der")).read_bytes(), "Wrong desktop pin")
    return key


def deliver(args, c, envelope):
    tag = f"desktop-{c['product']}-{c['channel']}-{c['artifact']}"
    asset = c["sha256"] + ".zip"
    url = f"https://github.com/{REPOSITORY}/releases/download/{tag}/{asset}"
    key = public(c["channel"])
    require(json.loads(verified_catalog(envelope,key)) == c and c["expires"] > time.time(), "Invalid release")
    if args.action == "verify-live":
        with build_opener(NoRedirects()).open(f"{PAGES}/desktop/{feed(c)}/catalog", timeout=15) as response:
            require(response.read(8193) == envelope, "Pages differs from sealed catalog")
    else:
        require(args.approve_network_write, "Explicit --approve-network-write required")
    if args.action == "draft":
        require(c["sequence"] == c["artifact"] and not c["withdrawn"], "Draft original builds only")
        path = args.ledger.parent / asset
        require(inspect(path,c)["sha256"] == c["sha256"], "Changed package")
        if not github_release(tag,missing=True):
            flags = ["--prerelease"] if c["channel"] == "beta" else []
            gh("release","create",tag,"--repo",REPOSITORY,"--draft","--latest=false",
               "--title",tag,"--notes",f"{c['edition']} {c['version']} for {c['platform']}",*flags)
        release = github_release(tag)
        require(release["isDraft"], "Release already public")
        if not json.loads(gh("api",f"{API}/releases/{release['databaseId']}/assets")):
            gh("release","upload",tag,str(path),"--repo",REPOSITORY,timeout=300)
    if args.action == "promote":
        endpoint = f"{API}/contents/update/desktop/{feed(c)}/catalog"
        existing = gh("api",endpoint+"?ref=gh-pages",missing=True)
        change = dict(branch="gh-pages",message=f"Desktop {feed(c)} #{c['sequence']}",
                      content=base64.b64encode(envelope).decode())
        if existing:
            record=json.loads(existing)
            prior=base64.b64decode(record["content"])
            old=json.loads(verified_catalog(prior,key))
            require(feed(old)==feed(c) and (prior==envelope or old["sequence"]<c["sequence"])
                    and old["build"]<=c["build"] and old["artifact"]<=c["artifact"],"Live rollback")
            if prior==envelope:
                return
            change["sha"]=record["sha"]
    if not c["withdrawn"]:
        release=github_release(tag)
        assets=json.loads(gh("api",f"{API}/releases/{release['databaseId']}/assets"))
        require(len(assets)==1 and assets[0]["name"]==asset and assets[0]["size"]==c["size"]
                and assets[0].get("digest")=="sha256:"+c["sha256"],"Release asset mismatch")
        if args.action=="draft":
            return
        if release["isDraft"] and args.action=="promote":
            require(json.loads(gh("api",f"{API}/immutable-releases"))["enabled"],"Immutable releases required")
            gh("release","edit",tag,"--repo",REPOSITORY,"--draft=false","--latest=false")
        require(github_release(tag)["isImmutable"], "Expected immutable release")
        with build_opener(GitHubAssetRedirects()).open(url,timeout=30) as response:
            verify_apk_bytes(response,c["size"],c["sha256"])
    if args.action=="promote":
        gh("api","-X","PUT",endpoint,data=change)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action",choices="reserve package inspect seal draft promote renew withdraw verify-live".split())
    parser.add_argument("product",choices=["waygate","recaver"])
    parser.add_argument("--ledger",type=Path,required=True)
    parser.add_argument("--channel",choices=["stable","beta"],default="beta")
    parser.add_argument("--platform",choices=["windows-x86_64","linux-x86_64"])
    parser.add_argument("--edition",choices=["nightly","light","launcher"])
    parser.add_argument("--sequence",type=int)
    parser.add_argument("--build",type=int)
    parser.add_argument("--version")
    parser.add_argument("--files",type=Path,nargs="+")
    parser.add_argument("--key",type=Path)
    parser.add_argument("--approve-network-write",action="store_true")
    a=parser.parse_args()
    require(a.ledger.name=="desktop.sqlite","Use a separate desktop.sqlite ledger")
    a.ledger.parent.mkdir(parents=True,exist_ok=True,mode=0o700)
    with sqlite3.connect(a.ledger,timeout=30) as db:
        db.execute("PRAGMA synchronous=FULL")
        db.execute("BEGIN IMMEDIATE")
        db.execute("CREATE TABLE IF NOT EXISTS desktop(product TEXT,seq INTEGER,data TEXT,envelope BLOB,PRIMARY KEY(product,seq))")
        rows=db.execute("SELECT seq,data,envelope FROM desktop WHERE product=? ORDER BY seq",(a.product,)).fetchall()
        n=rows[-1][0]+1 if rows else 1
        if a.action=="reserve":
            require(a.platform and a.version and a.build and a.build>0 and a.edition and
                    ((a.product=="waygate")==(a.edition=="launcher")),"Specify platform, edition, version and build")
            if a.product=="waygate":
                require(re.fullmatch(r"\d+\.\d+\.\d+(?:[-+][\w.-]+)?",a.version),"Expected launcher semver")
            c=dict(schema="Waygate-Desktop/1",product=a.product,platform=a.platform,edition=a.edition,
                   channel=a.channel,version=a.version,build=a.build,sequence=n,artifact=n,withdrawn=False)
            for _,data,_ in rows:
                old=json.loads(data)
                if feed(old)==feed(c):
                    require(c["build"]>old["build"],"Build number must increase")
            db.execute("INSERT INTO desktop VALUES(?,?,?,NULL)",(a.product,n,json.dumps(c)))
        else:
            row=db.execute("SELECT data,envelope FROM desktop WHERE product=? AND seq=?",(a.product,a.sequence)).fetchone()
            require(row,"Unknown reservation")
            c,envelope=json.loads(row[0]),row[1]
            if a.action=="package":
                require(not envelope and a.files and "sha256" not in c,"Expected fresh reservation and --files")
                temp=a.ledger.parent / f".{a.product}-{a.sequence}.zip"
                with zipfile.ZipFile(temp,"w",compression=zipfile.ZIP_DEFLATED) as z:
                    for p in a.files:
                        z.write(p,p.name)
                c.update(inspect(temp,c,require_identity=True))
                temp.replace(a.ledger.parent/(c["sha256"]+".zip"))
            elif a.action=="inspect":
                require(inspect(a.ledger.parent/(c["sha256"]+".zip"),c)["sha256"]==c["sha256"],"Changed ZIP")
            elif a.action in ("seal","renew","withdraw"):
                require(a.key and "sha256" in c,"Packaged build and offline RSA key required")
                if a.action!="seal":
                    require(envelope and not c["withdrawn"],"Expected signed active build")
                    require(not any(seq>a.sequence and sig and feed(json.loads(data))==feed(c)
                                    for seq,data,sig in rows),"Use the latest sealed catalog")
                    c.update(sequence=n,withdrawn=a.action=="withdraw")
                    db.execute("INSERT INTO desktop VALUES(?,?,?,NULL)",(a.product,n,json.dumps(c)))
                else:
                    require(not envelope,"Already sealed")
                    require(inspect(a.ledger.parent/(c["sha256"]+".zip"),c)["sha256"]==c["sha256"],"Changed ZIP")
                c["expires"]=int(time.time())+28*86400
                payload=json.dumps(c,sort_keys=True,separators=(",",":")).encode()
                envelope=signed_envelope(payload,a.key).encode()
                require(verified_catalog(envelope,public(c["channel"]))==payload,"Signing key mismatch")
            else:
                require(envelope,"Seal first")
                deliver(a,c,envelope)
            db.execute("UPDATE desktop SET data=?,envelope=? WHERE product=? AND seq=?",
                       (json.dumps(c),envelope,a.product,c["sequence"]))
    print(json.dumps(c,indent=2))


if __name__=="__main__":
    main()
