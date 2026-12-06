# ESP BCD/LOG + XML record parser fuzz

The opt-in target instruments the production pure validator, v1 and v2 record
codec, journal parser and CRC. It performs no disk or VSS I/O and grants no
record ownership, durability, rollback or publication authority.

`generate_corpus.py` independently encodes three synthetic seeds per version and refuses
to replace differing files. The harness checks raw inputs, then repairs only
CRC on exact single or double records (1024 bytes for v1, 1184 for v2) to reach semantic validation. Every accepted
record must serialize back to the exact bytes, with durability false.

```powershell
. ./scripts/Enter-MsvcEnvironment.ps1
cmake -S . -B out/build/esp-bcd-xml-fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DYTEC_BUILD_ESP_BCD_XML_LIBFUZZER=ON
cmake --build out/build/esp-bcd-xml-fuzz --target ytec-esp-bcd-xml-libfuzzer --parallel 2
python tests/EspBcdXmlFuzz/generate_corpus.py out/fuzz/esp-bcd-xml/corpus
$fuzzer='./out/build/esp-bcd-xml-fuzz/tests/ytec-esp-bcd-xml-libfuzzer.exe'
$env:YTEC_ESP_BCD_XML_FUZZ_REQUIRE_VALID_SEED='1'
try {
  foreach($seed in Get-ChildItem out/fuzz/esp-bcd-xml/corpus/*.bin) {
    & $fuzzer -runs=1 $seed.FullName
    if($LASTEXITCODE -ne 0) { throw 'Invalid seed' }
  }
} finally {
  Remove-Item Env:YTEC_ESP_BCD_XML_FUZZ_REQUIRE_VALID_SEED
}
& $fuzzer out/fuzz/esp-bcd-xml/corpus '-artifact_prefix=out/fuzz/esp-bcd-xml/artifacts/' -max_total_time=60 -max_len=2368 -timeout=10 -rss_limit_mb=1024 -print_final_stats=1
if($LASTEXITCODE -ne 0) { throw 'Fuzz campaign failed' }
```

Native FAT32 files, same VSS generation, target metadata transaction and
standalone boot are separate checks.
