# 今後の製品方針 / Product roadmap

更新: 2026-11-13。本人の明示依頼を記録する。現行v2の必須機能と安全性・受入を先に完了し、
この文書だけで未実装機能を利用可能と案内しない。

## UIの再設計（現在の開発へ反映）

Workspace共有デザインカタログを参照し、Tsumugi Driveに適したUIを再考して実装する。
コピー元と上書き対象、安全確認、進捗・検証・結果の区別、日英の可読性を優先する。
採用理由と実画面の確認結果は `ui-design-direction-20261023.md` に記録する。
既存の確認手順を省略したり、見た目の変更だけで処理結果を成功へ変換しない。

## リリース可能な品質に到達した後: 定期イメージバックアップ

2026-10-23本人要望: Windowsの「バックアップと復元（Windows 7）」のように、利用者が
指定した間隔でイメージバックアップを自動実行できる機能を追加したい。クローンと修復に加え、
継続的なデータ保全を担う製品へ育てる方針。現時点では未実装であり、現行版の完成条件を
この追加機能へ差し替えない。実装時期は現行製品がリリース可能と判断できる品質に達した後とする。

実装前に決めること:

- 間隔・実行時刻・未実行分・スリープ/電源状態・競合処理の扱い。
- VSS snapshotとWriter検査、完全性検証、中断・失敗時の既存バックアップ保全。
- 保存先不在、容量不足、世代管理と削除対象の所有確認。無断で既存バックアップを消さない。
- 無人実行に必要な権限、暗号化鍵と資格情報の保管、実行ログと結果通知。
- 復元可能性の確認、復元練習の導線、Windows版/WinPE版との互換性と日英UI。
- 手動実行との同じ安全境界、試験用VMでの障害注入、複数実機での最終受入。

これは製品機能の開発方針であり、Codexの定期タスクやホストのスケジュールを登録する依頼ではない。

2026-11-13に本人がWindows上のスケジュール自動バックアップの希望を再確認した。
現行品質を先に仕上げる順序は維持し、無人実行・世代管理等の設計を固めてから実装する。

## 現在の予定機能をすべて完成した後: データ復旧

2026-11-13本人要望: 復旧天使やファイナルデータのような用途を想定した、
ファイルのデータ復旧機能を将来追加したい。対象にはHDD、SSD、USBメモリ、
USBカードリーダー経由のSDカード等を含める。比較製品のコード・画面・独自仕様を
模倣する依頼ではなく、削除・破損したファイル等を調べて別媒体へ取り出す用途の構想とする。

着手順序は、現行v2と定期自動バックアップを含む現在予定している機能の完成後。
今回のUI改修では復旧エンジン・追加の実ディスク読取り・書込みを実装しない。
現行の不良領域を扱う救出クローン／救出イメージとは別の製品機能であり、
削除ファイルや破損ファイルシステムの復元が既に可能と案内しない。

将来の設計では、対象ファイルシステム、復旧元の読み取り専用保全、合成イメージでの検証、
復旧先の別媒体への固定、SSDのTRIM等による限界、暗号化・物理故障時の対応範囲、
プレビューと復旧結果・完全性の区別、誤検出・容量・中断・日英案内を検討する。
対応範囲や復旧率は未決定であり、成功保証や提供時期は定めない。

## 実装済み機能との区別: イメージ圧縮

`.tsumugi`のZstandard自動圧縮は既存実装であり、新規の将来機能ではない。
Windows版の通常・縮小・救出イメージ作成経路が圧縮指定を使い、チャンク単位で
小さくならない場合は非圧縮に戻す。利用者向けの圧縮率選択は現行仕様に設けない。
容量の削減率は入力データ次第であり、圧縮の存在を全構成の製品受入合格と混同しない。

## English

The user requested a native UI redesign guided by the shared Y-TEC design atlas.
Preserve equivalent Japanese/English safety flows and distinguish the read-only
source, overwrite destination, execution, verification and final result.

After the current product reaches release-ready quality, add user-configured
periodic image backups, inspired by Windows Backup and Restore (Windows 7).
This is a future product feature, not an implemented capability or a replacement
for the current v2 acceptance requirements. Scheduling, unattended privileges,
VSS/verification, missing destinations, capacity, retention, encryption, recovery,
notifications and failure testing require design before implementation. No host
or Codex automation is being registered by recording this roadmap.

On 2026-11-13 the user reaffirmed scheduled Windows backups. After ALL currently
planned features, including scheduling, are complete, explore file-data recovery
for HDDs, SSDs, USB flash drives and SD cards accessed through card readers.
This is a future recovery-engine feature, distinct from existing rescue cloning
and rescue imaging. The named commercial products describe the intended use,
not permission to copy their code or interface. Read-only source preservation,
separate output media, supported filesystems, recovery limits, encryption,
interruption, integrity and bilingual guidance require design. No recovery rate
or delivery date is promised, and no new disk I/O is introduced by this record.

Zstandard compression of .tsumugi images already exists. The Windows exact,
shrink and rescue creation paths request automatic compression; chunks that do
not become smaller remain uncompressed. There is no user compression-level
setting in the current specification. Compression ratios depend on input data.
