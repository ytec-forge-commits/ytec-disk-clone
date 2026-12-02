#pragma once

#include "ytec/restoreresume/storage.h"
#include "ytec/winpeapp/direct_image_restore_resume.h"

namespace ytec::winpeapp {

using restoreresume::ResumeStoragePathRole;
using restoreresume::OpenedResumeStorageDomainV1;
using restoreresume::ResumeStoragePathObserverV1;
using restoreresume::ResumeStorageTargetObserverV1;
using restoreresume::ResumeStorageActiveObserverV1;
using restoreresume::DirectImageRestoreResumeStorageDependenciesV1;
using restoreresume::DirectImageRestoreResumeStoragePlatformV1;
using restoreresume::make_direct_image_restore_resume_storage_platform_v1;
using restoreresume::observe_windows_resume_path_storage_domain_v1;
using restoreresume::observe_windows_resume_physical_storage_domain_v1;

// Full production composition, including the active rescue marker resolver.
[[nodiscard]] clonecore::Result<
    DirectImageRestoreResumeStoragePlatformV1>
make_direct_image_restore_windows_storage_platform_v1();

}  // namespace ytec::winpeapp
