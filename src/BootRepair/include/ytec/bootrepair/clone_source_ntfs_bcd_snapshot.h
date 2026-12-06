#pragma once

#include "ytec/bootrepair/clone_source_winre_snapshot.h"

namespace ytec::bootrepair {

struct CloneSourceNtfsBcdSnapshotPlan final {
  std::wstring bcd_path;
  WinReSourceRegistrationRequest registration;
};

struct CloneSourceGptSnapshotPlan final {
  CloneSourceWinReSnapshotPlan recovery;
  WinReSourceRegistrationRequest registration;
  std::wstring disk_guid;
  std::wstring esp_partition_guid;
  std::wstring windows_partition_guid;
  std::wstring recovery_partition_guid;
};

struct CloneSourceGptSnapshotEvidence final {
  CloneSourceWinReSnapshotContent content;
  // Windows GUID byte order, matching BCD GPT partition references.
  BcdDeviceGuid disk_id{}, esp_partition_id{}, windows_partition_id{},
      recovery_partition_id{};
  std::wstring recovery_loader_id;
  std::wstring recovery_directory;
};

struct CloneSourceGptCoherence final {
  CloneSourceGptSnapshotPlan source_plan;
  WinReBcdBinding registration_binding;
};

// Compares the ESP capture's same-set NTFS values with caller-held snapshot
// files, and parses the exact retained ESP BCD plus XML bytes. The caller must
// own and revalidate the VSS set, held files, source layout and ESP capture
// throughout this call. Values alone grant no copy, target-write or restart
// authority; a stale or independently supplied receipt cannot prove an epoch.
// This does not establish the logical contents of an in-use BCD.LOG.
[[nodiscard]] clonecore::Result<CloneSourceGptCoherence>
bind_clone_source_gpt_snapshot_evidence(
    const CloneSourceWinReSnapshotRequest& request,
    const CloneSourceGptSnapshotEvidence& evidence,
    const std::array<WinReMetadataFile, 3>& held_files,
    std::span<const std::byte> held_xml,
    std::span<const std::byte> retained_esp_bcd,
    const CloneSourceRecoveryXml* recovery_xml=nullptr);

// For the owning VSS callback: checks its independent epoch guard and the
// retained NTFS handles before and after the in-memory GPT/BCD/XML comparison.
// The caller must supply the actual owner guard, not one built from the public
// values, and keep the ESP BCD bytes immutable until return. A successful
// value result still grants no target-write or restart authority.
[[nodiscard]] clonecore::Result<CloneSourceGptCoherence>
bind_owned_clone_source_gpt_snapshot_evidence(
    const CloneSourceWinReSnapshotRequest& request,
    const CloneSourceGptSnapshotEvidence& evidence,
    ICloneSourceWinReSnapshot& held_ntfs,
    std::span<const std::byte> retained_esp_bcd,
    const CloneSourceSnapshotGuard& owner_guard);

// Pure GPT role plan for two caller-supplied NTFS VSS mappings. The caller's
// live VSS owner must independently prove the common set and exact generation.
// The ESP BCD has a separate ASR-bound acquisition path; this plan neither
// opens ESP nor grants a copy or target-write capability. Requiring exact GUIDs
// prevents an MBR bootable-role fallback from being applied to GPT.
[[nodiscard]] clonecore::Result<CloneSourceGptSnapshotPlan>
build_clone_source_gpt_snapshot_plan(
    const CloneSourceWinReSnapshotRequest& recovery);

// Pure plan for a BIOS/MBR Active NTFS system volume in the SAME caller-owned
// VSS set as Windows and recovery. The caller must independently verify NTFS,
// the complete source layout, and all snapshot mappings/generations. This
// checks the unique Active 0x07 role and rejects aliases across different
// extents or inconsistent mappings of the same extent. It never opens files,
// authorizes source mutation or proves ASR participation/physical identity.
// FAT32 ESP acquisition requires a separate ASR-aware path; never use a live
// file fallback or pretend an ESP belongs to this NTFS snapshot plan.
[[nodiscard]] clonecore::Result<CloneSourceNtfsBcdSnapshotPlan>
build_clone_source_ntfs_bcd_snapshot_plan(
    const CloneSourceWinReSnapshotRequest& recovery,
    const CloneWinReSnapshotVolume& system);

class ICloneSourceRegisteredWinReSnapshot : public ICloneSourceWinReSnapshot {
 public:
  [[nodiscard]] virtual const WinReMetadataFile& bcd_file() const noexcept = 0;
  [[nodiscard]] virtual std::span<const std::byte> bcd_snapshot() const noexcept = 0;
  [[nodiscard]] virtual const WinReBcdBinding& registration_binding() const noexcept = 0;
};

// Retains XML/WIM/SDI and the exact bounded BCD file plus its non-reparse
// ancestors in the caller-owned active snapshot set. Validates Enabled XML/BCD
// coherence through those retained bytes. Guard must cover ALL three volume
// mappings, source identity/layout and active callback generation, and outlive
// this context. Revalidation fails outside that owning scope. This does not
// establish ASR participation, authorize target writes or prove bootability.
// No source mutation, registry load, live fallback, mounting or file copying.
[[nodiscard]] clonecore::Result<std::unique_ptr<ICloneSourceRegisteredWinReSnapshot>>
open_clone_source_registered_winre_snapshot(
    const CloneSourceWinReSnapshotRequest& recovery,
    const CloneWinReSnapshotVolume& system, CloneSourceSnapshotGuard guard);

}  // namespace ytec::bootrepair
