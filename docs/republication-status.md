# 再公開の範囲 / Republication Scope

## 2026-12-06 · R145–R149

コピー先のEFIシステム区画（ESP）、Windows区画、Recovery区画を、計画した区画の識別子・範囲と実際のVolume GUIDで照合します。隔離VMでは、起動ファイルの更新途中で対象の識別を確認できなくなると追加の書込みが止まり、再マウント後に残ったファイルと処理記録を照合できることを確認しました。

R148のWindows 10試験では、BCDBootがVolume GUIDで指定した書込み先を受理せず、製品はRecoveryに起動ファイルを作る前に停止しました。R149はこのVMで別途生成したBCDを読み取り、Windowsの起動・休止復帰に使う3項目のパス修正を確認しました。正しい入力の組を受理し、逆順や別区画を含む9通りを拒否しました。開発元のR149ビルドではCTest 160件が合格しました。通常のGPTクローンは引き続き最初の書込み前に停止します。

The clone checks the target EFI system partition (ESP), Windows and Recovery against the planned partition identifiers and extents and their observed volume GUIDs. In isolated VM tests, losing target identity during a boot-file update stopped further writes. The remaining files and transaction records were checked after remounting the target.

In the R148 Windows 10 test, BCDBoot rejected a destination specified by volume GUID. The product stopped before creating boot files on Recovery. R149 verified three Windows boot and resume path changes by reading BCD stores generated separately in the VM. It accepted the expected pair and rejected nine invalid cases, including reversed inputs and incorrect partitions. All 160 CTest cases passed in the R149 development build. The standard GPT clone still stops before its first write.

## 2026-12-06 · R144

WindowsのGPTクローンでは、VSSで取得したコピー元の世代、対象ディスクの識別子、各区画の型・識別子・範囲を照合します。通常の操作は、対象への最初の書込み前に停止します。

- R144の隔離VM試験では、40 GiBの合成ディスクから48 GiBの仮想ディスクへ4区画をコピーし、BCDと関連ログの4ファイル、およびWindows側・Recovery側の回復設定XMLを確定しました。両XMLを対象から読み戻し、試験後にコピー元と対象の親ディスクを照合しました。
- コピー先だけでのWindows起動、WinREへの移行、Windowsへの復帰はR138で確認しました。R144の開発元Windowsビルドで非物理CTest 160件が合格し、関連5件はMSVC静的解析ビルドとAddressSanitizerビルドの両方で合格しました。
- 代表実機での受入試験、通常操作からのGPT書込み、正式バイナリの配布は引き続き準備中です。

The Windows GPT clone checks the VSS source generation, target disk identity and each planned partition’s type, identity and extent. The standard operation stops before the first target write.

- In the R144 isolated VM trial, four partitions were copied from a 40 GiB synthetic source to a 48 GiB virtual target. The trial committed four BCD store/log files and the recovery configuration XML on both Windows and Recovery. Both XML files were read back from the target, and the source and the target’s parent disk were checked after the trial.
- Target-only Windows boot, entry into WinRE and return to Windows were tested at R138. All 160 nonphysical CTest cases passed in the R144 development Windows build. Five related tests also passed in each of the MSVC static-analysis and AddressSanitizer builds.
- Representative hardware acceptance, writes through the standard GPT operation and official binary distribution remain pending.

## 2026-12-03 · `1.0.0-internal-beta-20261203`

このブランチでは、開発中のソース、合成テスト、日英の操作手順を公開します。開発元でこの版のWindows全体ビルドと非物理CTest 160件が通過しました。

- 合成VMでは、同じVSSスナップショット世代のWindows・回復領域を使う試験経路で、対象ディスク単独の起動、WinREへの移行、Windowsへの復帰を確認しました。
- その後、Recovery領域からESPの作業領域へBCDとログをコピーする処理を確認し、回復設定の編集入口を追加しました。この編集入口を含む新規クローンでの単独起動とWinRE往復は未確認です。
- 通常のGPTシステムクローンは対象書込み前に停止します。実機受入と正式バイナリの配布は保留中です。評価には消去可能な合成データを使ってください。

This branch contains the development source, synthetic tests, and operating manuals in Japanese and English. The Windows build and all 160 nonphysical CTest cases passed in the development checkout for this version.

- An earlier synthetic VM trial used Windows and recovery volumes from the same VSS snapshot set. The target booted independently, entered WinRE and returned to Windows.
- Later tests verified copying the BCD store and its logs from the recovery volume into an ESP staging area. The new recovery editing entry point still needs a fresh clone, target-only boot and WinRE round trip.
- The standard GPT system clone stops before writing to the target. Representative hardware acceptance and official binary distribution are pending. Use disposable synthetic data for evaluation.

## 2026-09-29 · 過去の公開記録 / Previous publication

確認日 / Checked: 2026-09-29

対象版 / Version: `1.0.0-internal-beta`

## 公開範囲 / Publication Scope

今回の再公開はソースと文書だけです。製品ZIPの一般配布は保留中です。代表実機の受入未完了を
変更せず、正式版1.0.0、実機安全性、OS互換性を新たに保証しません。
マニュアルは所有者が確認し、ソース・文書の公開を承認しています。

This is a source-and-document republication. General product-ZIP
distribution is on hold. Representative hardware acceptance remains incomplete;
this work does not declare stable 1.0.0, hardware safety or new OS compatibility.
The owner reviewed the manuals and approved source-and-document publication.

## 固定ソースと既存変更 / Pinned Source and Existing Work

現行Private正本から、Git履歴・旧成果物を持ち込まずに選択ソースを取り出しました。
元フォルダーの既存変更は保存し、英語UI・アイコン・関連テストは勝手に統合しません。
英語マニュアルだけは既存の文書草稿を別に確認して採用しています。画面名の英訳は
日本語UIの説明用です。一般製品公開前に、必要な英語UI変更の採否・検証を別途判断します。

Selected source is exported from the current private canonical without old Git
history or artifacts. Original changes are preserved. English UI, artwork and
related test changes are not silently merged. Only the existing English manual
draft is separately reviewed as documentation. Its translated screen names
describe the Japanese pinned UI. The bilingual UI work requires a separate
selection and validation decision before general product publication.

## 過去の失敗 / Historical Failures

初回の通常クローン実機試験は、データ複製と換装後起動に成功した一方、製品完了判定が
error 1168で失敗しました。修正版の同構成再試験まで合格扱いにしません。
局所テストの初期失敗名（`ytec-windows-resume-slot-platform-tests`等）も元の証跡を
保持しています。後続のPASSログだけから、初回失敗原因や解消を断定しません。
旧VirtualBoxの試験結果は履歴資料であり、現在のVMwareラボの合格と読み替えません。

The first hardware clone test copied data and booted after replacement, but its
product completion judgment failed with error 1168. The fixed path requires the
same-configuration retest. Earlier local failures, including
`ytec-windows-resume-slot-platform-tests`, remain preserved. Later PASS logs do
not establish the initial failure cause or resolution. Legacy VirtualBox results
are historical and are not new VMware-lab acceptance.

## 案内 / Links

- 紹介 / Product: <https://ytec.cloudfree.jp/forge/projects/tsumugi-drive/>
- ソース / Source: <https://github.com/ytec-forge-commits/ytec-disk-clone>
- 連絡 / Contact: <https://ytec.cloudfree.jp/forge/contact/>
