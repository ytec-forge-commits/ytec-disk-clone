#include "ytec/windowsapp/online_image_restore_resume.h"

#include <Windows.h>
#include <utility>

namespace ytec::windowsapp {

clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>
control_online_image_restore_resume_v1(
    const OnlineImageRestoreRequest& request,
    const OnlineImageRestoreResumeCommand& command,
    const restoreresume::DirectImageRestoreResumeDependencies& dependencies) {
  const bool transfer_requested =
      command.action == restoreresume::DirectImageRestoreResumeAction::start_new ||
      command.action == restoreresume::DirectImageRestoreResumeAction::resume_existing;
  if (transfer_requested && request.target_is_active_rescue_media) {
    return clonecore::Result<
        restoreresume::DirectImageRestoreResumeOutcome>::failure({
        .code = clonecore::ErrorCode::unsupported_layout,
        .native_code = ERROR_ACCESS_DENIED,
        .operation = L"Windows restore resume protected boot medium",
        .message = L"起動中の媒体は復元先にできません",
    });
  }
  return restoreresume::control_direct_image_restore_resume_v1(
      {
          .image = request.image,
          .expected_image_global_hash = request.expected_image_global_hash,
          .expected_source_state_hash = request.expected_source_state_hash,
          .expected_target = request.expected_target,
          .expected_target_layout_hash = request.expected_target_layout_hash,
          .individual_partition = request.individual_partition,
          .confirmation = request.confirmation,
          .administrator = request.administrator,
          .callbacks = request.callbacks,
      },
      {
          .action = command.action,
          .new_operation_id = command.new_operation_id,
          .reviewed_existing_slot = command.reviewed_existing_slot,
          .environment = operationcore::OperationEnvironment::windows,
      },
      dependencies);
}

clonecore::Result<std::unique_ptr<restoreresume::DirectImageRestoreResumeBackendV1>>
make_online_image_restore_windows_resume_backend_v1(
    operationcore::IResumeSlotPlatform& slot,
    OnlineRestoreResumeStoragePlatformV1 storage) {
  auto physical = make_online_image_restore_windows_dependencies();
  return restoreresume::make_direct_image_restore_resume_backend_v1(
      slot,
      {
          .is_active_rescue_media = std::move(storage.is_protected_windows_storage),
          .physical = {
              .verify_image = std::move(physical.verify_image),
              .reidentify_target = std::move(physical.reidentify_target),
              .set_target_offline = std::move(physical.set_target_offline),
              .open_offline_target = std::move(physical.open_offline_target),
              .collect_mbr_signatures = std::move(physical.collect_mbr_signatures),
              .make_connection_token = std::move(physical.make_connection_token),
              .execute_engine = std::move(physical.execute_engine),
              .execute_individual_partition_engine = std::move(physical.execute_individual_partition_engine),
          },
          .publish_verified_final_layout = [](const restoreresume::DirectImageRestoreRequest& request) {
            return diskmodel::refresh_verified_physical_target_layout_with_windows_apis(
                request.expected_target,request.confirmation);
          },
      },
      std::move(storage.storage.prove_restore_storage));
}

clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>
execute_online_image_restore_resume_with_windows_apis_v1(
    const OnlineImageRestoreRequest& request,
    const OnlineImageRestoreResumeCommand& command) {
  auto storage = make_online_restore_resume_windows_storage_platform_v1();
  if (!storage) {
    return clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>::failure(storage.error());
  }
  auto slot = operationcore::make_current_executable_windows_resume_slot_platform(
      storage.value().storage.prove_data_backing);
  if (!slot) {
    return clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>::failure(slot.error());
  }
  auto backend = make_online_image_restore_windows_resume_backend_v1(*slot.value(), storage.take_value());
  if (!backend) {
    return clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>::failure(backend.error());
  }
  return control_online_image_restore_resume_v1(request, command, backend.value()->dependencies());
}

}  // namespace ytec::windowsapp
