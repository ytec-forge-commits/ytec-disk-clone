#pragma once

#include "ytec/bootrepair/standalone_repair.h"
#include "ytec/bootrepair/system_volume_mount.h"
#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/winre_metadata_transaction.h"
#include "ytec/clonecore/disk_identity.h"
#include "ytec/clonecore/result.h"
#include "ytec/diskmodel/disk_inventory.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ytec::bootrepair {

struct CloneBootFinalizationRequest final {
  clonecore::StableDiskIdentity expected_target;
  diskmodel::PartitionStyle expected_style{
      diskmodel::PartitionStyle::unknown};
  std::optional<std::uint64_t> expected_windows_partition_offset;
  // A caller-owned source observation with retained-snapshot content evidence.
  // When present, content evidence is required before mounting, and recovery
  // metadata must be independently finalized. The value grants no restart or
  // snapshot authority; the caller retains the active source context throughout.
  std::optional<CloneSourceWinReState> source_winre;
};

struct CloneBootFinalizationReport final {
  StandaloneBootRepairReport boot_repair;
  bool windows_partition_temporarily_mounted{};
  bool system_partition_temporarily_mounted{};
  bool temporary_mounts_released{};
  bool final_target_reidentified{};
  bool partition_layout_unchanged{};
  // Durable BCD/XML commit evidence, not proof of WinRE enablement or boot.
  std::optional<WinReMetadataReport> winre_metadata;
};

class ICloneWinReMetadataFinalizer {
 public:
  virtual ~ICloneWinReMetadataFinalizer() = default;
  [[nodiscard]] virtual clonecore::Result<WinReMetadataReport> execute(
      const CloneSourceWinReState& source,
      const clonecore::StableDiskIdentity& expected_target,
      const diskmodel::DiskInfo& reviewed_target,
      std::uint64_t system_partition_offset) = 0;
};

// Only for an already confirmed, caller-owned clone operation. This component
// commits recovery metadata; it does not grant snapshot or restart authority.
[[nodiscard]] std::unique_ptr<ICloneWinReMetadataFinalizer>
make_windows_clone_winre_metadata_finalizer(diskmodel::IDiskInventoryProvider& inventory);

// Read-only observations that are deliberately kept separate from disk
// mutation.  The Windows implementation uses Volume GUID enumeration and an
// exact offline-Windows probe; tests can provide synthetic observations.
class ICloneBootFinalizationVolumeProvider {
 public:
  virtual ~ICloneBootFinalizationVolumeProvider() = default;

  [[nodiscard]] virtual clonecore::Result<
      std::vector<BootVolumeObservation>>
  observe_volumes_read_only() = 0;

  // Gives the operating system a bounded opportunity to publish newly-online
  // target volumes.  Production waits for a short fixed interval; tests can
  // advance synthetic observations without sleeping.
  [[nodiscard]] virtual clonecore::Status wait_before_volume_retry() = 0;

  [[nodiscard]] virtual clonecore::Result<std::wstring>
  unavailable_drive_letters() = 0;

  // Returns false only when the exact Volume GUID contains no Windows
  // installation.  A present but corrupt, unsupported, or unverifiable
  // installation is an error and must stop finalization.
  [[nodiscard]] virtual clonecore::Result<bool>
  contains_supported_offline_windows(
      const std::wstring& volume_root) = 0;
};

class ICloneBootFinalizationService {
 public:
  virtual ~ICloneBootFinalizationService() = default;

  [[nodiscard]] virtual clonecore::Result<CloneBootFinalizationReport>
  execute(const CloneBootFinalizationRequest& request) = 0;
};

// Common Windows/WinPE orchestration boundary.  It never trusts a remembered
// disk number: the stable target is reidentified before mounting and after all
// temporary roots have been released.  Only exact single-disk Volume GUID
// mappings are mounted.  UEFI finalization first classifies the exact ESP
// Volume GUID read-only and accepts only Microsoft-owned or empty content; the
// injected boot-repair service must independently recheck that immutable
// evidence immediately before executing the transactional BCDBoot boundary.
[[nodiscard]] clonecore::Result<CloneBootFinalizationReport>
finalize_cloned_windows_boot(
    const CloneBootFinalizationRequest& request,
    diskmodel::IDiskInventoryProvider& inventory,
    ICloneBootFinalizationVolumeProvider& volume_provider,
    IEfiBootOwnershipInspector& efi_ownership_inspector,
    ISystemVolumeMountApi& mount_api,
    IStandaloneBootRepairService& boot_repair_service,
    ICloneWinReMetadataFinalizer* winre_finalizer = nullptr);

// Uses only Windows public APIs and is valid from both the installed Windows
// application and WinPE.  The caller must keep the already cloned target
// online for the duration of this transaction and may offline it afterwards.
[[nodiscard]] std::unique_ptr<ICloneBootFinalizationService>
make_windows_clone_boot_finalization_service(
    diskmodel::IDiskInventoryProvider& inventory);

}  // namespace ytec::bootrepair
