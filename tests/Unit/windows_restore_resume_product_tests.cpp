#include "ytec/windowsapp/restore_resume_product.h"
#include "ytec/windowsapp/resume_slot_product.h"
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;
void check(bool value,const char* message) {if(!value){throw std::runtime_error(message);}}
operationcore::Sha256Digest digest(unsigned char seed) {operationcore::Sha256Digest value{};value[0]=static_cast<std::byte>(seed);return value;}
operationcore::ResumeSlotRecord record(operationcore::OperationEnvironment host=operationcore::OperationEnvironment::windows) {
  operationcore::InterruptionCheckpoint checkpoint{
    .schema_version=2U,.operation_id={std::byte{1}},.kind=operationcore::OperationKind::image_restore,.environment=host,
    .phase=operationcore::CheckpointPhase::prepared,.revision=3U,.expected_work_bytes=16384U,.verified_work_bytes=4096U,
    .verified_chunk_count=1U,.plan_hash=digest(2),.output_identity_hash=digest(3),
    .target=clonecore::StableDiskIdentity{.disk_number=0U,.model=L"Synthetic target",.size_bytes=64U*1024U*1024U,
      .logical_sector_size=512U,.serial_suffix="TEST0001",.device_instance_id=L"SYNTHETIC-TARGET",.is_system_disk=false},
    .continuity_token=L"synthetic durable source",
    .preparation_evidence=operationcore::CheckpointPreparationEvidence{.initial_layout_hash=digest(4),.logical_sector_size=512U,
      .original_sectors={{.offset=0U,.length=512U,.original_hash=digest(5)}}}};
  auto bytes=operationcore::serialize_checkpoint(checkpoint);check(static_cast<bool>(bytes),"fixture serialize");
  auto parsed=operationcore::parse_checkpoint(bytes.value());check(static_cast<bool>(parsed),"fixture parse");
  return {.capability=operationcore::ResumeCapability::persistent_exact_restore,.checkpoint=parsed.take_value(),
    .identities={.source_identity_hash=digest(6),.target_identity_hash=digest(7),.output_identity_hash=digest(3)}};
}
void supported_review_and_reselection_bind_original_layout() {
  diskmodel::DiskInfo target{.logical_sector_size=512U,.bus_type=L"USB"};
  check(!windowsapp::supports_windows_persistent_restore_v1(target),"serialless fixed USB must retain one-shot routing");
  target.serial_suffix="TEST0001";
  check(windowsapp::supports_windows_persistent_restore_v1(target),"identified USB may use persistent route");
  target.logical_sector_size=4096U;
  check(!windowsapp::supports_windows_persistent_restore_v1(target),"unsupported persistent sector size must retain legacy gate");
  auto saved=record();auto review=windowsapp::make_windows_restore_resume_review_v1(saved);
  check(review && review.value(),"recognized Windows durable restore must offer reselection");
  auto startup=windowsapp::make_windows_resume_slot_startup_view(saved);
  check(startup && startup.value().resume_action_available,"recognized durable restore must enter product reselection flow");
  windowsapp::OnlineImageRestoreRequest selected{.expected_target=*saved.checkpoint.checkpoint.target,
    .expected_target_layout_hash=digest(9),.confirmation={.first_step_acknowledged=true,.typed_token=L"OK"},.administrator=true};
  selected.expected_target.disk_number=9U;
  auto resumed=windowsapp::make_windows_restore_resume_execution_v1(*review.value(),saved,selected);
  check(resumed && resumed.value().request.expected_target.disk_number==9U &&
    resumed.value().request.expected_target_layout_hash==digest(4) &&
    resumed.value().command.action==restoreresume::DirectImageRestoreResumeAction::resume_existing &&
    resumed.value().command.reviewed_existing_slot.has_value(),"reselection must bind durable original layout and exact slot");
  auto stale=saved;stale.checkpoint.record_hash[0]^=std::byte{1};
  check(!windowsapp::make_windows_restore_resume_execution_v1(*review.value(),stale,selected),"stale slot must reject before execution");
  selected.expected_target.model=L"Other target";
  check(!windowsapp::make_windows_restore_resume_execution_v1(*review.value(),saved,selected),"foreign target must reject before execution");
  auto pe=windowsapp::make_windows_restore_resume_review_v1(record(operationcore::OperationEnvironment::winpe));
  check(pe && !pe.value(),"PE record must not offer Windows resume");
  selected.expected_target=*saved.checkpoint.checkpoint.target;
  selected.confirmation.typed_token=L"ok";
  check(!windowsapp::make_windows_restore_resume_execution_v1(*review.value(),saved,selected),"lowercase confirmation cannot authorize resume");
  selected.confirmation.typed_token=L"OK";selected.administrator=false;
  check(!windowsapp::make_windows_restore_resume_execution_v1(*review.value(),saved,selected),"missing administrator cannot authorize resume");
}
void incomplete_reports_never_become_success_and_languages_preserve_loss() {
  restoreresume::DirectImageRestoreResumeOutcome outcome{.kind=restoreresume::DirectImageRestoreResumeOutcomeKind::completed};
  check(!windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::japanese),"missing native transfer proof must reject success");
  outcome.expected_logical_bytes=16384U;
  outcome.verified_logical_bytes=16384U;outcome.verified_chunk_count=4U;
  outcome.rescue_mode=true;outcome.partial_loss=true;outcome.unreadable_ranges={{0U,512U}};
  outcome.transfer=restoreresume::DirectImageRestoreResumeTransferReport{
    .final_verified_logical_bytes=16384U,.final_verified_chunk_count=4U,
    .full_image_reverified_on_same_handle_before_first_write=true,.target_and_incomplete_layout_reidentified_before_first_write=true,
    .verified_prefix_was_not_rewritten=true,.every_new_chunk_flushed_and_read_back=true,.final_layout_committed=true,.target_left_offline=true,
    .rescue_mode=true,.partial_loss=true,.unreadable_ranges={{0U,512U}}};
  for(auto language:{windowsapp::UiLanguage::japanese,windowsapp::UiLanguage::english}) {
    auto view=windowsapp::make_windows_restore_resume_result_view_v1(outcome,language);
    check(view && view.value().partial_loss && !view.value().title.empty() && !view.value().details.empty(),"both languages must preserve rescue partial loss");
  }
  outcome.expected_logical_bytes=32768U;
  check(!windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::english),"a partial byte count cannot show completed");
  outcome.expected_logical_bytes=16384U;
  outcome.boot_repair_offer_required=true;
  auto windows_view=windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::english);
  check(windows_view && windows_view.value().details.find(L"Repair Boot")!=std::wstring::npos,"Windows restore must retain the repair-boot guidance");
  outcome.transfer->final_layout_committed=false;
  check(!windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::english),"uncommitted layout cannot show completion");
  outcome.transfer->final_layout_committed=true;
  outcome.kind=restoreresume::DirectImageRestoreResumeOutcomeKind::completed_checkpoint_retained;
  check(!windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::english),"retained checkpoint outcome needs its cleanup error");
  outcome.checkpoint_cleanup_error=clonecore::Error{.code=clonecore::ErrorCode::io_failed,.native_code=5U,.operation=L"cleanup",.message=L"synthetic"};
  auto retained=windowsapp::make_windows_restore_resume_result_view_v1(outcome,windowsapp::UiLanguage::english);
  check(retained && retained.value().checkpoint_retained && retained.value().partial_loss,"cleanup failure must preserve completed-with-loss and retained state");
}
void whole_restore_confirmation_preserves_destruction_and_resume_meaning() {
  auto saved=record();auto review=windowsapp::make_windows_restore_resume_review_v1(saved);
  diskmodel::DiskInfo target{.disk_number=9U,.device_instance_id=L"SYNTHETIC-TARGET",.model=L"Synthetic target",
    .size_bytes=64U*1024U*1024U,.logical_sector_size=512U,.bus_type=L"SATA",
    .serial_suffix="TEST0001",.partition_style=diskmodel::PartitionStyle::raw};
  for(auto language:{windowsapp::UiLanguage::japanese,windowsapp::UiLanguage::english}) {
    auto confirmation=windowsapp::make_windows_whole_restore_confirmation_v1(target,review.value(),language);
    check(confirmation && !confirmation.value().first_title.empty() &&
      !confirmation.value().second_details.empty(),"both restore confirmations must be present");
    const auto& text=confirmation.value().first_details;
    check(text.find(language==windowsapp::UiLanguage::english?L"All existing data":L"既存の全内容")!=std::wstring::npos &&
      text.find(L"OK")!=std::wstring::npos && text.find(L"4096")!=std::wstring::npos &&
      text.find(language==windowsapp::UiLanguage::english?L"offline":L"オフライン")!=std::wstring::npos,
      "resume review must preserve erase, progress, uppercase OK, and offline protection");
  }
  target.model=L"Foreign target";
  check(!windowsapp::make_windows_whole_restore_confirmation_v1(target,review.value(),windowsapp::UiLanguage::english),
    "resume confirmation must reject a substituted destination");
}
void interrupted_restore_guidance_requires_fresh_resumable_review() {
  auto saved=record();auto reviewed=windowsapp::make_windows_restore_resume_review_v1(saved);
  check(reviewed && reviewed.value().has_value(),"Synthetic interruption review required");
  for(auto language:{windowsapp::UiLanguage::japanese,windowsapp::UiLanguage::english}) {
    auto stop=windowsapp::make_windows_restore_resume_stop_view_v1(clonecore::ErrorCode::cancelled,reviewed.value(),language);
    check(stop.resumable_record_reviewed && stop.language==language && !stop.title.empty() && !stop.summary.empty(),
      "Cancelled persistent restore must acknowledge the freshly reviewed interruption record");
    check(stop.next_action.find(L"OK")!=std::wstring::npos &&
      stop.next_action.find(language==windowsapp::UiLanguage::english?L"same image":L"同じイメージ")!=std::wstring::npos &&
      stop.next_action.find(language==windowsapp::UiLanguage::english?L"destination":L"復元先")!=std::wstring::npos,
      "Resume guidance must require the same image, destination and uppercase confirmation");
    auto unknown=windowsapp::make_windows_restore_resume_stop_view_v1(clonecore::ErrorCode::cancelled,std::nullopt,language);
    check(!unknown.resumable_record_reviewed && unknown.next_action.find(L"OK")==std::wstring::npos &&
      !unknown.safety_guidance.empty(),"Unverified interruption cannot offer resume or imply a safe restart");
    auto malformed=reviewed.value();malformed->verified_bytes=malformed->expected_bytes+1U;
    check(!windowsapp::make_windows_restore_resume_stop_view_v1(clonecore::ErrorCode::cancelled,malformed,language).resumable_record_reviewed,
      "Counters beyond expected work cannot become resumable guidance");
    const auto failed=windowsapp::make_windows_restore_resume_stop_view_v1(clonecore::ErrorCode::identity_mismatch,reviewed.value(),language);
    check(failed.summary!=stop.summary && !failed.safety_guidance.empty(),"Identity failure must remain a stopped result, not cancelled or completed");
  }
}
void all_payload_verified_still_needs_partition_commit_resume() {
  auto saved=record();auto checkpoint=saved.checkpoint.checkpoint;
  checkpoint.phase=operationcore::CheckpointPhase::commit_ready;
  checkpoint.verified_work_bytes=checkpoint.expected_work_bytes;checkpoint.verified_chunk_count=4U;
  auto serialized=operationcore::serialize_checkpoint(checkpoint);check(static_cast<bool>(serialized),"Commit-ready checkpoint serialize");
  auto parsed=operationcore::parse_checkpoint(serialized.value());check(static_cast<bool>(parsed),"Commit-ready checkpoint parse");
  saved.checkpoint=parsed.take_value();
  auto review=windowsapp::make_windows_restore_resume_review_v1(saved);
  check(review && review.value(),"Commit-ready record is a supported resumable transaction");
  for(auto language:{windowsapp::UiLanguage::japanese,windowsapp::UiLanguage::english}){
    auto stopped=windowsapp::make_windows_restore_resume_stop_view_v1(clonecore::ErrorCode::io_failed,review.value(),language);
    check(stopped.resumable_record_reviewed && stopped.next_action.find(L"OK")!=std::wstring::npos,
      "All payload verified does not mean the final partition table was committed; preserve reviewed resume guidance");
  }
}
}
int main(){try{supported_review_and_reselection_bind_original_layout();incomplete_reports_never_become_success_and_languages_preserve_loss();
  whole_restore_confirmation_preserves_destruction_and_resume_meaning();
  interrupted_restore_guidance_requires_fresh_resumable_review();
  all_payload_verified_still_needs_partition_commit_resume();
  std::cout<<"windows_restore_resume_product_tests: PASS\n";return 0;}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
