#include "ytec/windowsapp/restore_resume_product.h"
#include <Windows.h>
#include <algorithm>
#include <utility>

namespace ytec::windowsapp {
WindowsRestoreResumeStopViewV1 make_windows_restore_resume_stop_view_v1(
    const clonecore::ErrorCode code,
    const std::optional<WindowsRestoreResumeReviewV1>& fresh_review,
    const UiLanguage language) {
  const bool english=language==UiLanguage::english;
  const bool cancelled=code==clonecore::ErrorCode::cancelled;
  const bool resumable=fresh_review && fresh_review->expected_bytes>0U &&
    fresh_review->verified_bytes<=fresh_review->expected_bytes &&
    (fresh_review->binding.capability==operationcore::ResumeCapability::persistent_exact_restore ||
     fresh_review->binding.capability==operationcore::ResumeCapability::persistent_rescue_restore);
  return {
    .title=cancelled?(english?L"Restore cancelled":L"復元を取り消しました"):
      (english?L"Restore stopped":L"復元が停止しました"),
    .summary=cancelled?(english?L"The restore was cancelled.":L"復元を取り消しました。"):
      (english?L"The restore did not complete.":L"復元は完了していません。"),
    .next_action=resumable?(english?
      L"Review the interruption record. Reselect the same image and destination, verify them, then confirm uppercase OK to resume. Do not start a new restore.":
      L"中断記録を確認し、同じイメージと復元先を選び直してください。検証と大文字OKの再確認後に再開します。新しい復元を開始しないでください。"):
      (english?L"Reopen the app to inspect the interruption record. Continuity is unproven; do not assume resuming or starting over is safe.":
      L"アプリを開き直して中断記録を確認してください。同一性は未確認です。再開や最初からのやり直しが安全とは判断できません。"),
    .safety_guidance=english?
      L"The destination may be incomplete. Keep it offline; do not boot or use it until a verified restore completes.":
      L"復元先は未完成の可能性があります。オフラインのまま保持し、検証済みの復元が完了するまで起動・使用しないでください。",
    .resumable_record_reviewed=resumable,.language=language};
}

bool supports_windows_persistent_restore_v1(const diskmodel::DiskInfo& target) noexcept {
  return target.logical_sector_size == 512U &&
      (_wcsicmp(target.bus_type.c_str(), L"USB") != 0 || !target.serial_suffix.empty());
}
namespace {
template<typename T> clonecore::Result<T> reject(DWORD code,const wchar_t* message) {
  return clonecore::Result<T>::failure({.code=clonecore::ErrorCode::identity_mismatch,.native_code=code,
    .operation=L"Windows restore resume review",.message=message});
}
bool same_binding(const operationcore::ResumeSlotBinding& a,const operationcore::ResumeSlotBinding& b) {
  return a.capability==b.capability && a.operation_id==b.operation_id &&
    a.identities.source_identity_hash==b.identities.source_identity_hash &&
    a.identities.target_identity_hash==b.identities.target_identity_hash &&
    a.identities.output_identity_hash==b.identities.output_identity_hash &&
    a.checkpoint_record_hash==b.checkpoint_record_hash &&
    a.partial_file_object_identity_hash==b.partial_file_object_identity_hash &&
    a.owned_object_file_bindings==b.owned_object_file_bindings;
}
}
clonecore::Result<WindowsWholeRestoreConfirmationViewV1> make_windows_whole_restore_confirmation_v1(
    const diskmodel::DiskInfo& target,const std::optional<WindowsRestoreResumeReviewV1>& resume,UiLanguage language) {
  using Return=clonecore::Result<WindowsWholeRestoreConfirmationViewV1>;
  auto identity=diskmodel::make_stable_disk_identity(target,target.is_system_disk);
  if(!identity){return Return::failure(identity.error());}
  if(target.is_system_disk || target.partition_style==diskmodel::PartitionStyle::unknown) {
    return reject<WindowsWholeRestoreConfirmationViewV1>(ERROR_NOT_SUPPORTED,L"現在のOSまたは構成不明のディスクは確認対象にできません。");
  }
  if(resume) {
    auto stable=clonecore::validate_stable_identity(resume->target,identity.value(),L"Reselected restore review target");
    if(!stable){return Return::failure(stable.error());}
  }
  const bool english=language==UiLanguage::english;
  const auto serial=target.serial_suffix.empty()?(english?L"unavailable":L"取得できません"):
      std::wstring(target.serial_suffix.begin(),target.serial_suffix.end());
  std::wstring summary=(english?L"Destination: Disk ":L"復元先: ディスク ")+std::to_wstring(target.disk_number)+L" / "+target.model+
    (english?L"\nCapacity: ":L"\n容量: ")+std::to_wstring(target.size_bytes)+(english?L" bytes / Serial suffix: ":L" バイト / シリアル末尾: ")+serial;
  const std::wstring erase=english?L"All existing data and the partition table on this destination will be overwritten. No automatic backup is created.":
    L"復元先のパーティション表と既存の全内容を上書きします。自動バックアップは作成しません。";
  const std::wstring offline=english?L"All written data must pass read-back verification. The destination remains offline.":
    L"全書込みの読戻し検証後も、復元先はオフラインで保持します。";
  const std::wstring token=english?L"Type uppercase OK to proceed.":L"実行するには大文字で OK と入力してください。";
  std::wstring resume_text;
  if(resume) {
    resume_text=(english?L"\nResume only after the image, destination, and interruption record match again. Verified bytes: ":
      L"\nイメージ・復元先・中断記録の一致を再確認してから再開します。検証済みバイト: ")+std::to_wstring(resume->verified_bytes)+L" / "+std::to_wstring(resume->expected_bytes);
  }
  std::wstring layout=(english?L"\nCurrent layout: ":L"\n現在の構成: ")+std::wstring(diskmodel::partition_style_name(target.partition_style))+
    L" / "+std::to_wstring(target.partitions.size())+(english?L" partitions":L"区画");
  const auto visible=(std::min)(target.partitions.size(),std::size_t{6});
  for(std::size_t index=0;index<visible;++index){const auto& p=target.partitions[index];
    layout+=L"\n  ["+std::to_wstring(p.number)+L"] "+std::to_wstring(p.size_bytes)+(english?L" bytes ":L" バイト ")+(p.name.empty()?p.type:p.name);}
  if(target.partitions.size()>visible){layout+=english?L"\n  Additional partitions are also overwritten.":L"\n  他の区画もすべて上書きされます。";}
  return Return::success({.first_title=english?L"Final destination review 1/2":L"復元先の最終確認 1/2",
    .first_details=(english?L"The selected image passed complete verification.\n\n":L"選択したイメージは完全検証に合格しています。\n\n")+
      summary+layout+L"\n\n"+erase+L"\n"+offline+resume_text+L"\n"+token+
      (english?L"\n\nIs this the correct destination?":L"\n\nこの復元先で間違いありませんか？"),
    .second_details=summary+L"\n"+erase+L"\n"+offline+resume_text,
    .action_label=resume?(english?L"Resume Restore":L"復元を再開"):(english?L"Start Restore":L"復元を開始")});
}
clonecore::Result<std::optional<WindowsRestoreResumeReviewV1>>
make_windows_restore_resume_review_v1(const operationcore::ResumeSlotRecord& record) {
  using Return=clonecore::Result<std::optional<WindowsRestoreResumeReviewV1>>;
  const auto valid=operationcore::validate_resume_slot_record(record);
  if(!valid){return Return::failure(valid.error());}
  const auto& checkpoint=record.checkpoint.checkpoint;
  const bool capability=record.capability==operationcore::ResumeCapability::persistent_exact_restore ||
    record.capability==operationcore::ResumeCapability::persistent_rescue_restore;
  const bool phase=checkpoint.phase==operationcore::CheckpointPhase::preparing ||
    checkpoint.phase==operationcore::CheckpointPhase::prepared || checkpoint.phase==operationcore::CheckpointPhase::commit_ready;
  if(!capability || checkpoint.environment!=operationcore::OperationEnvironment::windows ||
    checkpoint.kind!=operationcore::OperationKind::image_restore || checkpoint.schema_version!=operationcore::kCheckpointSchemaVersionV2 ||
    !phase || !checkpoint.target || !checkpoint.preparation_evidence || checkpoint.target->logical_sector_size!=512U ||
    checkpoint.target->is_system_disk || record.owned_partial || !record.owned_objects.empty()) {
    return Return::success(std::nullopt);
  }
  auto binding=operationcore::make_resume_slot_binding(record);
  if(!binding){return Return::failure(binding.error());}
  return Return::success(WindowsRestoreResumeReviewV1{.binding=binding.take_value(),.target=*checkpoint.target,
    .initial_layout_hash=checkpoint.preparation_evidence->initial_layout_hash,.verified_bytes=checkpoint.verified_work_bytes,
    .expected_bytes=checkpoint.expected_work_bytes,.rescue_mode=record.capability==operationcore::ResumeCapability::persistent_rescue_restore});
}
clonecore::Result<WindowsRestoreResumeExecutionV1> make_windows_restore_resume_execution_v1(
    const WindowsRestoreResumeReviewV1& reviewed,const operationcore::ResumeSlotRecord& fresh_record,const OnlineImageRestoreRequest& selected) {
  auto fresh=make_windows_restore_resume_review_v1(fresh_record);
  if(!fresh){return clonecore::Result<WindowsRestoreResumeExecutionV1>::failure(fresh.error());}
  if(!fresh.value() || !same_binding(reviewed.binding,fresh.value()->binding) ||
    reviewed.initial_layout_hash!=fresh.value()->initial_layout_hash || reviewed.verified_bytes!=fresh.value()->verified_bytes ||
    reviewed.expected_bytes!=fresh.value()->expected_bytes || reviewed.rescue_mode!=fresh.value()->rescue_mode) {
    return reject<WindowsRestoreResumeExecutionV1>(ERROR_FILE_INVALID,L"表示後に中断記録が変わりました。再開せず、改めて確認してください。");
  }
  auto reviewed_target=clonecore::validate_stable_identity(reviewed.target,fresh.value()->target,L"Reviewed durable target");
  auto selected_target=clonecore::validate_stable_identity(fresh.value()->target,selected.expected_target,L"Reselected durable target");
  if(!reviewed_target || !selected_target) {
    return clonecore::Result<WindowsRestoreResumeExecutionV1>::failure(!reviewed_target?reviewed_target.error():selected_target.error());
  }
  if(selected.individual_partition || selected.target_is_active_rescue_media || !selected.administrator ||
    !selected.confirmation.first_step_acknowledged || selected.confirmation.typed_token!=L"OK") {
    return reject<WindowsRestoreResumeExecutionV1>(ERROR_CANCELLED,L"同じディスク全体の再選択、管理者実行、消去内容の確認、大文字OKが必要です。");
  }
  auto bound=selected;bound.expected_target_layout_hash=fresh.value()->initial_layout_hash;
  return clonecore::Result<WindowsRestoreResumeExecutionV1>::success({.request=std::move(bound),
    .command={.action=restoreresume::DirectImageRestoreResumeAction::resume_existing,.reviewed_existing_slot=fresh.value()->binding}});
}
clonecore::Result<WindowsRestoreResumeResultViewV1> make_windows_restore_resume_result_view_v1(
    const restoreresume::DirectImageRestoreResumeOutcome& outcome,UiLanguage language) {
  using Kind=restoreresume::DirectImageRestoreResumeOutcomeKind;
  const bool retained=outcome.kind==Kind::completed_checkpoint_retained;
  if((outcome.kind!=Kind::completed && !retained) || !outcome.transfer ||
    retained!=outcome.checkpoint_cleanup_error.has_value()) {
    return reject<WindowsRestoreResumeResultViewV1>(ERROR_INVALID_DATA,L"復元の完了証跡を確認できません。");
  }
  const auto& report=*outcome.transfer;
  const bool same_ranges=report.unreadable_ranges.size()==outcome.unreadable_ranges.size() &&
    std::equal(report.unreadable_ranges.begin(),report.unreadable_ranges.end(),outcome.unreadable_ranges.begin(),
      [](const auto& a,const auto& b){return a.offset==b.offset && a.length==b.length;});
  if(report.final_verified_logical_bytes==0U || report.final_verified_chunk_count==0U ||
    report.final_verified_logical_bytes!=outcome.expected_logical_bytes ||
    report.final_verified_logical_bytes!=outcome.verified_logical_bytes || report.final_verified_chunk_count!=outcome.verified_chunk_count ||
    report.resumed_verified_logical_bytes>report.final_verified_logical_bytes || report.resumed_verified_chunk_count>report.final_verified_chunk_count ||
    !report.full_image_reverified_on_same_handle_before_first_write || !report.target_and_incomplete_layout_reidentified_before_first_write ||
    !report.verified_prefix_was_not_rewritten || !report.every_new_chunk_flushed_and_read_back || !report.final_layout_committed ||
    !report.target_left_offline || report.rescue_mode!=outcome.rescue_mode || report.partial_loss!=outcome.partial_loss ||
    !same_ranges || outcome.partial_loss!=!outcome.unreadable_ranges.empty() || (outcome.partial_loss && !outcome.rescue_mode)) {
    return reject<WindowsRestoreResumeResultViewV1>(ERROR_INVALID_DATA,L"読戻し、最終構成、欠損、または対象保護の完了証跡が一致しません。");
  }
  const bool english=language==UiLanguage::english;
  std::wstring details=english?L"All restored data passed read-back verification. The final partition table is committed and the destination remains offline.":
    L"復元した全データの読戻し検証と、最終パーティション表の確定が完了しました。復元先はオフラインで保持しています。";
  details+=(english?L"\nVerified bytes: ":L"\n検証済みバイト数: ")+std::to_wstring(report.final_verified_logical_bytes);
  if(outcome.rescue_mode){details+=english?L"\nRescue image restore.":L"\n救出イメージからの復元です。";}
  if(outcome.partial_loss){details+=english?L"\nPartial data loss: unreadable source ranges remain zero-filled.":L"\n一部欠損: 元の読取り不能範囲はゼロ埋めされています。";}
  if(retained){details+=english?L"\nThe obsolete interruption record remains. Review and discard it before starting another operation.":
    L"\n完了済みの中断記録が残っています。新しい処理を始める前に、記録を確認して破棄してください。";}
  if(outcome.boot_repair_offer_required){details+=english?
    L"\nThis image contains Windows. If the replacement disk does not boot, use Repair Boot in the rescue PE to diagnose the selected disk.":
    L"\nWindowsを含むため、換装後に起動しない場合はレスキューPEの「起動を修復」で対象ディスクを診断してください。";}
  details+=english?L"\nThis does not confirm that the restored disk boots on hardware.":L"\nこの結果は、復元先が実機で起動することを確認したものではありません。";
  return clonecore::Result<WindowsRestoreResumeResultViewV1>::success({
    .title=outcome.partial_loss?(english?L"Restore completed with partial loss":L"一部欠損を伴う復元が完了しました"):
      (english?L"Restore and verification completed":L"復元と検証が完了しました"),.details=std::move(details),
    .partial_loss=outcome.partial_loss,.checkpoint_retained=retained});
}
}
