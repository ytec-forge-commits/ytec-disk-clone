#pragma once

#include "ytec/windowsapp/online_image_restore.h"
#include "ytec/restoreresume/controller.h"
#include "ytec/restoreresume/backend.h"
#include "ytec/windowsapp/online_restore_resume_storage.h"

namespace ytec::windowsapp {

// Windows owns the host binding. Neither the UI nor a durable record may
// choose the host for this product adapter. Physical/storage dependencies
// must still prove the protected running Windows disk and all opened domains.
struct OnlineImageRestoreResumeCommand final {
  restoreresume::DirectImageRestoreResumeAction action{
      restoreresume::DirectImageRestoreResumeAction::inspect_only};
  operationcore::OperationId new_operation_id{};
  std::optional<operationcore::ResumeSlotBinding> reviewed_existing_slot;
};

[[nodiscard]] clonecore::Result<
    restoreresume::DirectImageRestoreResumeOutcome>
control_online_image_restore_resume_v1(
    const OnlineImageRestoreRequest& request,
    const OnlineImageRestoreResumeCommand& command,
    const restoreresume::DirectImageRestoreResumeDependencies& dependencies);

[[nodiscard]] clonecore::Result<std::unique_ptr<
    restoreresume::DirectImageRestoreResumeBackendV1>>
make_online_image_restore_windows_resume_backend_v1(
    operationcore::IResumeSlotPlatform& slot,
    OnlineRestoreResumeStoragePlatformV1 storage);

// The current EXE-adjacent data directory must already have passed the product
// placement/write-access policy. This wrapper never creates a directory, falls
// back to AppData, or grants permission based on request.administrator alone.
[[nodiscard]] clonecore::Result<restoreresume::DirectImageRestoreResumeOutcome>
execute_online_image_restore_resume_with_windows_apis_v1(
    const OnlineImageRestoreRequest& request,
    const OnlineImageRestoreResumeCommand& command);

}  // namespace ytec::windowsapp
