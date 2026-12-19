#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline correlator for stock ARM64 ELF, retained IDA and recovered SDK evidence."""
import argparse
import csv
import hashlib
import os
from pathlib import Path
import re
import sqlite3
import shutil
import subprocess
import tempfile

PREFIX = "swordfare-stock-arm64-v1"
ELF_COLUMNS = "table index name value size type binding visibility section runtime_export".split()
ID_TOKEN = re.compile(r"\b[A-Za-z_]\w*(?=\s*\()")
SYMBOL_LEAF = re.compile(r"(?:[A-Za-z_]\w*::)+([A-Za-z_]\w*)\(")
EVIDENCE_LINE = re.compile(r"^\s*(?!#|//|/\*|\*|if\b|else\b|for\b|while\b|return\b)")


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def rows(file, expected):
    reader = csv.DictReader(file, delimiter="\t", quoting=csv.QUOTE_NONE)
    if not reader.fieldnames or not set(expected).issubset(reader.fieldnames):
        raise ValueError(f"{file.name}: unexpected TSV columns {reader.fieldnames}")
    for row in reader:
        if None in row or any(row[key] is None for key in expected):
            raise ValueError(f"{file.name}:{reader.line_num}: malformed TSV row")
        yield row


def tsv(path, expected):
    with path.open(encoding="utf-8", errors="strict", newline="") as file:
        yield from rows(file, expected)


def unescape(name):
    return re.sub(r"\\([\\trn])", lambda m: dict(zip("\\trn", "\\\t\r\n"))[m[1]], name)


def hex_address(value):
    number = int(value, 16)
    if not 0 <= number <= 0x7fffffffffffffff:
        raise ValueError(f"address outside SQLite integer range: {value!r}")
    return number


SCHEMA = """
CREATE TABLE metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE source(id INTEGER PRIMARY KEY, kind TEXT NOT NULL, path TEXT NOT NULL, sha256 TEXT,
                    relation TEXT NOT NULL);
CREATE TABLE elf_symbol(source_id INTEGER REFERENCES source, table_name TEXT, symbol_index INTEGER,
                        name TEXT NOT NULL, value INTEGER NOT NULL, size INTEGER NOT NULL,
                        type TEXT, binding TEXT, visibility TEXT, section TEXT, runtime_export INTEGER,
                        PRIMARY KEY(table_name,symbol_index));
CREATE TABLE elf_versioned_name(source_id INTEGER REFERENCES source, symbol_index INTEGER PRIMARY KEY,
                                raw_name TEXT, versioned_name TEXT, version_index INTEGER);
CREATE TABLE ida_function(source_id INTEGER REFERENCES source, address INTEGER,name TEXT,
                          demangled TEXT, relative_file TEXT, callers INTEGER,callees INTEGER,strings INTEGER);
CREATE TABLE ida_edge(source_id INTEGER REFERENCES source, caller INTEGER,caller_name TEXT,
                      callee INTEGER,callee_name TEXT);
CREATE TABLE ida_failure(source_id INTEGER REFERENCES source, address INTEGER,name TEXT,demangled TEXT,reason TEXT);
CREATE TABLE abi_audit(source_id INTEGER REFERENCES source,name TEXT,demangled TEXT,category TEXT,status TEXT,
                       old_type TEXT,old_binding TEXT,old_visibility TEXT,old_value TEXT,old_size TEXT,
                       new_type TEXT,new_binding TEXT,new_visibility TEXT,new_value TEXT,new_size TEXT);
CREATE TABLE sdk_hint(source_id INTEGER REFERENCES source,line INTEGER,identifier TEXT,excerpt TEXT,
                     PRIMARY KEY(source_id,line,identifier));
CREATE INDEX symbol_name ON elf_symbol(name);
CREATE INDEX symbol_value ON elf_symbol(value);
CREATE INDEX ida_name ON ida_function(name);
CREATE INDEX ida_address ON ida_function(address);
CREATE INDEX edge_caller ON ida_edge(caller);
CREATE INDEX edge_callee ON ida_edge(callee);
CREATE INDEX abi_name ON abi_audit(name);
CREATE INDEX sdk_identifier ON sdk_hint(identifier);
CREATE VIEW runtime_export AS SELECT * FROM elf_symbol WHERE runtime_export=1;
CREATE VIEW runtime_alias AS SELECT value,COUNT(*) AS alias_count FROM runtime_export
  GROUP BY value HAVING COUNT(*)>1;
CREATE VIEW ida_elf_evidence AS
  SELECT e.table_name,e.symbol_index,e.name,e.value,i.address,i.demangled,i.relative_file,
  CASE WHEN e.value=i.address AND EXISTS(SELECT 1 FROM metadata WHERE key='ida_elf_relation'
        AND value='byte-identical') THEN 'name-and-address-with-matching-reference'
       WHEN e.value=i.address THEN 'name-and-address-unverified-reference'
       ELSE 'name-only-address-differs' END AS confidence
  FROM elf_symbol e JOIN ida_function i ON i.name=e.name
  WHERE e.name<>'' AND e.value<>0;
CREATE VIEW ida_elf_unresolved AS SELECT e.* FROM elf_symbol e
  WHERE e.runtime_export=1 AND NOT EXISTS (SELECT 1 FROM ida_elf_evidence i
    WHERE i.table_name=e.table_name AND i.symbol_index=e.symbol_index
    AND i.confidence='name-and-address-with-matching-reference');
"""


def add_source(db, kind, path, relation, sha=None):
    return db.execute("INSERT INTO source(kind,path,sha256,relation) VALUES (?,?,?,?)",
                      (kind, os.fspath(path), sha, relation)).lastrowid


def put_elf(db, preflight, elf, sha, size):
    source = add_source(db, "stock-elf", elf, "authoritative supplied ELF", sha)
    with tempfile.TemporaryFile() as raw:
        subprocess.run([preflight, "--dump-stock-symbols", elf], stdout=raw, check=True)
        raw.seek(0)
        import io
        file = io.TextIOWrapper(raw, encoding="utf-8")
        metadata = file.readline().strip()
        if not metadata.startswith("# "):
            raise ValueError("missing preflight ELF metadata")
        fields = dict(field.split("=", 1) for field in metadata[2:].split())
        if fields.get("sha256") != sha or fields.get("bytes") != str(size):
            raise ValueError("preflight did not attest the supplied ELF")
        def items():
            for r in rows(file, ELF_COLUMNS):
                visible = int(r["runtime_export"])
                if visible not in (0, 1):
                    raise ValueError("invalid runtime_export flag")
                yield (source, r["table"], int(r["index"]), unescape(r["name"]),
                       hex_address(r["value"]), int(r["size"]), r["type"], r["binding"],
                       r["visibility"], r["section"], visible)
        db.executemany("INSERT INTO elf_symbol VALUES (?,?,?,?,?,?,?,?,?,?,?)", items())
    db.execute("INSERT INTO metadata VALUES ('elf_build_id',?)", (fields.get("build_id", "unknown"),))


def put_versions(db, elf):
    # GNU readelf renders GNU version metadata alongside .dynsym names.
    # Keep that display name distinct from the runtime lookup key.
    readelf = shutil.which("readelf")
    if not readelf:
        return
    version = subprocess.run([readelf, "--version"], check=True, capture_output=True,
                             encoding="utf-8").stdout.splitlines()
    if not version or "GNU readelf" not in version[0]:
        return
    src = add_source(db, "gnu-readelf", readelf, version[0], digest(Path(readelf)))
    rendered = subprocess.run([readelf, "--dyn-syms", "--wide", elf], check=True,
                              capture_output=True, encoding="utf-8",
                              env={**os.environ, "LC_ALL": "C"}).stdout
    known = {index: (name, value) for index, name, value in db.execute(
        "SELECT symbol_index,name,value FROM elf_symbol WHERE table_name='.dynsym'")}
    def items():
        for line in rendered.splitlines():
            match = re.match(r"^\s*(\d+):\s+([0-9a-fA-F]+)(?:\s+\S+){5}\s+(\S+?@\S+?)(?:\s+\((\d+)\))?\s*$", line)
            if not match:
                continue
            index, value, versioned, version_idx = match.groups()
            raw_name = versioned.split("@", 1)[0]
            if known.get(int(index)) == (raw_name, hex_address(value)):
                yield src, int(index), raw_name, versioned, int(version_idx) if version_idx else None
    db.executemany("INSERT INTO elf_versioned_name VALUES (?,?,?,?,?)", items())


def put_ida(db, folder, sha):
    related = folder / "arm64-v8a" / "libswordigo.so"
    relation = ("byte-identical" if digest(related) == sha else "different-reference-elf"
                ) if related.is_file() else "reference-elf-not-available"
    db.execute("INSERT INTO metadata VALUES ('ida_elf_relation',?)", (relation,))
    if related.is_file():
        add_source(db, "ida-reference-elf", related, relation, digest(related))
    for filename, table, fields, factory in [
        ("index.tsv", "ida_function", "address mangled demangled file callers callees strings",
         lambda r: (hex_address(r["address"]), r["mangled"], r["demangled"], r["file"],
                    int(r["callers"]), int(r["callees"]), int(r["strings"]))),
        ("callgraph.tsv", "ida_edge", "caller_address caller_name callee_address callee_name",
         lambda r: (hex_address(r["caller_address"]), r["caller_name"],
                    hex_address(r["callee_address"]), r["callee_name"])),
        ("failures.tsv", "ida_failure", "address mangled demangled reason",
         lambda r: (hex_address(r["address"]), r["mangled"], r["demangled"], r["reason"])),
    ]:
        path = folder / filename
        if table == "ida_failure" and not path.is_file():
            continue
        source = add_source(db, "ida-" + table.removeprefix("ida_"), path, relation, digest(path))
        fields = fields.split()
        marks = ",".join("?" for _ in range(len(fields) + 1))
        db.executemany(f"INSERT INTO {table} VALUES ({marks})",
                       ((source, *factory(r)) for r in tsv(path, fields)))


def put_sdk(db, root):
    include = root / "include" if (root / "include").is_dir() else root
    headers = sorted(path for path in include.rglob("*")
                     if path.is_file() and path.suffix in {".h", ".hpp", ".hh", ".hxx"})
    if not headers:
        raise ValueError(f"no SDK headers: {include}")
    needles = {match[1] for (name,) in db.execute("SELECT DISTINCT demangled FROM ida_function")
               if (match := SYMBOL_LEAF.search(name))}
    for path in headers:
        sha = digest(path)
        source = add_source(db, "sdk-header", path, "lexical declaration candidates, not ABI proof", sha)
        def hints():
            with path.open(encoding="utf-8", errors="replace") as file:
                for line_number, line in enumerate(file, 1):
                    line = line.strip()
                    if not line or not EVIDENCE_LINE.match(line):
                        continue
                    for token in sorted(set(ID_TOKEN.findall(line)) & needles):
                        yield source, line_number, token, line[:400]
        db.executemany("INSERT INTO sdk_hint VALUES (?,?,?,?)", hints())


def put_abi(db, path):
    path = path / "symbols.tsv" if path.is_dir() else path
    source = add_source(db, "recovered-abi-audit", path, "external comparison; exact-name correlation only",
                        digest(path))
    fields = ("name demangled group status old_type old_bind old_vis old_v old_z "
              "new_type new_bind new_vis new_v new_z").split()
    db.executemany("INSERT INTO abi_audit VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                   ((source, *(r[key] for key in fields)) for r in tsv(path, fields)))


def report(db, sha, size, index_hash):
    counts = {}
    for table in ("elf_symbol", "elf_versioned_name", "runtime_export", "runtime_alias", "ida_function", "ida_edge",
                  "ida_failure", "ida_elf_unresolved", "sdk_hint", "abi_audit"):
        counts[table], = db.execute(f"SELECT count(*) FROM {table}").fetchone()
    values = dict(db.execute("SELECT key,value FROM metadata"))
    lines = [
        "# Swordfare stock ARM64 symbol research",
        "", f"- Stock ELF SHA-256: `{sha}`", f"- Stock ELF bytes: {size:,}",
        f"- ELF build ID: `{values['elf_build_id']}`",
        f"- Runtime index SHA-256: `{index_hash}`",
        f"- IDA reference relation: **{values['ida_elf_relation']}**",
        "", "The runtime index is generated solely by preflight from the stock ELF. The SQLite",
        "database is offline research metadata; it contains no ELF bytes or decompiled bodies.",
        "Runtime export classification comes from preflight, not matching IDA or SDK names.",
        "An unresolved runtime export means no verified exact IDA name-and-address pair; it is",
        "not proof of a missing implementation. ABI rows and SDK header tokens do not prove",
        "layouts, calling conventions, or safe runtime use.", "",
        "| Inventory | Rows |", "|---|---:|",
        *[f"| {name.replace('_', ' ')} | {count:,} |" for name, count in counts.items()],
        "", "## ELF inventory by symbol table, type, binding, visibility",
        "", "Codes below are raw ELF values from preflight.", "",
        "| Table | Type | Binding | Visibility | Total | Runtime exports |",
        "|---|---|---|---|---:|---:|",
    ]
    for row in db.execute("SELECT table_name,type,binding,visibility,count(*),sum(runtime_export) "
                          "FROM elf_symbol GROUP BY 1,2,3,4 ORDER BY 1,2,3,4"):
        lines.append("| " + " | ".join(str(value) for value in row) + " |")
    lines.extend(["", "## Evidence sources", ""])
    for kind, path, source_sha, relation in db.execute(
            "SELECT kind,path,sha256,relation FROM source WHERE kind!='sdk-header' ORDER BY id"):
        lines.append(f"- {kind}: `{path}`; SHA-256 `{source_sha}`; {relation}.")
    headers, = db.execute("SELECT count(*) FROM source WHERE kind='sdk-header'").fetchone()
    lines.extend([f"- SDK: {headers:,} header files with per-file path and SHA-256 in SQLite.",
                  "", "Query `runtime_alias` for same-address exports and join on `value` to",
                  "`runtime_export` for the exact aliases. `ida_elf_evidence` preserves confidence;",
                  "`ida_edge` deliberately retains targets absent from `ida_function`."])
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("preflight", "elf", "ida", "sdk", "output-dir"):
        parser.add_argument("--" + flag, type=Path, required=True)
    parser.add_argument("--abi-audit", type=Path)
    args = parser.parse_args()
    preflight = args.preflight.resolve(strict=True)
    elf = args.elf.resolve(strict=True)
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    names = [PREFIX + ext for ext in (".idx", ".sqlite", ".md")]
    sha, size = digest(elf), elf.stat().st_size
    with tempfile.TemporaryDirectory(prefix=".swordfare-research-", dir=output) as temporary:
        index, sqlite, markdown = (Path(temporary) / name for name in names)
        with index.open("wb") as file:
            subprocess.run([preflight, "--write-stock-index", elf], stdout=file, check=True)
        if index.stat().st_size == 0:
            raise ValueError("preflight produced an empty runtime index")
        with sqlite3.connect(sqlite) as db:
            db.executescript(SCHEMA)
            db.executemany("INSERT INTO metadata VALUES (?,?)", [
                ("schema", PREFIX), ("elf_sha256", sha), ("elf_size", str(size)),
                ("runtime_index_sha256", digest(index)), ("preflight_path", str(preflight)),
                ("preflight_sha256", digest(preflight)),
            ])
            put_elf(db, preflight, elf, sha, size)
            put_versions(db, elf)
            put_ida(db, args.ida.resolve(strict=True), sha)
            put_sdk(db, args.sdk.resolve(strict=True))
            if args.abi_audit:
                put_abi(db, args.abi_audit.resolve(strict=True))
            if digest(elf) != sha or elf.stat().st_size != size:
                raise ValueError("stock ELF changed during generation")
            if db.execute("PRAGMA integrity_check").fetchone() != ("ok",):
                raise ValueError("SQLite integrity check failed")
            index_hash, = db.execute("SELECT value FROM metadata WHERE key='runtime_index_sha256'").fetchone()
            markdown.write_text(report(db, sha, size, index_hash), encoding="utf-8")
        db.close()
        for name in names:
            os.replace(Path(temporary) / name, output / name)
    for name in names:
        print(output / name)


if __name__ == "__main__":
    main()
