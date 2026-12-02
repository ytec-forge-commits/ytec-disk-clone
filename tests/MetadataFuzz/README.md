# WinRE metadata record / journal parser fuzzing

This opt-in, in-memory target exercises the production v1 record and journal
parsers, canonical serializer, shared plan validator and CRC implementation.
It has no native file session, record store, disk I/O or recovery authority.
Passing this target does not establish journal durability or WinRE registration.

本targetはWinRE記録の有界パーサー専用です。任意の記録から復旧権限を得る処理や、
native永続化・電源断・製品経路を検証したものではありません。

## Wire format

All integers are little-endian. A record is exactly 384 bytes.

| Offset | Bytes | Field |
|---|---:|---|
| 0 | 8 | `YTWRMD01` |
| 8 | 4 | Version = 1 |
| 12 | 4 | Record length = 384 |
| 16 | 16 | Nonzero transaction ID |
| 32 | 4 | Prepared = 0, committed = 1, rolled back = 2 |
| 36 | 4 | Prior-file presence: bit 0 BCD, bit 1 XML |
| 40 | 8 | Reserved, zero |
| 48 | 80 | Prior BCD file, all zero if absent |
| 128 | 80 | Replacement BCD file |
| 208 | 80 | Prior XML file, all zero if absent |
| 288 | 80 | Replacement XML file |
| 368 | 12 | Reserved, zero |
| 380 | 4 | IEEE CRC-32 of bytes 0 through 379 |

Each 80-byte file entry contains a 64-bit volume serial, 16-byte file ID,
64-bit length, 64-bit last-write time, 64-bit change time and 32-byte SHA-256.
The shared plan validator enforces identity, length and distinct-object rules.
CRC detects corruption; it provides no authentication. Paths, credentials,
keys and runtime durability flags are never serialized.

A journal is either one prepared record (384 bytes), or a prepared record
followed by one committed/rolled-back record for the same immutable plan
(768 bytes). Any torn tail, extra record, changed plan or reversed sequence
fails closed. Parsing always returns `durability_verified=false`.
This is a new internal format; it does not migrate or reinterpret existing
OperationCore checkpoint formats or `.tsumugi` images.

## Reproduce

Use an x64 MSVC 19.50+ environment with its AddressSanitizer and libFuzzer
components installed, CMake and Ninja. From the repository root:

```powershell
. ./scripts/Enter-MsvcEnvironment.ps1
cmake -S . -B out/build/winre-metadata-fuzzer -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DYTEC_BUILD_WINRE_METADATA_LIBFUZZER=ON
cmake --build out/build/winre-metadata-fuzzer --target ytec-winre-metadata-libfuzzer --parallel 2
python tests/MetadataFuzz/generate_corpus.py
```

The generator uses only Python's standard `struct`/`zlib` implementations.
It verifies or creates the twelve canonical hex fixtures and raw-byte SHA-256
manifest, refusing to overwrite differing fixtures. Decode copies into a fresh
ignored run directory, preserving the tracked seeds:

```powershell
$runRoot = Join-Path 'out/fuzz/winre-metadata-v1' ([guid]::NewGuid().ToString('N'))
$corpus = New-Item -ItemType Directory -Path (Join-Path $runRoot 'corpus')
$artifacts = New-Item -ItemType Directory -Path (Join-Path $runRoot 'artifacts')
foreach ($fixture in Get-ChildItem tests/MetadataFuzz/Corpus/*.hex) {
    $hex = (Get-Content -LiteralPath $fixture.FullName -Raw) -replace '\s', ''
    [IO.File]::WriteAllBytes((Join-Path $corpus.FullName ($fixture.BaseName + '.bin')), [Convert]::FromHexString($hex))
}
$fuzzer = './out/build/winre-metadata-fuzzer/tests/ytec-winre-metadata-libfuzzer.exe'
# In a fresh shell without a pre-existing value for this test-only variable:
$env:YTEC_METADATA_FUZZ_REQUIRE_VALID_SEED = '1'
try {
    foreach ($seed in Get-ChildItem -LiteralPath $corpus.FullName -File) {
        & $fuzzer -runs=1 $seed.FullName
        if ($LASTEXITCODE -ne 0) { throw 'Canonical seed preflight failed' }
    }
} finally {
    Remove-Item Env:YTEC_METADATA_FUZZ_REQUIRE_VALID_SEED
}
& $fuzzer $corpus.FullName "-artifact_prefix=$($artifacts.FullName)/" -max_total_time=120 -max_len=1024 -timeout=10 -rss_limit_mb=1024 -print_final_stats=1 -seed=20261020
if ($LASTEXITCODE -ne 0) { throw 'Metadata fuzz campaign failed' }
```

Hex decoding above requires PowerShell 7. Review the final log for sanitizer
errors and inspect artifacts as well as the exit code. Check `compile_commands.json`
to confirm `/fsanitize=fuzzer` and `/fsanitize=address` on all four translation
units: record, transaction/validator, CRC and harness. The option defaults OFF
and does not instrument normal product targets.

The harness parses raw input first. For exactly 384/768 bytes, a second pass
repairs only CRC trailers to reach semantic validation; it never normalizes
magic, version, length, state or identities. Every accepted result must encode
back to the exact canonical record and carry no durability proof.

v499 ran 1,841,710 inputs in 121 seconds without crash or sanitizer report,
after all twelve raw seeds passed strict preflight. This short parser campaign
is separate from the historical image-format fuzz result and from native I/O.
