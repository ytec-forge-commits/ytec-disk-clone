#pragma once

#include "ytec/restoreresume/backend.h"
#include "ytec/winpeapp/direct_image_restore_resume.h"

namespace ytec::winpeapp {

using restoreresume::DirectImageRestoreResumeBackendV1;
using restoreresume::make_direct_image_restore_resume_backend_v1;

// Production Win32/WinPE composition.  The caller supplies the boot-media
// stable-identity resolver and the already-opened-storage separation proof;
// the factory supplies real image verification, target reidentification,
// offline/open handling and the low-level persistent resume engine.  No
// main/gui wiring is performed here.
[[nodiscard]] clonecore::Result<std::unique_ptr<
    DirectImageRestoreResumeBackendV1>>
make_direct_image_restore_windows_resume_backend_v1(
    operationcore::IResumeSlotPlatform& slot_platform,
    ActiveRescueMediaTargetQuery active_rescue_media_query,
    DirectImageRestoreResumeStorageProbe prove_storage_separation);

}  // namespace ytec::winpeapp
