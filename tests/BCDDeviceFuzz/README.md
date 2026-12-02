# BCD device decoder fuzzing

This opt-in target instruments the production bounded device decoder and exact
logical partition-association check, plus its harness, with coverage and ASan.
It does not open a hive, disk or path, publish metadata, or grant recovery authority.
通常製品targetへのinstrumentationは追加しません。物理対象の証明・WinRE更新・起動試験とは別です。

From the repository root, use x64 MSVC 19.50+ with its libFuzzer/ASan components,
CMake, Ninja and PowerShell 7:

```powershell
. ./scripts/Enter-MsvcEnvironment.ps1
cmake -S . -B out/build/bcd-device-fuzzer -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DYTEC_BUILD_BCD_DEVICE_LIBFUZZER=ON
cmake --build out/build/bcd-device-fuzzer --target ytec-bcd-device-libfuzzer --parallel 2
```

Use a fresh ignored run directory and hash-verified copies of the seven independent
[native synthetic vectors](../TestData/BCDDevices/README.md). Preserve the tracked
hex seeds; libFuzzer may mutate the separate binary corpus directory.

```powershell
$run = Join-Path 'out/fuzz/bcd-device-v1' ([guid]::NewGuid().ToString('N'))
$corpus = New-Item -ItemType Directory -Path (Join-Path $run 'corpus')
$artifacts = New-Item -ItemType Directory -Path (Join-Path $run 'artifacts')
$manifest = Get-Content -Raw tests/TestData/BCDDevices/manifest.json | ConvertFrom-Json
foreach ($f in $manifest.Fixtures) {
    $hex = (Get-Content -Raw -LiteralPath "tests/TestData/BCDDevices/$($f.Name).hex") -replace '\s', ''
    $bytes = [Convert]::FromHexString($hex)
    $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
    if ($bytes.Length -ne $f.Bytes -or $hash -cne $f.SHA256) { throw 'Seed manifest mismatch' }
    [IO.File]::WriteAllBytes((Join-Path $corpus.FullName ($f.Name + '.bin')), $bytes)
}
$fuzzer = './out/build/bcd-device-fuzzer/tests/ytec-bcd-device-libfuzzer.exe'
# Run in a fresh shell without a pre-existing value for this test-only variable.
$env:YTEC_BCD_DEVICE_FUZZ_REQUIRE_VALID_SEED = '1'
try {
    foreach ($seed in Get-ChildItem -LiteralPath $corpus.FullName -File) {
        & $fuzzer -runs=1 -max_len=513 $seed.FullName
        if ($LASTEXITCODE -ne 0) { throw 'Native seed preflight failed' }
    }
} finally {
    Remove-Item Env:YTEC_BCD_DEVICE_FUZZ_REQUIRE_VALID_SEED
}
& $fuzzer $corpus.FullName "-artifact_prefix=$($artifacts.FullName)/" -max_total_time=120 -max_len=513 -timeout=10 -rss_limit_mb=1024 -print_final_stats=1 -seed=20261020
if ($LASTEXITCODE -ne 0) { throw 'BCD device fuzz campaign failed' }
```

Check logs, failure artifacts and the exit code. `compile_commands.json` must show
both `/fsanitize=fuzzer` and `/fsanitize=address` on **both** `bcd_device.cpp` and
`bcd_device_libfuzzer.cpp`. The CMake option defaults OFF. Strict preflight rejects
any nonempty native seed that the decoder fails to accept; remove that mode before
mutations. Accepted data must retain valid identity/path invariants and reject
changes to either logical disk/partition identifier. Registry-type negatives are
covered by the unit tests; this harness always supplies `REG_BINARY`.

v540 completed 5,483,097 mutations in 121 seconds after seven strict seed preflights,
with no crash, sanitizer report or failure artifact (peak RSS 506 MiB). Its evidence
script failed afterward because compile-database export had not been enabled.
v546 verified the existing Ninja graph and both instrumented units, exported the
database, and sealed the original run without rebuilding or changing its executable.
That evidence-processing failure is retained; no product defect was inferred from it.
This short campaign is separate from the image and WinRE-journal parser campaigns.
