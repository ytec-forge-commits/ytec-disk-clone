# WinRE BCD graph / stage planner fuzzing

製品の `registry_hive.cpp` と `bcd_device.cpp`、harness、エラー部品を直接
coverage＋ASan付きでコンパイルする、既定OFFの専用検査です。製品targetへ
instrumentationや実行時依存を追加しません。

不変snapshotだけを渡し、BCD参照グラフ、通常Windows／resumeの選択、準備コマンド計画、
生成済み設定の読戻しを検査します。パス版API、ファイル書込み、BCDEdit、journal、
registryロード、VM、物理ディスクは呼びません。物理所有権、WinRE登録、起動の受入とは別です。
Enabled source discoveryも同じ不変BCD bytesだけで検査します。XMLの結合wrapperは
この4実装単位のFuzz対象に含まず、Unit/ASanと保存済み合成native入力の別検査で扱います。

## 構築

MSVC 19.50以降と既存libFuzzer/ASan、CMake、Ninja、Pythonを使います。

```powershell
. ./scripts/Enter-MsvcEnvironment.ps1
cmake -S . -B out/build/bcd-graph-fuzzer -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DYTEC_BUILD_BCD_GRAPH_LIBFUZZER=ON
cmake --build out/build/bcd-graph-fuzzer --target ytec-bcd-graph-libfuzzer --parallel 2
```

`compile_commands.json` で上記4実装単位の全てに `/fsanitize=fuzzer` と
`/fsanitize=address` があることを確認します。製品libraryだけを非instrumentedで
リンクした検査を、この検査の代替にしないでください。

## 入力・事前検査

`prepare_corpus.py --mbr <retained-v392-hive> --gpt <retained-v600-hive> --output <fresh-local-run>`
で、照合済み合成ラボBCDから別の新規corpusを作ります。元の2ファイルは読み取り専用で扱い、
ハッシュ不一致・出力既存は拒否します。正本や実ユーザーのBCDを入力しません。
元の合成metadataはGitへ同梱せず、既存ローカルの検証記録とともに保全します。

先頭16byteはprofileと引数変異フラグ、残りは実REGF snapshotです。
profile 0/1はnative MBR/GPTの保持済み合成take、2/3は同幅UTF-16の
`.exe`→`.efi`置換でUEFIコード経路を通す派生seedです。後者をnative UEFI実行や
起動確認とは扱いません。native GPT seedでは生成済み全policyとresume参照も必須です。
profile 4はv966で保持したfresh BCDBootの合成MBR hiveです。通常Windowsとresumeの
deviceは正しい一方、resume filedeviceだけが省略された実例を使います。strict preflightは
この入力からの計画成功を要求し、まだ生成していない回復graphの検証成功は要求しません。
省略補完を含む19コマンドの計画では、追加操作が選択済みresumeへのfiledevice設定で、
設定値が独立確認済みWindows native volumeそのものであることを要求します。
既存16/18コマンドの条件と、存在する不正な参照を拒否する境界は維持します。
profile 5はactual main clone v978後に保全したnative合成MBR hive v979です。
元24KiBのSHA-256を固定照合してから新しいseedを作り、通常/recovery/optionsの
識別子と別区画の完全参照を使って、Enabled source discoveryと生成済みgraphの成功を要求します。
profile 0–3にもsource discovery成功を要求し、回復設定をまだ持たないfresh profile 4では拒否を要求します。
profile 6はv1037で同じVSS世代から保持した合成source BCDです。回復systemrootのREG_SZが
正確な`\windows`と2つのzero WCHARを持つnative表現を検査します。source discoveryは成功、
canonical target graph/preparedの検査は拒否を要求し、sourceだけの対応をtarget許容へ広げません。
source成功時にも独立した完全partition・回復GUIDの変更拒否を検査します。

新しいshellで `YTEC_BCD_GRAPH_FUZZ_REQUIRE_VALID_SEED=1` として各corpus seedを
`-runs=1` で単独実行し、全てexit 0を要求します。`negative/` のチェックサム破損・
誤った対象識別seedには非ゼロ終了を要求します。これはharness自身が無条件成功して
いないことの確認であり、予期したpreflight abortを製品crashと数えません。
negativeのartifact prefixは本campaignと区別し、いずれもローカルに保全します。

strict環境変数を解除した後、独立した書込み可能corpusとartifact先で実行します。

```powershell
& $fuzzer $corpus "-artifact_prefix=$artifacts/campaign-" -max_total_time=600 -max_len=16777232 -timeout=10 -rss_limit_mb=1024 -print_final_stats=1 -seed=20261021
```

成功入力についても、別partition／別optionsへの変更を拒否すること、準備済みresumeを
見落とさないこと、fresh GUID衝突を拒否すること、計画が有界で固定操作だけを含むことを
確認します。全graph・全継承設定・全OSを証明するものではありません。
終了code、ASan、timeout／OOM、campaign artifactを確認し、seed／実装／EXE／compile databaseの
ハッシュと件数・時間を記録します。Fuzz結果をファイル公開やWinRE起動成功へ流用しません。

This opt-in target compiles the real bounded graph/parser/planner/readback code
with coverage and ASan. It invokes only immutable-snapshot overloads. Six pinned
synthetic profiles, strict positive/negative preflights and accepted-input
invariants exercise both parsing and logical associations. Derived EFI paths
are parser fixtures, not native UEFI or boot acceptance. Preserve original local
inputs; mutate only the fresh corpus. Record terminal status and scope honestly.

## 2026-10-23 のsource systemroot表現対応検査

v1044は7正seed・意図した拒否2seedのstrict preflight後、独立corpusで121秒・17,343回、
exit0、最大RSS478MiB、campaign artifact0でした。実4単位のcoverage＋ASanを確認済みです。
元24KiBの合成source BCD、seed、実装、EXE、compile database、logのhashをローカルに保持します。
XML wrapper、VSS取得、物理所有権、製品接続や起動の証明ではありません。

The source-representation campaign passed seven positive and two deliberate
rejection preflights, then 17,343 runs in 121 seconds, exit0, peak RSS478MiB
and zero campaign artifacts. Source-only padded recovery systemroot acceptance
does not change canonical target validation. XML/native/VSS and boot checks
remain separate.

## 2026-10-23 のEnabled source discovery検査

v1000では6正seed・意図した拒否2seedのstrict preflightがPASS。
独立corpusで121秒・23,884回、exit 0、最大RSS 518 MiB、campaign artifact 0を確認しました。
実装4単位のcoverage＋ASan flags、元native hive、各seed、実装、EXE、compile databaseとlogの
hashを記録しました。既存の35,036回/225,797回と合算して今回の実行数とは扱いません。
source discoveryが返す通常/recovery参照と独立確認済み引数の一致、同じbytesのgraph再検証も要求します。
XML wrapper、VSS世代、実ファイル保持、物理所有権、native公開・起動はこのcampaignの範囲外です。

The updated campaign passed six positive and two deliberate rejection preflights,
then 23,884 runs in 121 seconds, exit 0, peak RSS 518 MiB and no campaign artifact.
It covers Enabled source discovery from immutable BCD bytes and its accepted-input
invariants. The XML coherence wrapper and native/VSS acquisition remain separate checks.

## 2026-10-23 のfresh resume省略対応検査

v974では新しい正seedが従来の16/18コマンド限定assertionを拒否することを再現しました。
19コマンドの厳密な操作・対象・値の条件を追加後、v975は正seed 5件と意図した拒否2件がPASS。
独立corpusで121秒・35,036回を正常終了し、最大RSS 480 MiB、campaign artifactゼロでした。
v981で実4実装単位のcoverage＋ASan flagsと実装・EXE・seed・compile databaseのhashを記録。
既存の601秒campaignを今回の変更後に再実行したとは扱いません。

The additional native fresh-BCD profile covers an omitted resume filedevice.
Five positive and two rejection preflights passed, followed by 35,036 runs in
121 seconds with exit 0 and no campaign artifact. This is scoped fuzz evidence,
not proof of native publication, WinRE enablement or boot.

## 2026-10-21 の限定検査

v730/v739: 601秒・225,797回、正常終了、campaign artifactゼロ、ASan異常なし。
最大RSS 502 MiB。v738では4つの正seedがexit 0、意図破損2seedがexit 77で
期待どおりに拒否された。v733で4実装単位のcoverage＋ASan flagsを確認し、
v731で再生成seedの同一性、v737で誤入力hashと出力既存の拒否を確認した。
この結果を全入力・全OS・実WinRE公開／起動の証明とは扱わない。

The scoped campaign completed 225,797 runs in 601 seconds with exit 0,
no campaign artifact or ASan finding, and 502 MiB peak RSS. Four positive
and two deliberate rejection preflights passed. Native publication and
WinRE boot remain separate acceptance work.
