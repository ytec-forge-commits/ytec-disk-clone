#include "ytec/windowsapp/diagnostic_presentation.h"

namespace ytec::windowsapp {
namespace {
std::wstring with_native_code(const std::wstring_view text,
    const std::uint32_t code) {
  std::wstring result(text);
  if (code != 0U) {
    result += L"\nWindows error: " + std::to_wstring(code);
  }
  return result;
}
}  // namespace

std::wstring format_startup_data_reason(const StartupDataPolicy& policy,
    const StartupLogIsolationReason isolation, const UiLanguage language) {
  const bool en=language==UiLanguage::english;
  std::wstring_view text;
  if (policy.storage==StartupDataStorage::bounded_ram) {
    switch (isolation) {
      case StartupLogIsolationReason::awaiting_targets:
        text=en?L"Logs remain in bounded RAM until all operation targets are identified."
               :L"操作対象をすべて識別するまで診断ログをbounded RAM内だけに保持します。"; break;
      case StartupLogIsolationReason::protected_disk:
        text=en?L"The EXE / data folder is on the same physical disk as an operation source or destination. Logs remain in RAM for this session."
               :L"EXE／dataがコピー元またはコピー先と同じ物理ディスクのため、このセッションのログはRAM内だけに保持します。"; break;
      case StartupLogIsolationReason::changed_after_probe:
        text=en?L"After the data write probe, separation from protected disks could not be reverified. Logs remain in RAM for this session."
               :L"data書込み確認後に保護対象ディスクとの分離を再証明できないため、このセッションのログはRAM内だけに保持します。"; break;
      case StartupLogIsolationReason::changed_after_log_creation:
        text=en?L"After log creation, separation from protected disks could not be reverified. Logs remain in RAM for this session."
               :L"ログ作成直後に保護対象ディスクとの分離を再証明できないため、このセッションのログはRAM内だけに保持します。"; break;
      case StartupLogIsolationReason::sink_attachment_failed:
        text=en?L"Persistent logging could not be attached safely. Logs remain in RAM for this session."
               :L"永続診断ログを安全に接続できないため、このセッションのログはRAM内だけに保持します。"; break;
      case StartupLogIsolationReason::identity_unverified:
      default:
        text=en?L"Separation of log storage from all protected disks could not be verified. Logs remain in RAM for this session."
               :L"ログ保存先と全保護対象ディスクとの分離を証明できないため、このセッションのログはRAM内だけに保持します。"; break;
    }
  } else if (policy.storage==StartupDataStorage::persistent_data &&
      policy.issue==StartupDataIssue::none) {
    text=en?L"The data folder beside the EXE passed write, flush, read-back and deletion checks."
           :L"EXE隣dataの書込み・flush・読戻し・削除確認に合格しました。";
  } else if (policy.storage==StartupDataStorage::unavailable) {
    switch (policy.issue) {
      case StartupDataIssue::executable_path_unavailable:
        text=en?L"The executable path could not be obtained safely."
               :L"EXEの配置パスを安全に取得できません。"; break;
      case StartupDataIssue::executable_path_invalid:
        text=en?L"The executable path does not identify a safe application directory."
               :L"EXEの配置パスから安全なアプリフォルダーを識別できません。"; break;
      case StartupDataIssue::application_directory_unsafe:
        text=en?L"The application directory could not be verified as a regular, non-reparse directory."
               :L"アプリフォルダーが通常の非reparseディレクトリであることを確認できません。"; break;
      case StartupDataIssue::data_directory_unavailable:
        text=en?L"The data folder beside the EXE could not be created or accessed."
               :L"EXE隣dataフォルダーを作成または利用できません。"; break;
      case StartupDataIssue::data_directory_unsafe:
        text=en?L"The data folder could not be verified as a regular, non-reparse directory."
               :L"dataフォルダーが通常の非reparseディレクトリであることを確認できません。"; break;
      case StartupDataIssue::write_probe_failed:
        text=en?L"The data folder did not pass all write, flush, read-back and deletion checks."
               :L"dataフォルダーの書込み・flush・読戻し・削除確認をすべて完了できません。"; break;
      case StartupDataIssue::none:
      case StartupDataIssue::unexpected_failure:
      default:
        text=en?L"Safe storage beside the EXE could not be verified."
               :L"EXE隣の保存先を安全に確認できません。"; break;
    }
  } else {
    text=en?L"The storage state could not be verified."
           :L"保存先の状態を確認できません。";
  }
  return with_native_code(text,policy.native_code);
}

FirstRunGuidanceUiStatus first_run_guidance_inspection_status(
    const FirstRunGuidanceDocumentState state) noexcept {
  switch (state) {
    case FirstRunGuidanceDocumentState::missing:
    case FirstRunGuidanceDocumentState::acknowledgement_pending:
    case FirstRunGuidanceDocumentState::acknowledged:
      return FirstRunGuidanceUiStatus::none;
    case FirstRunGuidanceDocumentState::malformed:
      return FirstRunGuidanceUiStatus::malformed;
    case FirstRunGuidanceDocumentState::newer_schema:
      return FirstRunGuidanceUiStatus::newer_schema;
    case FirstRunGuidanceDocumentState::storage_unavailable:
    default:
      return FirstRunGuidanceUiStatus::storage_unavailable;
  }
}

std::wstring format_first_run_guidance_status(const FirstRunGuidanceUiStatus status,
    const std::uint32_t native_code, const UiLanguage language) {
  const bool en=language==UiLanguage::english;
  std::wstring_view text;
  switch (status) {
    case FirstRunGuidanceUiStatus::none: return {};
    case FirstRunGuidanceUiStatus::malformed:
      text=en?L"Safety guide settings do not match the supported format. The existing file was preserved unchanged."
             :L"初回安全ガイド設定が対応形式と一致しないため、既存ファイルを変更せず保持しました。"; break;
    case FirstRunGuidanceUiStatus::newer_schema:
      text=en?L"Safety guide settings use a newer schema. The existing file was preserved unchanged."
             :L"初回安全ガイド設定に新しいschemaを検出したため、既存ファイルを変更せず保持しました。"; break;
    case FirstRunGuidanceUiStatus::save_blocked:
      text=en?L"Safety guide settings cannot be updated safely. The guide will appear again next time."
             :L"初回安全ガイド設定を安全に更新できないため、次回も案内します。"; break;
    case FirstRunGuidanceUiStatus::save_failed:
      text=en?L"Safety guide settings could not be saved. The guide will appear again next time."
             :L"初回安全ガイド設定を保存できなかったため、次回も案内します。"; break;
    case FirstRunGuidanceUiStatus::saved:
      text=en?L"Safety guide settings were saved in data beside the EXE."
             :L"初回安全ガイド設定をEXE隣dataへ保存しました。"; break;
    case FirstRunGuidanceUiStatus::saved_with_backup:
      text=en?L"Safety guide settings were saved. A recovery backup was retained."
             :L"初回安全ガイド設定を保存し、復旧用backupを保持しました。"; break;
    case FirstRunGuidanceUiStatus::storage_unavailable:
    default:
      text=en?L"Safety guide settings could not be inspected safely. The guide remains available and no fallback storage is used."
             :L"初回安全ガイド設定を安全に確認できません。案内は引き続き利用でき、別の保存先へ退避しません。"; break;
  }
  return with_native_code(text,native_code);
}
}  // namespace ytec::windowsapp
