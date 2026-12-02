Y-TEC Tsumugi Drive 1.0.0-internal-beta 公開前検証候補
=====================================================

このパッケージは正式リリース前の候補です。全製品経路、正式OS VM、代表実機、
配布物監査が完了するまで、重要データや業務端末に使用しないでください。
本製品は会社・勤務先の社内ソフトではなく、Y-TEC名義で個人開発・公開する
オープンソースソフトウェアです。

このパッケージに含むもの:
  - Y-TECが作成したWindows x64実行ファイル
  - 説明文書
  - Apache License 2.0の製品LICENSE／NOTICE
  - 第三者通知とSPDX SBOM
  - SHA-256一覧

このパッケージに含まないもの:
  - Microsoft Windows PE、WIM、ISO、CAB
  - Windows ADK／WinPE Add-on本体
  - Microsoft製EXE／DLLの再配布物

Windows版:
  ytec-tsumugi-drive.exe

正式版の操作モデル:
  - Windows版は、その場でコピー元とコピー先を選んで直接クローンします。
  - PE版は、PE上だけでクローン、イメージ作成・復元、起動修復を完結します。
  - 正式イメージ形式は単一ファイル.tsumugi v1です。
  - 全破壊操作は対象要約と大文字「OK」を要求します。
  - 予約ジョブ、固定名自動検索、自動実行、結果取込みは使用しません。

レスキューISO／USB:
  - 製品ZIPへADK／WinPEを同梱しません。
  - この開発候補ではADKの自動取得・自動導入はまだ接続していません。
  - 不足時は画面の導入ガイドに従い、Microsoft公式ADK 10.1.26100.2454、
    同版WinPE Add-on、必須更新KB5101684を利用者が先に導入します。
  - 署名、版、SHA-256、必須更新を検証したローカルADKから媒体を作成します。
  - USBは8GiB以上、16GiB推奨です。
  - 既定では4GiB FAT32起動領域と残容量のNTFSデータ領域を作ります。

現在の開発候補には、共通安全基盤と一部の直接操作入口が実装されていますが、
通常／縮小／MBR→GPTの全組合せ、.tsumugiの物理Adapter、ADK自動導入、救出、
全UI／VM回帰は未完了です。ビルド成功や過去形式のVM成功だけで、正式版の
利用可能性を表明しません。

縮小移行の直接クローンには、対象内の一時WIMを使う経路を接続しています。
全構成のVM受入は未完了であり、元の縮小や実起動成功を保証しません。
一時WIMが対象内の専用領域に収まらない場合は、未完成・offlineのまま停止します。

設定とログは実行ファイル隣のdataだけへ保存する方針です。書込み不能な配置では
読取り専用診断だけを許可します。AppDataへ自動退避しません。
更新時は、初回安全ガイドの確認状態を含むdataフォルダー全体を残してください。

UAC、Secure Boot、Microsoft署名検査、BitLocker保護を無効化・回避しないでください。
詳しい手順、安全上の注意、通信の有無は同梱文書を確認してください。
本製品はApache License 2.0で提供します。改変版・第三者ビルドはY-TEC公式版と
区別し、LICENSE、NOTICE、第三者通知を維持してください。

English - pre-release validation candidate
=========================================

This is Y-TEC Tsumugi Drive 1.0.0-internal-beta, not a stable release. Full product,
OS-VM, hardware and distribution acceptance is incomplete. Do not use it with
important data, production systems or your only backup. This is a personally
developed open-source project released under the Y-TEC name.

Included: Y-TEC Windows x64 binaries, operating and safety documents, the product
Apache-2.0 LICENSE and NOTICE, third-party notices, SPDX SBOM and SHA-256 list.
Excluded: Microsoft Windows PE, WIM, ISO, CAB, ADK/WinPE add-on packages and
redistributed Microsoft EXE/DLL files. Start ytec-tsumugi-drive.exe.

The intended stable workflow selects source, target and image in the current
Windows or PE session. It uses one .tsumugi v1 image, a target summary and uppercase
OK before destructive actions. Scheduled jobs, fixed-name discovery, automatic
execution and imported job results are not used.

Rescue ISO/USB creation uses a verified local ADK. Automatic ADK acquisition and
installation remain gated in this candidate. When missing, follow the displayed
Microsoft guide and install ADK 10.1.26100.2454, its matching WinPE add-on and the
required KB5101684 update yourself. Local inputs undergo signature, version,
SHA-256 and servicing checks. USB requires at least 8 GiB; 16 GiB is recommended.
The default layout is 4 GiB FAT32 for boot plus the remaining NTFS data area.

The safety core and direct entry points are implemented, but complete normal,
shrink, MBR-to-GPT, physical-image, acquisition, rescue and UI/VM acceptance is
pending. Building successfully or passing historical VM tests does not establish
stable-release readiness. Direct shrink cloning now has a target-owned temporary
WIM path; acceptance across all configurations remains incomplete. It does not
shrink the source or prove boot success. Insufficient target staging space stops
the operation with the target incomplete and offline. Shrink imaging and restore
are separate workflows.

Settings and logs stay in data beside the EXE. An unwritable location permits only
read-only diagnostics; there is no AppData fallback. Preserve the entire data
folder, including first-run acknowledgement, when updating.

Do not disable or bypass UAC, Secure Boot, Microsoft signature checks or BitLocker.
Read the included operation, safety and network documents. Apache-2.0 permits use,
modification and redistribution under its terms. Distinguish third-party builds
from official Y-TEC builds and retain LICENSE, NOTICE and third-party notices.
