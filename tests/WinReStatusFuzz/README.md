# REAgentC status parser fuzzing / WinRE状態パーサーのFuzz

The opt-in target compiles the production `reagentc_status.cpp` and harness with
MSVC libFuzzer and AddressSanitizer. It accepts at most 64 KiB of status capture;
the 65,537-byte maximum input also exercises rejection of oversized data.
It does not link native process, image-probe, registration or metadata-publication
backends. Parsing a status is not proof of physical identity, XML/BCD coherence,
WinRE bootability, or permission to mutate a target.

日本語・英語の状態行と文字コードの境界を検査する専用targetです。製品の有効化処理や
実WinRE起動を代替しません。通常の製品targetへFuzz計測を混入せず、既定はOFFです。

## Reproduce

Use the existing x64 MSVC 19.50+ environment with its ASan/libFuzzer components.
No project dependency is added. From the project root:

```powershell
. ./scripts/Enter-MsvcEnvironment.ps1
cmake -S . -B out/build/winre-status-fuzzer -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DYTEC_BUILD_WINRE_STATUS_LIBFUZZER=ON
cmake --build out/build/winre-status-fuzzer --target ytec-winre-status-libfuzzer --parallel 2
$runRoot = Join-Path $PWD ('out/fuzz/winre-status/' + [guid]::NewGuid().ToString('N'))
$corpus = Join-Path $runRoot 'corpus'
$artifacts = Join-Path $runRoot 'artifacts'
New-Item -ItemType Directory -Path $corpus,$artifacts | Out-Null
[Text.Encoding]::RegisterProvider([Text.CodePagesEncodingProvider]::Instance)
[IO.File]::WriteAllBytes((Join-Path $corpus 'enabled'),[Text.Encoding]::ASCII.GetBytes("Windows RE status: Enabled`r`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'disabled'),[Text.Encoding]::ASCII.GetBytes("Windows RE status: Disabled`r`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'jp-utf8'),[Text.Encoding]::UTF8.GetBytes("Windows RE の状態: Enabled`r`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'jp-utf16'),[Text.Encoding]::Unicode.GetBytes("Windows RE の状態: Disabled`r`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'jp-cp932'),[Text.Encoding]::GetEncoding(932).GetBytes("Windows RE の状態: Enabled`r`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'duplicate'),[Text.Encoding]::ASCII.GetBytes("Windows RE status: Enabled`nWindows RE status: Disabled`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'wrong-label'),[Text.Encoding]::ASCII.GetBytes("Windows RE location: Enabled`n"))
[IO.File]::WriteAllBytes((Join-Path $corpus 'truncated'),[byte[]]@(255,254,87,0,105))
[IO.File]::WriteAllBytes((Join-Path $corpus 'oversize'),[Text.Encoding]::ASCII.GetBytes(('x'*65537)))
$fuzzer = './out/build/winre-status-fuzzer/tests/ytec-winre-status-libfuzzer.exe'
& $fuzzer $corpus "-artifact_prefix=$artifacts/" -max_total_time=120 -max_len=65537 -timeout=10 -rss_limit_mb=1024 -print_final_stats=1 -seed=20261023
if ($LASTEXITCODE -ne 0) { throw 'Status parser fuzzing failed' }
```

Inspect the terminal log and artifacts as well as the exit code. Confirm both
`reagentc_status.cpp` in `ytec-winre-status-fuzz-codec` and the harness compile
with `/fsanitize=fuzzer` and `/fsanitize=address` in `compile_commands.json`.
The ordinary production copy remains uninstrumented in this configuration.

Unit tests independently check semantic Enabled/Disabled/unknown results,
UTF-8/UTF-16LE/CP932, duplicate lines, malformed values and capture bounds.
Fuzzing complements those tests; it does not establish native diagnostic or
product-clone acceptance and does not authorize REAgentC mutation commands.

## Recorded limited campaign (2026-10-23)

v829 completed 2,918,326 executions in 121 seconds, exit 0, peak RSS 517 MiB,
with no sanitizer report or crash artifact. Both parser and harness were checked
for fuzzer/address instrumentation. This is a short synthetic parser campaign,
not native REAgentC output or product WinRE acceptance.
