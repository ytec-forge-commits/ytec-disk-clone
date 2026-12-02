#include "ytec/windowsapp/online_restore_resume_storage.h"

#include <Windows.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;
using Domain = restoreresume::OpenedResumeStorageDomainV1;
operationcore::Sha256Digest digest(const unsigned char value) {
  operationcore::Sha256Digest result{};
  result.fill(static_cast<std::byte>(value));
  return result;
}
void check(const bool condition, const char* message) {
  if (!condition) { throw std::runtime_error(message); }
}
struct Fixture final {
  windowsapp::OnlineRestoreResumeHostStorageV1 host{
      .administrator = true,
      .running_windows = {.storage_identity_hash = digest(1), .identity_from_open_handles = true},
      .protected_storage = {digest(1), digest(5), digest(6)},
      .complete_protected_volume_query = true,
      .all_protected_identities_from_open_handles = true,
  };
  Domain target{.storage_identity_hash = digest(4), .identity_from_open_handles = true};
  int host_calls{};
  int path_calls{};
  int target_calls{};
  bool host_query_fails{};
  windowsapp::OnlineRestoreResumeStorageDependenciesV1 dependencies() {
    return {
        .observe_host = [this]() {
          ++host_calls;
          return host_query_fails
              ? clonecore::Result<windowsapp::OnlineRestoreResumeHostStorageV1>::failure({
                    .code = clonecore::ErrorCode::query_failed,
                    .native_code = ERROR_ACCESS_DENIED,
                    .operation = L"Synthetic host query", .message = L"synthetic unknown",
                })
              : clonecore::Result<windowsapp::OnlineRestoreResumeHostStorageV1>::success(host);
        },
        .observe_path = [this](const std::wstring&, const restoreresume::ResumeStoragePathRole role) {
          ++path_calls;
          const bool image = role == restoreresume::ResumeStoragePathRole::image;
          return clonecore::Result<Domain>::success({
              .storage_identity_hash = digest(image ? 3 : 2),
              .file_object_identity_hash = image
                  ? std::optional<operationcore::Sha256Digest>(digest(7)) : std::nullopt,
              .identity_from_open_handles = true,
          });
        },
        .observe_target = [this](const clonecore::StableDiskIdentity&) {
          ++target_calls;
          return clonecore::Result<Domain>::success(target);
        },
    };
  }
};

void uncertain_or_non_windows_host_fails_before_storage() {
  for (int failure = 0; failure < 10; ++failure) {
    Fixture fixture;
    switch (failure) {
      case 0: fixture.host.environment = operationcore::OperationEnvironment::winpe; break;
      case 1: fixture.host.administrator = false; break;
      case 2: fixture.host.complete_protected_volume_query = false; break;
      case 3: fixture.host.running_windows.identity_from_open_handles = false; break;
      case 4: fixture.host.protected_storage.clear(); break;
      case 5: fixture.host.protected_storage = {digest(5)}; break;
      case 6: fixture.host_query_fails = true; break;
      case 7: fixture.host.all_protected_identities_from_open_handles = false; break;
      case 8: fixture.host.protected_storage.push_back({}); break;
      case 9: fixture.host.running_windows.persistent_checkpoint_backing = false; break;
    }
    const auto platform = windowsapp::make_online_restore_resume_storage_platform_v1(fixture.dependencies());
    check(!platform && fixture.path_calls == 0 && fixture.target_calls == 0,
          "Uncertain, non-admin or non-Windows host must fail before storage opens");
  }
}
void volume_roles_reject_unknown_disk_flags_but_allow_optical_nulls() {
  using Role = windowsapp::OnlineRestoreResumeVolumeRoleV1;
  const std::vector<Role> roles{
      {.drive_type = DRIVE_FIXED, .boot_volume = true, .system_volume = false,
       .pagefile_present = false, .volume_guid = L"synthetic-os"},
      {.drive_type = DRIVE_FIXED, .boot_volume = false, .system_volume = true,
       .pagefile_present = false, .volume_guid = L"synthetic-boot"},
      {.drive_type = DRIVE_FIXED, .boot_volume = false, .system_volume = false,
       .pagefile_present = true, .volume_guid = L"synthetic-pagefile"},
      {.drive_type = DRIVE_CDROM},
  };
  auto good = windowsapp::evaluate_online_restore_resume_protected_volumes_v1(roles);
  check(good && good.value().size() == 3U,
        "An optical volume may report null critical flags without hiding a physical disk");
  for (int failure = 0; failure < 6; ++failure) {
    auto unknown = roles;
    switch (failure) {
      case 0: unknown[2].pagefile_present.reset(); break;
      case 1: unknown[1].system_volume.reset(); break;
      case 2: unknown[0].boot_volume = false; break;
      case 3: unknown[1].system_volume = false; break;
      case 4: unknown[2].drive_type = DRIVE_UNKNOWN; break;
      case 5: unknown[3].pagefile_present = true; break;
    }
    check(!windowsapp::evaluate_online_restore_resume_protected_volumes_v1(unknown),
          "Unknown physical roles or absent boot/system classification must never mean unprotected");
  }
}
void every_protected_disk_is_rejected_before_transfer() {
  for (const auto protected_value : {1, 5, 6}) {
    Fixture fixture;
    fixture.target.storage_identity_hash = digest(static_cast<unsigned char>(protected_value));
    auto platform = windowsapp::make_online_restore_resume_storage_platform_v1(fixture.dependencies());
    check(platform.has_value(), "Known host must compose a platform");
    auto protected_target = platform.value().is_protected_windows_storage({}, {});
    check(protected_target && protected_target.value(), "OS, separate boot and pagefile disks must all be protected");
    auto proof = platform.value().storage.prove_restore_storage({});
    check(!proof, "Storage proof must reject every protected disk before image/target writes");
  }
}
void valid_host_proofs_are_reopened_and_drift_is_rejected() {
  Fixture fixture;
  auto platform = windowsapp::make_online_restore_resume_storage_platform_v1(fixture.dependencies());
  check(platform.has_value(), "Known host composition must succeed");
  auto protected_target = platform.value().is_protected_windows_storage({}, {});
  check(protected_target && !protected_target.value(), "Disjoint opened target must pass host protection");
  auto proof = platform.value().storage.prove_restore_storage({});
  check(proof && proof.value().active_rescue_storage_identity_hash == digest(1) &&
            proof.value().all_identities_from_open_handles && fixture.host_calls >= 3,
        "Fourth domain must be reopened running Windows backing, never a fabricated marker");
  fixture.host.protected_storage.push_back(digest(4));
  const auto changed = platform.value().is_protected_windows_storage({}, {});
  check(!changed, "Changed protected storage set must fail rather than bless a stale selection");
}
}  // namespace

int main() {
  try {
    volume_roles_reject_unknown_disk_flags_but_allow_optical_nulls();
    uncertain_or_non_windows_host_fails_before_storage();
    every_protected_disk_is_rejected_before_transfer();
    valid_host_proofs_are_reopened_and_drift_is_rejected();
    std::cout << "Windows restore resume storage tests: PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Windows restore resume storage tests: FAIL: " << error.what() << '\n';
    return 1;
  }
}
