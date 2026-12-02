#include "ytec/windowsapp/online_restore_resume_storage.h"

#include <Windows.h>
#include <algorithm>
#include <utility>

namespace ytec::windowsapp {
namespace {

clonecore::Error host_error(std::wstring message) {
  return {.code = clonecore::ErrorCode::identity_mismatch,
          .native_code = ERROR_ACCESS_DENIED,
          .operation = L"Windows restore resume host storage",
          .message = std::move(message)};
}

bool nonzero(const operationcore::Sha256Digest& hash) {
  return std::any_of(hash.begin(), hash.end(), [](const std::byte value) {
    return value != std::byte{};
  });
}

clonecore::Result<OnlineRestoreResumeHostStorageV1> validated_host(
    const OnlineRestoreResumeHostObserverV1& observer) {
  auto observed = observer();
  if (!observed) { return observed; }
  auto& host = observed.value();
  if (host.environment != operationcore::OperationEnvironment::windows ||
      !host.administrator || !host.complete_protected_volume_query ||
      !host.all_protected_identities_from_open_handles ||
      !host.running_windows.identity_from_open_handles ||
      !host.running_windows.persistent_checkpoint_backing ||
      !nonzero(host.running_windows.storage_identity_hash) ||
      host.protected_storage.empty() || host.protected_storage.size() > 256U ||
      !std::all_of(host.protected_storage.begin(), host.protected_storage.end(), nonzero) ||
      std::find(host.protected_storage.begin(), host.protected_storage.end(),
                host.running_windows.storage_identity_hash) == host.protected_storage.end()) {
    return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(
        host_error(L"Windows管理者、opened OS backing、起動／ページファイル保護対象の完全な照会を証明できません"));
  }
  std::sort(host.protected_storage.begin(), host.protected_storage.end());
  host.protected_storage.erase(
      std::unique(host.protected_storage.begin(), host.protected_storage.end()),
      host.protected_storage.end());
  return observed;
}

}  // namespace

clonecore::Result<std::vector<std::wstring>>
evaluate_online_restore_resume_protected_volumes_v1(
    const std::vector<OnlineRestoreResumeVolumeRoleV1>& volumes) {
  std::vector<std::wstring> result;
  bool boot_found = false;
  bool system_found = false;
  if (volumes.empty() || volumes.size() > 4096U) {
    return clonecore::Result<std::vector<std::wstring>>::failure(
        host_error(L"ボリューム列挙が空または安全上限を超えています"));
  }
  for (const auto& volume : volumes) {
    // Win32_Volume reports null critical flags for optical drives. A known
    // CD/DVD cannot back the running normal-Windows OS or an active pagefile.
    if (volume.drive_type == DRIVE_CDROM) {
      if (volume.boot_volume.value_or(false) || volume.system_volume.value_or(false) ||
          volume.pagefile_present.value_or(false)) {
        return clonecore::Result<std::vector<std::wstring>>::failure(
            host_error(L"光学ボリュームの起動／ページファイル属性に矛盾があります"));
      }
      continue;
    }
    if ((volume.drive_type != DRIVE_FIXED && volume.drive_type != DRIVE_REMOVABLE) ||
        !volume.boot_volume || !volume.system_volume || !volume.pagefile_present) {
      return clonecore::Result<std::vector<std::wstring>>::failure(
          host_error(L"物理ボリュームの起動／システム／ページファイル属性が不明です"));
    }
    boot_found = boot_found || *volume.boot_volume;
    system_found = system_found || *volume.system_volume;
    if (*volume.boot_volume || *volume.system_volume || *volume.pagefile_present) {
      if (volume.volume_guid.empty() || volume.volume_guid.size() > 64U ||
          volume.volume_guid.find(L'\0') != std::wstring::npos) {
        return clonecore::Result<std::vector<std::wstring>>::failure(
            host_error(L"保護ボリュームの識別情報が不明です"));
      }
      result.push_back(volume.volume_guid);
    }
  }
  if (!boot_found || !system_found) {
    return clonecore::Result<std::vector<std::wstring>>::failure(
        host_error(L"実行中OSと起動領域の両方をボリューム列挙で確認できません"));
  }
  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return clonecore::Result<std::vector<std::wstring>>::success(std::move(result));
}

clonecore::Result<OnlineRestoreResumeStoragePlatformV1>
make_online_restore_resume_storage_platform_v1(
    OnlineRestoreResumeStorageDependenciesV1 dependencies) {
  if (!dependencies.observe_host || !dependencies.observe_path || !dependencies.observe_target) {
    return clonecore::Result<OnlineRestoreResumeStoragePlatformV1>::failure(
        host_error(L"Windows host／path／target observerが不足しています"));
  }
  auto initial = validated_host(dependencies.observe_host);
  if (!initial) {
    return clonecore::Result<OnlineRestoreResumeStoragePlatformV1>::failure(initial.error());
  }
  auto host = [observer = dependencies.observe_host, bound = initial.take_value()]() {
    auto current = validated_host(observer);
    if (!current) { return current; }
    if (current.value().running_windows != bound.running_windows ||
        current.value().protected_storage != bound.protected_storage) {
      return clonecore::Result<OnlineRestoreResumeHostStorageV1>::failure(
          host_error(L"実行中Windowsまたは起動／ページファイル保護対象が選択後に変化しました"));
    }
    return current;
  };
  auto target = [host, observer = dependencies.observe_target](
                    const clonecore::StableDiskIdentity& identity) {
    auto current = host();
    if (!current) {
      return clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(current.error());
    }
    auto opened = observer(identity);
    if (!opened) { return opened; }
    if (!opened.value().identity_from_open_handles ||
        !opened.value().persistent_checkpoint_backing ||
        !nonzero(opened.value().storage_identity_hash)) {
      return clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(
          host_error(L"復元先のopened physical storage domainを証明できません"));
    }
    return opened;
  };
  auto protected_query = [host, target](
                            const clonecore::StableDiskIdentity& identity,
                            const clonecore::TargetConfirmation&) {
    auto current = host();
    if (!current) { return clonecore::Result<bool>::failure(current.error()); }
    auto opened = target(identity);
    if (!opened) { return clonecore::Result<bool>::failure(opened.error()); }
    const auto& protected_storage = current.value().protected_storage;
    return clonecore::Result<bool>::success(
        std::binary_search(protected_storage.begin(), protected_storage.end(),
                           opened.value().storage_identity_hash));
  };
  auto storage = restoreresume::make_direct_image_restore_resume_storage_platform_v1({
      .observe_path_storage = [host, observer = dependencies.observe_path](
                                 const std::wstring& path,
                                 const restoreresume::ResumeStoragePathRole role) {
        auto current = host();
        return current ? observer(path, role)
            : clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(current.error());
      },
      .observe_locked_target_storage = [target, protected_query](
                                          const clonecore::StableDiskIdentity& identity) {
        auto protected_target = protected_query(identity, {});
        if (!protected_target) {
          return clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(protected_target.error());
        }
        if (protected_target.value()) {
          return clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(
              host_error(L"実行中Windows、起動領域、ページファイルのディスクは復元先にできません"));
        }
        return target(identity);
      },
      .observe_active_rescue_storage = [host]() {
        auto observed = host();
        return observed
            ? clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::success(
                  observed.value().running_windows)
            : clonecore::Result<restoreresume::OpenedResumeStorageDomainV1>::failure(
                  observed.error());
      },
  });
  if (!storage) {
    return clonecore::Result<OnlineRestoreResumeStoragePlatformV1>::failure(storage.error());
  }
  return clonecore::Result<OnlineRestoreResumeStoragePlatformV1>::success({
      .storage = storage.take_value(),
      .is_protected_windows_storage = std::move(protected_query),
  });
}

}  // namespace ytec::windowsapp
