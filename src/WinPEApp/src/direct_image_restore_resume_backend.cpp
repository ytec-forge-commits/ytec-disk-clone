#include "ytec/winpeapp/direct_image_restore_resume_backend.h"
#include "ytec/winpeapp/direct_image_restore.h"

#include <utility>

namespace ytec::winpeapp {

clonecore::Result<std::unique_ptr<DirectImageRestoreResumeBackendV1>>
make_direct_image_restore_windows_resume_backend_v1(
    operationcore::IResumeSlotPlatform& slot_platform,
    ActiveRescueMediaTargetQuery active_rescue_media_query,
    DirectImageRestoreResumeStorageProbe prove_storage_separation) {
  return make_direct_image_restore_resume_backend_v1(
      slot_platform,
      make_direct_image_restore_windows_dependencies(
          std::move(active_rescue_media_query)),
      std::move(prove_storage_separation));
}

}  // namespace ytec::winpeapp
