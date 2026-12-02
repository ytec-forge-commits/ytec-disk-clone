# Y-TEC Tsumugi Drive v2 要件トレーサビリティ

更新日: 2026-12-02

最上位仕様: `DiskClone_Development_Spec.md` v2.0

2026-12-02限定証跡: 合成VM専用の製品engineは同一active VSS世代の保持入力で
GPT 4区画をコピーし、targetのBCD/LOG四役とWinRE XMLを五役で確定した。
コピー先1ディスクのUEFI Windows起動、WinRE入場、Windows復帰もPASS。
別set拒否・故障時巻戻しは別試験で確認済み。ただしsourceの使用中`BCD.LOG`の
logical bytesは未比較であり、通常製品GPT入口のA1拒否を維持する。
合成VM専用経路は`finalizer_calls=0`の診断拒否で、CLN要件全体の完成判定、
一般向け製品保証、実機受入には昇格させない。直近の変更と検証範囲は[公開記録](republication-status.md)を参照。

## 1. 状態の意味

| 状態 | 意味 |
|---|---|
| 再利用 | 既存の安全部品と試験証跡をv2へ取り込める |
| 要拡張 | 基盤はあるがv2要件の追加が必要 |
| 要置換 | 現行製品経路がv2と矛盾し、入口・状態管理を置換する |
| 新規 | v2で新たに実装する |
| リリースゲート | 実装だけでなく所定のVM／実機／配布監査が必要 |

## 2. 要件マトリクス

| ID | 要件 | 主な境界 | 基線状態 | 必須検証 |
|---|---|---|---|---|
| EXE-001 | `OperationPlan → 再識別 → OK → 実行 → 検証 → Result` | OperationCore | 新規 | 状態遷移、例外、取消、commit合成試験 |
| EXE-002 | 予約ジョブ作成・一覧・自動実行・結果取込みを廃止 | WindowsApp／WinPEApp | 要置換 | 製品UI到達不能、旧コード参照0件 |
| EXE-003 | 公開`--job-*`を削除 | WinPEApp CLI | 要置換 | `--help`、引数拒否、媒体内バイナリ確認 |
| EXE-004 | 旧ジョブファイルを検索・読込・変換・変更・削除しない | 全製品入口 | 新規ゲート | 静的検索、監視フォルダー試験、ファイルHash不変 |
| EXE-005 | 1件だけの中断再開／破棄 | OperationCheckpoint | 新規 | 同一性、差替え、Snapshot失効、所有外ファイル保護 |
| SAFE-001 | コピー元ReaderとターゲットWriterの型分離 | DiskModel／CloneCore | 再利用 | 安全境界スクリプト、コードレビュー |
| SAFE-002 | 安定識別を実行直前・状態変更後に再検証 | DiskModel | 再利用・要拡張 | 番号交換、同型番、切断再接続、空シリアル |
| SAFE-003 | 全破壊操作を対象要約＋大文字`OK`で承認 | 共通UI／OperationCore | 要拡張 | クローン、復元、USB、起動修復のUI試験 |
| SAFE-004 | 全書込みをflush・読戻し検証 | CloneCore／MigrationEngine | 再利用 | 短いI/O、故障注入、読戻し不一致 |
| SAFE-005 | 未完了対象を完成状態へ戻さない | OperationCore | 再利用・要拡張 | 取消、例外、電断相当、commit前後 |
| SAFE-006 | Windows版とPE版で元ディスク無変更の意味を区別 | UI／ログ／Source Provider | 要拡張 | 文言、ハンドル監査、VM原本Hash |
| SAFE-007 | 自動スリープ防止、電源・バッテリー警告 | DeviceHealth／UI | 新規 | AC有無、49／50%、完了時解除 |
| SAFE-008 | 温度は表示・警告のみ、ターゲット健康異常は開始禁止 | DeviceHealth | 新規 | SMART／NVMeモック、取得不能表示 |
| CLN-001 | Windows上でシステムディスク直接クローン完結 | WindowsApp／VSS／CloneCore | 要置換 | VMでSnapshot時刻、原本Hash、対象単独起動 |
| CLN-002 | PEだけで直接クローン完結 | WinPEApp／OfflineSource | 要置換 | ジョブなしGPT／MBR／縮小／MBR→GPT |
| CLN-003 | RAW以外の既存基本ディスクもコピー先候補 | UI／Target Writer | 再利用・要拡張 | RAW、GPT、MBR、NTFS、exFAT、差替え |
| CLN-004 | 通常／縮小を自動推奨し手動上書き可能 | MigrationCore／UI | 再利用・要拡張 | 容量境界、推奨、禁止組合せ |
| CLN-005 | パーティション選択、Windows必須領域の強制選択 | Planning／UI | 新規 | Windows／データ専用／混在ディスク |
| CLN-006 | NTFS／exFAT／FAT32縮小、未対応FSは元サイズRAW | MigrationCore／Engine | 要拡張 | 混在FS、最小容量、Hash一致 |
| CLN-007 | 余剰を比例配分または未割当 | Layout Planner | 新規 | 最小値、丸め、複数区画、オーバーフロー |
| CLN-008 | MBR維持／MBR→GPTをWindows・PEの両方で実行 | MigrationEngine／BootRepair | 要拡張 | BIOS、UEFI、Secure Boot、WinRE |
| CLN-009 | 完了システムクローン先をoffline保持 | Target Writer／UI | 再利用・要拡張 | 再列挙、表示「検証完了・換装待ち」 |
| CLN-010 | USBメモリ除外、USB筐体の同一接続識別 | DiskModel | 新規 | 切断、ポート変更、シリアルなし、USBメモリ |
| IMG-001 | 単一`.tsumugi` v1 | ImageFormat | 新規 | Golden file、後方互換、不正入力 |
| IMG-002 | 通常／縮小／選択／暗号／欠損Mapを統合 | ImageFormat | 新規 | 全Feature組合せ、未知必須Flag |
| IMG-003 | `.dcimg`／`.dcmig`を正式版UIから開かない | WindowsApp／WinPEApp | 要置換 | ファイル選択Filter、CLI、媒体監査 |
| IMG-004 | NTFS／exFAT上の単一ファイル、FAT32分割なし | ImageFormat／UI | 新規 | 保存先FS判定、4GiB超、容量不足 |
| IMG-005 | Argon2id＋AES-256-GCM | CryptoProvider | 新規 | 公式Vector、Tag改ざん、Nonce、鍵消去 |
| IMG-006 | `.partial`完全検証後の回復可能置換 | File Backend | 再利用・要拡張 | 既存保持、同名、電断相当、空き容量 |
| IMG-007 | 作成は完全既定／高速任意、復元は常時完全検証 | ImageFormat／UI | 要拡張 | モード差、同一ハンドル、差替え |
| IMG-008 | ディスク全体／個別パーティション復元 | Restore Planner | Windows／PE製品VM受入済み | 全ディスク復元、Windows既存区画、WinPE未割当へのGPT 1entry追加、範囲外区画保持、選択ドリフトのI/O前拒否をNIC無効VMでPASS。MBR未割当VM、4Kn／実媒体は未完了 |
| IMG-009 | 稼働中システムディスク復元を拒否しPE再選択案内 | WindowsApp | 再利用・要置換 | ジョブ生成0件、対象不変 |
| IMG-010 | 同一物理ディスク保存はWindows詳細設定・対象外パーティションだけ | Image Writer／UI | 新規 | 全体選択拒否、PE拒否、保存先変更、警告 |
| RSC-001 | 標準読取りエラーは停止 | Source Provider | 再利用 | 故障注入、未commit |
| RSC-002 | 救出モードの有限前後・小ブロック再試行 | RescueEngine | Windows／PE合成・製品VM接続 | 再試行上限、進捗、取消、所有一時領域の書込み読戻し・封印・破棄を合成PASS。Windows／PEのlossless救出作成・復元をNIC無効VMでPASS。故障媒体／実媒体は未完了 |
| RSC-003 | 欠損をゼロ埋め＋Map化し「一部欠損」とする | RescueEngine／Result | Windows／PE合成・製品VM接続 | Bad range、試行証跡、専用結果、単一`.tsumugi`確定を合成PASS。lossless救出分類保持をVMでPASS。実故障媒体は未完了 |
| RSC-004 | システム救出はPE限定、縮小・変換禁止 | Planning | Windows／PE合成・製品VM接続 | Windowsのsystem拒否・事前保護済みdata限定、Windows／PEの512バイト論理セクター限定、Source最終再読込なしを合成PASS。PE救出作成・全ディスク／個別復元をVMでPASS。4Kn／実媒体は未完了 |
| BCD-001 | ディスク選択だけでWindows／ESP／方式を自動診断 | BootDiscovery | WinPE製品非物理接続済み | GPT／MBR、全Windows優先順または1件選択、候補不明拒否を合成PASS。VM／実媒体を残す |
| BCD-002 | BCD新規再構築の退避／ロールバック | BootRepair | WinPE製品非物理接続済み | UEFI／BIOS、固定BCDBoot `/c`、退避・読戻し・exact rollbackを合成PASS。実起動を残す |
| BCD-003 | ESP／システム領域の安全な新規作成 | BootRepair Planner／VDS Adapter | WinPE製品非物理接続済み | GPT 260 MiB ESP／MBR 100 MiB Active、追加確認、完全再識別、縮小失敗分類、raw cleanup、rollbackを合成PASS。実NTFS縮小を残す |
| BCD-004 | 第三者EFIローダー保持／削除選択 | BootDiscovery／UI／EfiDeleteTransaction | WinPE製品非物理接続済み | 保持既定、専用削除確認、immutable manifest、quarantine／rollback、未知EFI拒否を合成PASS。実ESP共存を残す |
| BCD-005 | このPC向けだけNVRAM修復 | BootRepair／NvramRepair | WinPE製品非物理接続済み | 他PCは不変、このPCの明示時だけexact ESPへ条件付き更新、BootOrder保持、rollbackを合成PASS。実firmwareを残す |
| BCD-006 | WinRE特定不能時は部分修復 | BootRepair／WinReRegistration | WinPE製品非物理接続済み | 署名済み診断、候補Hash・lock、再登録・再診断・rollback、特定不能時の通常起動のみ部分結果を合成PASS。実WinRE起動を残す |
| MED-001 | Microsoft媒体を製品・Repo・Webへ同梱しない | Packaging／MediaBuilder | 再利用 | Repo／ZIP／公開物監査 |
| MED-002 | 同意後に固定Microsoft公式URLから自動取得 | AdkAcquisition | 新規 | 同意なし通信0、URL、TLS、Redirect |
| MED-003 | Authenticode／版／SHA-256を検証 | AdkAcquisition | 要拡張 | 改ざん、版違い、署名者違い |
| MED-004 | quiet導入、Servicing、検証、アンインストール | AdkAcquisition | 新規 | ADKなしクリーンVM、再実行、失敗復旧 |
| MED-005 | 公式offline layout作成／利用 | AdkAcquisition | 新規 | オフラインVM、保持、Hash検査 |
| MED-006 | 4GiB FAT32＋残りNTFS／exFAT | MediaBuilder | 要置換 | 8／16GiB、BIOS／UEFI、USB Hash |
| MED-007 | 検証済み既存媒体をデータ保持更新 | MediaBuilder | 新規 | データ前後Hash、未知媒体拒否 |
| MED-008 | 起動USB全体を他の書込み先から除外 | DiskModel／PE | 新規 | Clone／Restore／Rescue候補0件 |
| MED-009 | 現PCの署名済みx64ストレージ／USBドライバーを収集・一覧表示し、他PC用メーカーINFを任意指定 | MediaBuilder／WindowsApp | native部品・現PC GUIをVM限定受入 | PnP／任意INFフォルダーをread-only列挙し、通常ファイル・amd64・カタログ署名・全体Hashを評価。immutable native注入・commit・再読込の旧版部品受入に加え、現行日英pickerはVMの自己所有ウィンドウ4条件で選択1件のtyped要求、子control境界、1024×600内の表示をPASS。IDを内容Hashへ拘束し、欠落・重複・内容変更・不完全検査を合成拒否。製品最終確認・admission・ISO/USB要求へ接続。GUI選択から実WIMまでの現行製品通し、メーカーINF実VM、完成媒体での認識・異常系は未完了 |
| UI-001 | 3～4段階ウィザード、日英UI | WindowsApp／WinPEApp | 新UI再受入中 | 旧Windows／WinPE・救出／復元VMの合格は履歴。v790でWindows日本語6画面のscrollと長文末尾を確認。既存英訳残り、異常文言、実行中状態とWinPE新UIの確認は未完了 |
| UI-002 | 1280×720、1024×600、125～200% DPI | UiSupport／WindowsApp | 新UI再受入中 | 旧構成の全DPI合格を新paneへ流用しない。v790は1024×600相当と拡大時のscroll/解除を確認。新構成の全サイズ・DPI・WinPE・実機matrixは未完了 |
| UI-003 | Tab／Enter／Esc／見えるFocus | UiSupport／WindowsApp | 新UI再受入中 | v790でShift+Tabの項目名付き自動reveal、Ctrl+PageDown、comboのEscを確認。旧Enter/navigation合格は履歴。pane通知を含む実処理・破壊操作のキーボード完走は未完了 |
| UI-004 | 短い日本語エラー＋Code＋次手＋詳細Copy | 共通Error UI | 要拡張 | 長いPowerShell／HRESULT／Stack抑制 |
| DAT-001 | EXE隣`data`だけへ設定・ログ保存 | PortableData | 要置換 | AppData書込み0、書込み不能時read-only |
| DAT-002 | ログ循環、秘密値・Path最小化 | PortableData | 要拡張 | 30日／200MiB／90日、Redaction |
| NET-001 | ADK取得と手動更新確認以外の通信なし | Network Adapter | 新規ゲート | API静的検査、通信キャプチャ |
| NET-002 | 更新確認は手動、固定Y-TEC HTTPS、表示のみ | UpdateCheck | 新規 | 起動時通信0、不正JSON、巨大応答 |
| LIC-001 | Zstd／LINE Seed／Argon2を固定しSBOM・通知一致 | Licensing | 要拡張 | Hash、版、License、配布内容 |
| LIC-002 | Visual Studio／MSVC使用資格を記録 | Release | リリースゲート | 使用資格、Toolchain、静的CRT証跡 |
| REL-001 | Win10 22H2＋Win11 25H2 x64 VM回帰 | Validation | リリースゲート | NICなし、直列、合成データ。24H2は将来の未検証回帰対象、26H1 Arm64は非対応 |
| REL-002 | 代表実機受入まで正式公開しない | Validation | リリースゲート | Clone／Shrink／PE／Image／USB |
| REL-003 | 開発版ソースと非物理証跡を公開GitHubへpush | Git／Release | リリースゲート | Apache-2.0、Clean tree、commit、remote確認、正式版との区別 |
| REL-004 | Y-TEC公式Portable ZIPは未署名、Y-TECサイトだけで公開 | Packaging／Web | リリースゲート | SHA-256、再DL一致、SmartScreen説明、第三者ビルドとの区別 |
| REL-005 | 同名v1 DOCXをv2へ再生成するまで正式配布しない | Documentation | リリースゲート | DOCX/PDF/Web/アプリ内文言の整合・表示確認 |

### 2026-10-14の追加受入（上表の履歴基線と区別）

| 対象 | 最新の確認 | 残る範囲 |
|---|---|---|
| Windows通常GPTデータクローン | 実mainの二段階確認・VSS・読戻し・終了と、4file一致・GUID更新・offlineをVM限定PASS（v133/v137） | システム移行・対象単独起動、MBR／変換／縮小と他の構成 |
| IMG-005／007／008のWindows通常暗号化GPTデータ経路 | 実mainの暗号化作成・完全検証・復元・構成情報更新・終了を補助操作なしでVM PASS（v204）。独立4file／geometry／GUID／offline（v206）、slot／snapshot／mount解放（v213）もPASS | 全組合せ、システム／PE／個別区画・異常系・実媒体を今回の限定受入で代替しない |
| 復元後の構成情報更新 | Windows永続、非永続、WinPE直接／永続のnative factoryへ接続。未確認拒否、失敗／例外の未完了扱い、再開時の検証済みprefix非再書込みを合成PASS。新接続のASan関連5件PASS（v224） | 新WinPE／個別経路のnative受入と配布物更新 |
| SAFE-001のwriter監査 | v225で現行検査を再実行 | owned WIM writerが未監査でFAIL。例外を一括追加せず個別監査する |

The dated additions above are limited acceptance evidence. They do not replace
the outstanding full specification, system boot, physical media or distribution
gates in the historical matrix.

### 2026-10-20の追加受入

| 対象 | 最新の確認 | 残る範囲 |
|---|---|---|
| CLN-001／BCD-002の限定経路 | 実VMで対象system／Windows filesystemのflushを製品finalizerへ追加。補助flushなしのnative実行（v312）、offline後の独立再open・元／先4file一致・退避の削除維持（v314）がPASS | 元v250全体はFAILのまま。fresh actual-mainシステムクローン全体、UEFI、全OS／全構成、実機は未完了 |
| 修復済みMBR対象の単独起動 | sourceなし、既存48GiB対象1台だけでWindows10 build19045が起動し、system／boot／signature／3区画と4fileのHashを独立確認（v320） | 低メモリ診断であり、標準構成のfresh製品クローン受入を代替しない |
| 新規通常MBRシステムクローン | actual-main v340で確認・VSS・読戻し・完了・正常終了、v351で独立再open／4file一致／対象offline、v355でsourceなし・RAM4GiB単独Windows起動が限定PASS | VM専用wrapperは配布EXEと同一binaryではない。WinREはsource Enabled→target DisabledでFAIL。全体受入は未完了 |
| WinRE native実行境界 | /enable・/disableの/targetは非対応。旧操作と先行/setreimageをnative子生成前に拒否し、/info診断のみ許可。不存在EXEでRED v367→GREEN v369、通常v370／解析v374／ASan v378は各141件PASS、独立review確認 | 暫定封じ込めでありWinRE修復の完成ではない。対象限定の正規手順とrollbackのnative受入が必要 |
| WinRE対象単独の診断修復 | 旧XMLを退避して公式online登録しv380 Enabled。再起動後v384で対象ID／回復BCD／元と同じWIM Hash／4file一致／alias解除後もEnabledを独立確認 | sourceを外した診断専用手順。Windows／PEのoffline製品経路へ未組込み。WinRE自体の実起動は未確認 |
| Offline WinRE登録の検証部品 | 所有/storeだけを変えるnative試作v392はalias解除後の参照を確認しlive BCD/XML不変。有界raw element readerのRED→GREEN、native8element v404、全通常v401／解析v402／ASan v403各141件PASS、独立review確認 | BCD作業copyと読取り部品の限定確認。device extent解釈、製品のBCD/XML transactionとWindows／PE接続、WinRE実起動は未完了 |
| Offline WinRE公開と復旧の診断試作 | v412意図故障後の旧BCD/XML復元をv414再onlineで確認。v415公開後v418対象単独boot Enabled。v422はsource-stale XMLからGUID／disk signatureを対象へ適応し、v425対象単独通常boot／Enabled／4file／WIM／SDI一致 | WIM配置はv380の診断修復後。path-based試作は製品transactionではなく、故障点は1地点のみ。fresh製品clone、電源断復旧、実際のWinRE起動は未確認。元OSのXML／4file不変を確認したがsource全体の無書込みは主張しない |
| BCD実objectの種別観測 | 明示GUIDと4-byte Typeの有界reader。合成256／257件・不正兄弟／型／path等v430、native13 objectと既知3種v431 PASS。全通常v432／解析v433／ASan v434各141件と独立review／安全境界等v435 PASS | 読取りだけの部品。Typeだけで通常WindowsとWinREを区別せず、Windows候補とdevice extentとの対応付け・公開transactionは別途実装する |
| WinRE XMLの対象更新 | 元の登録5項目を照合するmemory内XmlLite部品。RED v440→GREEN v441、悪入力／encoding／OEM保持／上限v442 PASS。native Win10 v444では独立XML木比較と元XML不変、v448で4file／Enabledを再確認。全通常v445／解析v446／ASan v447各141件、独立review／安全境界等v450 PASS | 登録済みXMLの変換だけ。未登録状態生成、対象diskとBCDの証明、handle保持公開／rollback／電源断復旧は未接続。ADK base内DLL存在は確認したが新APIのWinPE実行は未確認 |
| filesystem flushの失敗境界 | 追加回帰のRED（v310）→通常GREEN（v311/v313）、関連ASan PASS（v315）。各flush直前のtarget driftと不正device指定を拒否。全MSVC解析v329／全ASan v330とも141/141 PASS | 最終配布物・fresh製品クローンは継続 |
| WinRE BCD/XMLの組更新core | 永続prepare確認後にBCD→XML公開、preparedだけをXML→BCD復旧。v453 RED→454 GREEN、故障で検出した2件をv456修正。cache可視性と永続性を区別するRED v457→GREEN v458を含む14試験関数、全通常v459／解析v460／ASan v461各142件PASS、再review／安全境界等v463 PASS | 合成record storeによるorchestration試験。native保持sessionとの合成file試験は次行。永続journal・製品呼出し・native電源断／fresh製品clone／WinRE実起動は未完了。任意のclone内journalを復旧権限としない |
| WinRE metadataのnative保持session | 同一targetのVolume GUID／extent／stable identityと祖先・fileを保持。v470 RED→472 GREEN。cross-bindingのreview指摘をv481 RED→482 GREENで修正。Win10 NTFSの7groupで実移動／競合排除／flush／再open復旧／foreign／hardlink／reparse／identity拒否を確認。全通常v484／解析v485／ASan v486各142件、再review／安全境界v489確認 | 小さな合成fileとmemory record。永続journal、電源断、native途中故障matrix、別volume間、FAT32、WinPE／他OS、実BCD/XMLの意味検証と製品呼出しは未接続・未検証。VM fixture実行はhost142件に含まず、native VMのASan実行も未検証。旧mutator拒否は維持 |
| WinRE metadata記録codec | 内部v1固定384-byte記録とprepared＋同一plan terminalだけの有界journal parser。RED v493／495→GREEN v494／496の7group、全通常v500／解析v501／ASan v502各143件、独立review／安全境界等v503 PASS。v499の別coverage＋ASan Fuzzは12seed全受理後121秒・1,841,710回で異常なし | CRCは破損検出のみ。parseは永続性flag falseで復旧権限を与えない。native record store、trusted operationへの結合、電源断と製品WinRE受入は未完了。以前のimage parser Fuzzと別範囲 |
| WinRE同process所有native journal | 同保持contextで固定tx名へCREATE_NEW、prepared＋最大1terminal、file／実target volume flush後の別handle読戻し。RED v510→GREEN v512。実Win10 NTFS v514の12groupで4move前後のrollback、guard喪失、元なし復旧、一致／torn／foreign不採用、実DACL読取り拒否からの再証明を確認。全通常v519／解析v520／ASan v522各143件、独立review／安全境界等v521 PASS | 所有根拠は同processの作成・排他handle。再起動後のtrusted checkpoint認可は未実装。実短書込み／flush失敗、電源断、FAT32／別volume間／WinPE／他OS／native VM ASan、製品接続と実WinRE受入は残件。host全体テストとnative VM fixtureを分ける |
| BCD deviceと論理区画の対応 | 実WMI作成store v531／raw reader v532を独立oracleに、MBR全64-bit offsetと署名・GPT双方GUID・ramdisk parent/options/pathを型付き解釈。RED v535／536→GREEN v537／538の7group。実12KiB hive→production reader→decoder v543は6件全一致／元Hash不変。以前のstaged WinRE BCDの3参照もv549で一致。別Fuzz v540／証跡補完v546は7seed後121秒・5,483,097回で異常なし。全通常v541／解析v545／ASan v548各144件、独立review／安全境界等v547 PASS | Win10 19045で観測したraw profileのみ。文書化WMI enumとwire値を混同しない。論理一致はphysical authority／完全BCD graph／bootabilityを証明しない。製品呼出し、held targetへの結合、staged BCD/XML/WIM整合・fresh WinRE引継ぎ・実WinRE起動は残件。host144件と別VM専用fixture／native VM ASanを分ける |
| 同一snapshotのWinRE BCD明示参照 | 最大16MiBの1回読取りから3object role／13必須edgeを照合。未実装RED v555→GREEN v556。全edge欠落・scalar型／終端・optional破損・GPT／EFI path・fallbackを含む9groupへ補強。v557の実Microsoft生成保存BCDは参照全一致・64-bit期待offset変更拒否・前後Hash不変。最終通常v564／解析v562／ASan v563は各144件PASS、独立review確定問題なし、安全境界等v561 PASS | 明示subgraphだけで全inherit／boot manager／XML・WIM・SDI内容／physical authority／bootabilityを証明しない。実target保持・stage準備・組公開と製品接続は未完了。前回device-only Fuzzの対象外。host144件とnative VM fixture／native VM ASanを分ける |
| 保持BCDのmemory照合・stage更新方式 | 再openなしのpure APIとfile APIが同じ4096..16MiB上限・検証を共有。v576 RED→v578 GREEN、計11group。v580の保存native BCDをexact held handleから検証しoffset変更拒否・ID／Hash不変。通常v579／解析v581／ASan v583は各144 PASS、安全境界等v582 PASS。VM scratch v572／574ではmetadata-only no-delete保持下の同一file ID更新、20 command、最終read-only sealと13参照がPASS | metadata-only保持中の競合writer排除、全commandの個別読戻し、祖先／ACL／physical target保持、実Windows/WIM/SDI、永続公開／bootはscratch受入外。new APIのVM実行、graph Fuzz／新Security、製品finalizer接続は未完了 |
| 通常Windows／resume選択とWinRE stage plan | 同じbounded snapshotで一意loader／resume全区画・既知path、新GUID不在と新設inherit宛先roleを照合し固定16／18tailを構成。v588 RED→v589 GREEN、review指摘のinherit漏れはv591 RED→v592 GREEN。追加8group。v600は実production18tailのnative scratch実行、全終了0／同file ID、seal後pure13参照＋resume2参照読戻しがPASS | /store付与・署名・実target／volume／祖先／ACL保持・全設定再検証と永続組公開を担うproduction executorは未完了。fixture準備と実製品clone受入を分ける。実WIM／SDI・WinRE boot・全inherit／boot manager・新graph Fuzz／Securityは未確認 |
| WinRE XML/WIM/SDIの同一input保持 | 2026-10-23のv741未実装RED→v742 GREEN。nativeの固定3leafをreview済ID/全量SHAと照合して読み取り専用保持。Volume GUID/extent/target再識別、全祖先・同file ID/長さ/両時刻、bounded XML snapshotを確認。v744で16拒否条件とVM自身の実WIM/SDI/XMLを確認し独立hash全一致。通常v743/解析v745/ASan v745は各144件、安全境界/license/SBOM v746、独立reviewは確定指摘なし | NTFSのinput所有のみ。XML意味/GPT GUID解釈、WIM形式・起動性、同保持XML stageと組公開へのtransfer、FAT32、製品finalizer、fresh WinRE boot/return、restart認可は未完了。native VM fixtureはhost144件の対象外で、native VM ASanは未実施 |
| BCD論理識別からXML項目の構築 | v752で停止中Automation Win11の保存済みXMLとGPT CRC確認済情報をread-only照合し、literal GUIDはdisk GUID、offsetは回復区画先頭と一致。v753未実装RED→v754 GREENの2groupは非対称GUID/64bit offset/MBR unsigned署名/fallback/9拒否。v755は同production関数と実XMLの一致・disk/partition GUID取り違え拒否・独立literal読戻しを確認。全通常/解析/ASan v756は各144件、安全境界/license/SBOM v757、独立reviewは確定問題なし | 論理構築のみ。保存済みXMLは生成処理や現在のEnabled/bootの証拠でない。Win10のGPT受入、物理extentとの保持結合、XML stage/組公開/製品呼出しは未完了。実diskやXML由来の権限を生成しない |
| 保持実XMLからBCD/XMLの組更新へ接続 | v761未実装RED→v764正常組更新PASS。v770で実WIM/SDI保持のまま10拒否、実XML更新失敗から両roleの元object復旧、stage保持、durable rolled_back記録と正常commit・独立読戻しがPASS。通常v766/解析v768/ASan v769各144件、安全境界/license/SBOM、独立review確認。本人承認済み限定Security差分検査は実装5ファイルで報告対象0件 | NTFS native部品であり製品入口は未接続。FAT32、Win10 GPT製品受入、fresh cloneのWinRE有効化・実起動・復帰、restart認可/電源断、native VM ASanは未完了。Securityは検査時点の差分に限定し、後のtest再review修正や全製品へ結果を拡張しない |

The repaired MBR target booted with the source disconnected, and product-only
filesystem durability passed independent reopen. These are limited component and
repaired-target results; the original clone remains failed and a fresh complete
product system-clone acceptance is still required. A fresh normal MBR clone also
completed the actual-main-window flow and independent readback, then booted alone
with 4 GiB RAM. WinRE inheritance failed (Enabled source, Disabled target), so this
does not close whole-system acceptance. Unsupported native WinRE mutations are
temporarily refused before process creation; read-only diagnostics remain usable.

## 3. 現行基線から再利用できる証跡

2026-08-03時点で次の部品はVMまたは合成試験済みであり、v2へ移植後に再回帰する。

- GPT／MBR解析・生成、安定識別、対象Writer、全書込み読戻し、最終commit
- Windows SDK VSS Workflow、Writer監査、Snapshot Reader／Bitmap、cleanup
- 通常Zstandardチャンクと縮小WIMの作成・復元部品
- GPT／MBRクローン、VSS復元、MBR→GPTの対象単独起動証跡
- Microsoft署名済みBCDBootとBCD新規再構築トランザクション
- ADK／WinPE署名・版・更新診断、2011／2023 CA媒体生成
- LINE Seed JP埋込み、WinPE日本語GUI、USB安定識別と自動初期化部品

以下はv2で新たに合格させるまで未完了とする。

- Windows上のシステムディスク直接クローン完結
- ジョブなしのWinPE直接クローン／イメージ作成／復元
- `.tsumugi` v1のGolden／Fuzzは2026-08-28にPASS。正式OS VM／実媒体検証は継続
- 1件の中断再開、救出モード、自動BootDiscovery
- ADK公式取得／quiet導入／offline layout／アンインストール
- EXE隣`data`への完全移行と手動更新確認

## 4. リリース停止条件への対応

次を全て満たすまで`1.0.0`を正式公開しない。

- `EXE-002`～`EXE-004`が合格し、旧ジョブファイルが不変である。
- `CLN-001`と`CLN-002`が新しい直接製品経路で合格する。
- `IMG-001`～`IMG-009`の形式・暗号・復元安全試験が合格する。
- `MED-001`～`MED-008`がADK未導入クリーンVMと媒体試験で合格する。
- 全安全境界、静的解析、ASan、Fuzz、ライセンス、SBOM、Codex Security差分監査は
  2026-08-28に合格。以後の差分では再実行する。
- 正式OS VMマトリクス、UIマトリクス、代表実機受入が合格する。
- Portable ZIPと公開ページのSHA-256が一致する。

## WinRE enablement evidence: 2026-10-23

仕様v2 §5.2/§9.1のWinRE完了再検証に向け、登録先/WIM存在とEnabled/Disabled/unknownを
分離したtyped diagnosticを追加した。v821/v823で未実装/偽成功をREDと確認、v825でdiagnosticと
registrationのunitがGREEN。prior unknownは変更前に拒否、completeはEnabled、rollbackは
既存状態一致またはcloned-stale Disabledを要求する。native変異禁止guardは維持する。
v829の専用parser-only ASan/libFuzzerは2,918,326入力/121秒、報告/事故artifact0。
製品clone finalizerへの接続、fresh source無しEnabled、XML/BCD/WIM/SDI全整合、実WinRE起動復帰、
FAT32とtrusted restartの未完了ゲートは、このparser/registration契約の合格とは別に維持する。

The enablement status is now independent of registered-path and WIM availability.
Bounded semantic tests and a short instrumented parser-only fuzz campaign passed;
these results do not close native or product WinRE acceptance.

最終回帰: v830 normal144件/45.16秒、v831 analysis144件/42.53秒、v832 ASan144件/164.00秒、
全build/CTest PASS。安全境界/license/SBOM/diff PASS。native/VM/新Security scanは未実施。

## Online clone source WinRE preflight: 2026-10-23

通常online system cloneのVSS/target変更前に、current signed REAgentC /infoによる明示的なsource有効状態と、
実行中Windowsのsource NTFS exact extent/Volume GUID/stable identity/layoutの前後照合を製品へ接続した。
EnabledとDisabledを登録path/WIM存在から推測しない。unknown・foreign登録・layout/volume/system flag変化、
callback欠落/失敗/例外は変更前に拒否し、data cloneはskipする。finalizer callbackへsource観測を渡して
expected Windows offsetを固定し、reportへ点時観測を保持する。v835/v837/v842 semantic REDを経て修正した。

この接続はsource診断の製品化のみ。snapshot epoch/XMLとの結合、target recovery extentとXML/WIM/SDIの同一保持、
coherent stage/publication/terminal proof、FAT32耐久性、trusted restart、fresh cloneでsourceを外した
Enabled/実WinRE起動復帰は未完了。source receiptをtarget登録完了・bootability証拠には使用しない。

The controller now requires a bound read-only source observation before VSS or target mutation and passes
it to boot finalization. Target WinRE publication/enablement, snapshot binding, restart and boot acceptance
remain separate unfinished requirements. No unsupported REAgentC mutation command has been enabled.

v847回帰: normal/analysis/ASanの全build・CTest各145件PASS（41.85/39.00/166.39秒）。
安全境界/license3依存/SBOM/diff PASS、通常独立review2回で確定指摘なし。
実REAgentC/VM/fresh clone/新Security scanは未実施であり、native製品受入の代替にしない。

### Native source observation: v848–851

Win10 MBRの隔離VMで製品source preflightを実行し、明示EnabledとWindows/recovery offset、
layout変更・data sourceの拒否を確認した。元XMLと合成4fileは不変、target offline/VSS0、soft stop/list0。
署名/REAgentC/volume/inventoryの実経路は確認できたが、Win11/GPT・native Disabled・source snapshotと
metadataの結合・target coherent publication/Enabled/WinRE実起動復帰は別ゲートとして未完了を維持する。
新diagnosticはopt-inでhost CTest登録なし。/analyze/ASan buildと関連host3suite PASS、VMは通常static版。
Native VM ASanや新Security scanを実施したとは扱わない。製品実装はv847からhash不変。

### Native cloned-target preparation: v852–861

Enabled-source exact-layout NTFS用のprepare入口を追加。source/target分離・offset/path・3volume引数を
I/O前に検査し、固定XML/WIM/SDI/BCDをbounded read-only review後、既存native保持APIで正確な
identity/hashを再取得する。held snapshotから旧XMLを解釈し、payload/ancestor/physical holdを
BCD/XML publication contextへ継承する。入口自身はlive更新・journal・登録・restart権限を与えない。

unitの12拒否と独立guard到達、VMの実XML/WIM/SDIを使った保持・途中失敗rollback・正常commit・
terminal record・独立読戻しがPASS。通常/analysis/ASanの全146件PASS、VMはnormal static版。
fixtureのsource観測は合成policyであり、製品source VSS binding、main clone finalizer接続、
Disabled保持、FAT32、trusted restart、source無しEnabled/実WinRE boot-returnの受入は未完了。

The native preparation entry and fixture publication passed; source snapshot ownership and complete product
WinRE finalization remain separate open requirements. No new Security scan or native ASan run was performed.

### Reviewed target layout bridge: v862–871

pure builderでMBR署名/full64-bit offsetとGPT disk/partition GUIDをreviewed targetから区別して導出。
固定BCD parentとexact Windows/recovery root、Windows fallbackを選び、27種類のforeign/曖昧/不正入力を拒否。
新native入口はbuilder成功時だけ既存保持prepareへ入り、独立guardをnative I/O前に要求する。
独立通常reviewで検出したMBR追加Activeの拒否漏れはsemantic REDで再現して修正し、再reviewで確認済み。
FAT32 ESPは正直にFAT32と表現するため、現在のNTFS native backendでは受入しない。
main clone finalizerへの接続、source VSS、publication terminal proofによる完了判定、FAT32 backend、
Disabled/再配置/縮小の明示policy、trusted restart、fresh Enabled/WinRE実起動復帰は未完了。

The reviewed-layout bridge and native preparation entry do not themselves grant snapshot, publication,
restart or boot authority. Main product completion and full native acceptance remain open.

v871: normal/analysis/ASanの全build・CTest各146件PASS（43.91/40.30/165.87秒）。
安全境界/license/SBOM/diff検査PASS、通常独立review指摘は再現テストを経て修正・再確認。
この結果はhost上の部品試験であり、新入口を使う実製品clone/WinRE有効化・起動受入ではない。

### Native target-selection adapter: v872–884

実physical target/layoutをread-onlyで前後照合し、選択target root handleの非reparse/serial/canonical GUIDと
fresh IDsから既存保持prepareへ進む入口を追加。guard前の不正selection5拒否とguard前I/O禁止をunit確認。
通常reviewで検出した末尾区切り48/49文字の正常root拒否はsemantic RED→修正し、別volume/alias/childは拒否。
isolated VM14の既存実copy targetで最新v880 probe PASS、live BCD/XML不変、source XML/corpus4file不変、
source Enabled、target offline、VSS0、soft shutdown/list0を確認した。新probeはopt-in、host CTest未登録。
main製品の完了判定、source snapshot結合、FAT32、restartとfresh Enabled/実boot-returnのゲートは未完了。

Actual native preparation on the existing owned synthetic clone target passed. Main product completion,
snapshot ownership, publication, native ASan and fresh WinRE boot/return remain separate open requirements.

v884: normal/analysis/ASan全build・CTest各146件PASS（46.12/40.47/169.87秒）。
opt-in native probeはanalysis/ASanでもcompile済み、実VMはnormal static版。
安全境界/license/SBOM/diff PASS、新Security scanはNOT RUN、正式配布READYへは進めない。

### Product finalizer and typed completion: v885–899

Enabled/exact-layout NTFS source観測を共通boot finalizerとnative metadata publicationへ接続した。
BCD/XML committed/prepared/replacement/terminal proofと署名/fresh BCD、target再識別/layout、mount解放を
online direct cloneの型付き最終reportへ引き継ぎ、欠ける場合はtarget offlineのまま完了を拒否する。
回復volume未出現だけguard付きbounded retry、曖昧/非NTFSはmount/BCDBoot前に拒否。
通常reviewのDisabled事後失敗はsemantic RED後、VSS/書込み前Unsupported拒否へ修正して再確認。
これはDisabled保持backendの代替ではなく暫定gateで、元の保持要件は未完了のまま維持する。

既存synthetic48GiB MBR clone targetで実native metadata commit/組読戻し/terminal recordがv893 PASS。
source XML/corpus4件不変、source Enabled、target offline、VSS0、soft shutdown/list0を確認。
fresh main clone/combined BCDBoot finalizer/target Enabled/WinRE boot-return、source snapshot、FAT32、
再配置/縮小、trusted restart、native VM ASan、新Security監査はこの合格の範囲外。

Native publication is connected to typed product completion, but the dedicated-VM run exercised that native
metadata component on an existing clone target. Full fresh product and WinRE boot acceptance remain open.

v899: normal/analysis/ASan全build・CTest各146件PASS（42.55/37.23/179.16秒）。
opt-in native diagnosticは各構成でcompile、VM実行はnormal static版だけ。
安全境界/license3依存/SBOM/diff PASS。新Security scanはNOT RUN、goal active、complete=false。

### Same-set recovery source and volume binding: v900–912

workflowでproviderの順不同mappingをrequestの元Volume GUID順へ正規化し、ID/device/provider/timestampを
保持する。direct exact cloneはreader前に全件の元Volume対応を照合。逆順とforeign volumeはRED後修正済み。
GPT recovery/非Active MBR0x27は、exact Volume対応を要求してWindowsと同じsnapshot_partitionsへ入り、
mutable recovery bytesのphysical fallbackを撤去。native exact cloneだけmapperの回復含む選択を明示する。
MBR/GPTの未対応拒否と2領域snapshot planをparser経由でRED→GREEN、独立通常reviewも確認。
これは同一setで読む基盤であり、source Enabled観測とXML/WIM/SDI全内容のepoch/ownership照合、
fresh clone/target Enabled/boot-return、他のimage/shrink経路の同時受入の証明ではない。

v911実Win10 MBR VMでWindows/登録回復を含む3NTFS volumeを同一VSS setから読み、
backup_completeとcleanupまでPASS。source XML/corpus不変、Enabled、target offline、VSS0、
soft shutdown/list0を確認。native snapshot sector検査であり、payload全量epoch/boot受入ではない。

v912 normal/analysis/ASan全146件PASS（56.75/34.99/211.73秒）、各probe compileと実flags確認。
安全境界/license3依存/SBOM/diff PASS。native VM ASan/新Security scan/fresh main cloneはNOT RUN。

### Retained source Snapshot payload: v913–924

CLN-001 / CLN-008 / BCD-006: 同じactive VSS setのsource XML/WIM/SDI保持・全量hashと
XML元disk/64bit位置の検証をnative部品へ実装。世代の再query capabilityは同じowner thread/
callback内だけ有効。v920専用VMで既知3全量hash、owner拒否、callback外拒否、VSS cleanup PASS。
source XML/corpus不変、Enabled、target offline。通常/解析/ASan各146件PASS。
製品完了経路の接続、snapshot時点BCD/Enabled、fresh main clone/source無しWinRE boot-return、
Disabled、FAT32、再配置/縮小、trusted restartは未完了。部品試験を全製品受入に読み替えない。
新Security scan/native VM ASanはNOT RUN。証跡source-payload-v924-checkpoint.json。
### Product source ownership and content comparison: v925–928

CLN-001 / CLN-008 / BCD-006: online exact system cloneへactive source3file保持をtarget変更前に接続。
source disk/layout+generationを再確認し、engine/finalizer中も保持、途中の失効はoffline/完了拒否。
製品finalizerは内容summaryを必須とし、native targetの保持XML/WIM/SDI全3長さ/hashをstage前に比較。
4種類のsemantic REDと関連3suite GREEN（0.36秒）、通常独立reviewで確定指摘なし。
低位preparation-only診断は省略可能なsummaryを持つが、製品の完了条件を代替しない。
新接続のfresh native clone/WinRE実起動、snapshot時点BCD/Enabled、Disabled、FAT32、再配置/縮小、
trusted restart、native VM ASan/新Security scanは未完了。元の必須仕様・受入gateを維持する。
v932検証更新: 通常v929/解析v930/ASan v931の全build・各146CTestはPASS
（51.29/31.40/176.19秒）。source/target opt-in compile、実instrumentation、安全境界、license3、
SBOMとdiff/末尾空白もPASS。実native製品接続の受入を意味しない。goal active。
