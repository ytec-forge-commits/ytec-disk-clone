#include "ytec/windowsapp/localization.h"

#include <Windows.h>

#include <array>
#include <cstddef>

namespace ytec::windowsapp {
namespace {

constexpr WindowsLanguageId kPrimaryLanguageMask = 0x03FFU;
constexpr WindowsLanguageId kPrimaryLanguageEnglish = 0x0009U;
constexpr WindowsLanguageId kPrimaryLanguageJapanese = 0x0011U;

constexpr std::size_t kStringCount =
    static_cast<std::size_t>(StringId::count);

using StringCatalog = std::array<std::wstring_view, kStringCount>;

constexpr StringCatalog kJapaneseStrings{
    L"Y-TEC Tsumugi Drive",
    L"ドライブをクローン",
    L"イメージを作成",
    L"イメージを復元",
    L"起動を修復",
    L"レスキューメディア",
    L"ログ・診断",
    L"ドライブをクローン",
    L"イメージを作成",
    L"イメージを復元",
    L"起動を修復",
    L"レスキューメディアを作成",
    L"ログ・診断",
    L"再読み込み",
    L"安全確認へ",
    L"クローンを開始",
    L"保存先を選ぶ",
    L"イメージを選ぶ",
    L"イメージ作成を開始",
    L"イメージ復元を開始",
    L"起動修復を開始",
    L"レスキューメディア作成を開始",
    L"このアプリはコピー元へ書き込みません。コピー先の全データは上書きされます。",
    L"モデル、容量、接続方式、シリアル末尾を確認してください。",
    L"実行するには大文字で OK と入力してください。",
    L"ディスク構成、ファイルシステム、暗号化状態、または識別情報が不明な場合は開始しません。",
    L"失敗、中止、欠損、未検証の結果を成功として表示しません。",
    L"一時停止不可",
    L"一時停止",
    L"停止要求を取り消す",
    L"再開",
    L"取消処理中",
    L"完了",
    L"安全に取り消す",
    L"安全な停止を待っています…",
    L"通常モード（完全複製）",
    L"縮小移行モード（小容量へ）",
    L"救出モード（データディスク）",
    L"パーティション形式: 維持",
    L"パーティション形式: MBR→GPT",
    L"検証: 完全（推奨）",
    L"検証: 高速（追加全走査を省略）",
    L"ISOファイル（推奨）",
    L"USBメモリ（初期化／データ保持更新）",
    L"2011 CA（互換重視・BIOS／UEFI）",
    L"2023 CA（最新PC・BIOS／UEFI）",
    L"全消去初期化",
    L"起動更新（データ保持・推奨）",
    L"NTFS（既定）",
    L"exFAT（明示選択）",
    L"イメージを検証中…",
    L"ADK安全ゲートを確認中…",
    L"USBを作成中…",
    L"ISOを作成中…",
    L"別のUSBを作成",
    L"別のISOを作成",
    L"ADK／WinPEを確認中…",
    L"ADK導入ガイド／再確認",
    L"作成環境を確認",
    L"USBの所有情報を検査中…",
    L"ISOの保存先を選ぶ",
    L"USB作成内容を確認",
    L"USB内容と管理者要件を確認",
    L"作成内容を確認",
    L"作成内容と管理者要件を確認",
    L"選択内容を確認してください",
    L"含有一覧を準備中…",
    L"サポートZIPを作成中…",
    L"サポートZIP保存",
    L"診断専用（dataを書き込めません）",
    L"ADK取得・管理を確認中…",
    L"パーティション・容量設定…",
    L"更新を確認中…",
    L"更新を確認",
    L"換装後チェック中…",
    L"換装後チェック",
    L"安全ガイド",
    L"保存先を選ぶ…",
    L"詳細を表示（区画・セクター・識別情報）",
    L"詳細を閉じる",
    L"元のドライブを読み取り、コピー先へ複製します。\nコピー先の既存データはすべて上書きされます。",
    L"次の画面で、コピー元・コピー先と変更内容を確認します。\n大文字の「OK」を入力するまで実行しません。",
    L"データを、次のドライブへ。",
};

constexpr StringCatalog kEnglishStrings{
    L"Y-TEC Tsumugi Drive",
    L"Clone Drive",
    L"Create Image",
    L"Restore Image",
    L"Repair Boot",
    L"Rescue Media",
    L"Logs & Diagnostics",
    L"Clone Drive",
    L"Create Image",
    L"Restore Image",
    L"Repair Boot",
    L"Create Rescue Media",
    L"Logs & Diagnostics",
    L"Reload",
    L"Continue to Safety Review",
    L"Start Clone",
    L"Choose Save Location",
    L"Choose Image",
    L"Start Image Creation",
    L"Start Image Restore",
    L"Start Boot Repair",
    L"Start Rescue Media Creation",
    L"This application does not write to the source. All data on the destination will be overwritten.",
    L"Verify the model, capacity, connection type, and serial-number suffix.",
    L"Type uppercase OK to proceed.",
    L"The operation will not start if the disk layout, file system, encryption state, or identity is unknown.",
    L"Failed, cancelled, incomplete, or unverified results are never reported as successful.",
    L"Pause unavailable",
    L"Pause",
    L"Cancel pause request",
    L"Resume",
    L"Cancelling",
    L"Completed",
    L"Cancel Safely",
    L"Waiting for Safe Stop…",
    L"Normal mode (exact copy)",
    L"Shrink migration (smaller drive)",
    L"Rescue mode (data disks)",
    L"Partition style: Preserve",
    L"Partition style: MBR→GPT",
    L"Verify: Full (recommended)",
    L"Verify: Fast (no extra full scan)",
    L"ISO file (recommended)",
    L"USB drive (initialize / refresh)",
    L"2011 CA (compatibility, BIOS/UEFI)",
    L"2023 CA (newer PCs, BIOS/UEFI)",
    L"Initialize (erase all)",
    L"Refresh (keep data, recommended)",
    L"NTFS (default)",
    L"exFAT (explicit choice)",
    L"Verifying Image…",
    L"Checking ADK Safety Gate…",
    L"Creating USB…",
    L"Creating ISO…",
    L"Create Another USB",
    L"Create Another ISO",
    L"Checking ADK / WinPE…",
    L"ADK Setup Guide / Recheck",
    L"Check Creation Environment",
    L"Inspecting USB Ownership…",
    L"Choose ISO Destination",
    L"Review USB Creation",
    L"Review USB / Admin Requirements",
    L"Review Media Creation",
    L"Review Media / Admin Requirements",
    L"Check Your Selection",
    L"Preparing Contents List…",
    L"Creating Support ZIP…",
    L"Save Support ZIP…",
    L"Diagnostics Only (data read-only)",
    L"Checking ADK Management…",
    L"Partition / Capacity Settings…",
    L"Checking…",
    L"Check for Updates",
    L"Checking…",
    L"Migration Check",
    L"Safety Guide",
    L"Browse…",
    L"Show details (partitions, sectors, identity)",
    L"Hide details",
    L"Read the source and copy it to the destination.\nAll existing data on the destination will be overwritten.",
    L"Review the source, destination and changes on the next screen.\nNo operation starts until the final uppercase OK confirmation.",
    L"Your data, on its next drive.",
};

static_assert(kJapaneseStrings.size() == kStringCount);
static_assert(kEnglishStrings.size() == kStringCount);

WindowsLanguageId current_windows_ui_language() noexcept {
  return static_cast<WindowsLanguageId>(GetUserDefaultUILanguage());
}

}  // namespace

UiLanguage language_from_windows_language_id(
    const WindowsLanguageId language_id) noexcept {
  const auto primary_language = static_cast<WindowsLanguageId>(
      language_id & kPrimaryLanguageMask);
  if (primary_language == kPrimaryLanguageEnglish) {
    return UiLanguage::english;
  }
  if (primary_language == kPrimaryLanguageJapanese) {
    return UiLanguage::japanese;
  }
  return UiLanguage::japanese;
}

UiLanguage determine_default_ui_language(
    WindowsLanguageIdProvider provider) noexcept {
  if (provider == nullptr) {
    provider = current_windows_ui_language;
  }
  return language_from_windows_language_id(provider());
}

std::wstring_view localized_string(
    const UiLanguage language,
    const StringId id) noexcept {
  const auto index = static_cast<std::size_t>(id);
  if (index >= kStringCount) {
    return {};
  }
  if (language == UiLanguage::english) {
    return kEnglishStrings[index];
  }
  return kJapaneseStrings[index];
}

}  // namespace ytec::windowsapp
