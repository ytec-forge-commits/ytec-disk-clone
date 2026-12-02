#pragma once

#include "ytec/restoreresume/storage.h"

#include <functional>
#include <vector>

namespace ytec::windowsapp {

// Read-only host evidence. The native observer must exhaustively classify
// running-OS, system/boot and active pagefile volumes, open their backing
// disks, and fail on any unknown query. These are physical storage domains,
// never a guessed sentinel for a missing PE marker.
struct OnlineRestoreResumeHostStorageV1 final {
  operationcore::OperationEnvironment environment{
      operationcore::OperationEnvironment::windows};
  bool administrator{};
  restoreresume::OpenedResumeStorageDomainV1 running_windows;
  std::vector<operationcore::Sha256Digest> protected_storage;
  bool complete_protected_volume_query{};
  bool all_protected_identities_from_open_handles{};
};

using OnlineRestoreResumeHostObserverV1 = std::function<
    clonecore::Result<OnlineRestoreResumeHostStorageV1>()>;

struct OnlineRestoreResumeVolumeRoleV1 final {
  std::uint32_t drive_type{};
  std::optional<bool> boot_volume;
  std::optional<bool> system_volume;
  std::optional<bool> pagefile_present;
  std::wstring volume_guid;
};

[[nodiscard]] clonecore::Result<std::vector<std::wstring>>
evaluate_online_restore_resume_protected_volumes_v1(
    const std::vector<OnlineRestoreResumeVolumeRoleV1>& volumes);

struct OnlineRestoreResumeStorageDependenciesV1 final {
  OnlineRestoreResumeHostObserverV1 observe_host;
  restoreresume::ResumeStoragePathObserverV1 observe_path;
  restoreresume::ResumeStorageTargetObserverV1 observe_target;
};

struct OnlineRestoreResumeStoragePlatformV1 final {
  restoreresume::DirectImageRestoreResumeStoragePlatformV1 storage;
  restoreresume::ActiveRescueMediaTargetQuery is_protected_windows_storage;
};

[[nodiscard]] clonecore::Result<OnlineRestoreResumeStoragePlatformV1>
make_online_restore_resume_storage_platform_v1(
    OnlineRestoreResumeStorageDependenciesV1 dependencies);

[[nodiscard]] clonecore::Result<OnlineRestoreResumeHostStorageV1>
observe_online_restore_resume_windows_host_storage_v1();

[[nodiscard]] clonecore::Result<OnlineRestoreResumeStoragePlatformV1>
make_online_restore_resume_windows_storage_platform_v1();

}  // namespace ytec::windowsapp
