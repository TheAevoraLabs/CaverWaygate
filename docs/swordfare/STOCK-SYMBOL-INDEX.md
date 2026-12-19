# Stock ARM64 symbol index

Swordfare identifies the original ELF, not a ReCaver binary or an SDK
build. The current input is Swordigo 1.4.13 build 49, little-endian ELF64
AArch64, GNU build ID `e873fdc863ac0e1f90db78fcc385f1168893a443`, SHA-256
`c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d`.

## Development only

Build preflight, then run the offline correlator with the retained
original ELF, its ARM64 IDA export, the ReCaver SDK, and optional existing
CaverEngine ABI-audit TSV:

```sh
cargo build --locked --manifest-path swordfare/preflight/Cargo.toml
python3 tools/swordfare-stock-research.py \
    --preflight swordfare/preflight/target/debug/swordfare-preflight \
    --elf "$STOCK_ELF" --ida "$IDA_ARM64" --sdk "$RECAVER_SDK" \
    --abi-audit "$CAVER_ENGINE/research/ABI Audit/results/symbols.tsv" \
    --output-dir "$RESEARCH_OUTPUT"
swordfare/preflight/target/debug/swordfare-preflight \
    --verify-stock-index "$STOCK_ELF" "$RESEARCH_OUTPUT/swordfare-stock-arm64-v1.idx"
install -m 644 "$RESEARCH_OUTPUT/swordfare-stock-arm64-v1.idx" \
    swordfare/preflight/generated/swordfare-stock-arm64-v1.idx
cargo build --release --locked --manifest-path swordfare/preflight/Cargo.toml
```

The SQLite and Markdown outputs retain the original dynamic inventory
(including imported, unusable and alias records), IDA function/edge
correlations and unresolved rows, SDK header provenance, and separate
reconstructed ABI comparisons. GNU versioned names are recorded from
readelf without changing original name keys. IDA-to-ELF evidence is tied
to the byte-identical reference ELF when that reference is present.
The checked-in runtime archive is generated; do not edit it by hand.
For a reproducibility check, generate it twice from the same ELF and
compare bytes. The research report also records the tool and input
digests; raw binary bytes and decompiled function bodies are not shipped.

## Distribution and runtime

The preflight binary embeds the compact versioned index at compile time.
Players do not need the SQLite database, IDA, Python, the SDK, or a
generation step. Preflight validates the stock ELF SHA-256 and build ID,
then checks the embedded archive's schema, architecture, fingerprint,
payload digest and typed export bounds. It hands a checked linker plan
to the runner. Missing or invalid index data fails the launch.

Stock JNI dispatch, typed mod relocations, and stock-handle and
default-scope dynamic lookups use actual rebased ELF exports from this
plan. Module-local/dependency symbols still use the existing guest linker.
An ambiguous stock name is not resolved arbitrarily. Data objects in a
readable executable segment remain data objects; they cannot be called
as code through a typed relocation. IDA-only and inferred names never
become exported runtime addresses. The C++ SDK declaration must still
match the binary ABI. Index presence is not a promise of public API
support, full Android dynamic-linker behavior, or arbitrary patching.

## Qualification

`swordfare/sre/test-stock-resolution-local.sh` calls stock
`Vector2::Rounded` using the recovered C++ SDK declaration (including the
indirect return ABI), directly relocates a typed RTTI data import, and looks
up the same function via stock-handle and default-scope dlsym. This
function was not on the former handwritten list. Gesty is the real
Kiwi regression fixture. A changed binary and cross-build index are
rejected. SDK docs and compatibility gates remain the public support
boundary.
