#pragma once

#include "ytec/windowsapp/online_direct_clone.h"
#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include "ytec/bootrepair/winre_metadata_windows.h"

namespace ytec::windowsapp {

// Mapping and digest values only. This does not own a VSS epoch, ESP buffer,
// NTFS handles or target. The callback must retain and revalidate all inputs
// while opening the recovery files and binding their BCD/XML registration.
struct OnlineDirectGptCaptureValues final {
  bootrepair::CloneSourceWinReSnapshotRequest request;
  bootrepair::CloneSourceGptSnapshotEvidence evidence;
};

[[nodiscard]] clonecore::Result<OnlineDirectGptCaptureValues>
build_online_direct_gpt_capture_values(
    const vssrequester::SnapshotCopyContext& context,
    const OnlineDirectSourceLayout& layout,
    const bootrepair::CloneSourceWinReState& source_winre,
    const diskmodel::DiskInfo& reviewed_source);

// Callback-scoped ownership of one ASR-bound ESP/BCD delivery and the NTFS
// recovery handles from the same VSS set. The caller must keep the owning
// callback, context and physical-source guard alive. This read-only proof
// grants no target-write, publication or restart authority; in-use BCD.LOG
// logical contents remain unverified.
struct OnlineDirectGptOwnedCapture final {
  OnlineDirectGptCaptureValues values;
  std::unique_ptr<bootrepair::ICloneSourceWinReSnapshot> held_recovery;
  bootrepair::CloneSourceGptCoherence coherence;
  bootrepair::UefiClonedSourceBootGraph source_boot_graph;
  vssrequester::CallbackEspDelivery delivery;

  [[nodiscard]] clonecore::Status revalidate_recovery_owner(
      const bootrepair::ICloneSourceWinReSnapshot* expected) const;
};

[[nodiscard]] clonecore::Result<OnlineDirectGptOwnedCapture>
open_online_direct_owned_gpt_capture(
    const vssrequester::SnapshotCopyContext& context,
    const OnlineDirectSourceLayout& layout,
    const bootrepair::CloneSourceWinReState& source_winre,
    const diskmodel::DiskInfo& reviewed_source,
    vssrequester::CallbackEspDelivery&& delivery,
    const bootrepair::CloneSourceSnapshotGuard& owner_guard);

// Callback-scoped bridge from the active, ASR-bound source capture to a
// separately sealed target ESP BCD and held target XML/WIM/SDI. Rechecks the
// source epoch and GPT registration on both sides of the native XML builder.
// The returned bytes are not staged or published; caller retains both owners.
[[nodiscard]] clonecore::Result<std::vector<std::byte>>
prepare_online_direct_owned_gpt_xml(
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& source,
    const bootrepair::CloneSourceSnapshotGuard& source_guard,
    bootrepair::IWindowsEspBcdEditedStore& target_bcd,
    bootrepair::IWindowsWinReRecoveryInputs& target_recovery,
    bootrepair::IWinReRegistrationTargetGuard& target_guard);

// Transfers the active same-set source owner and exact target holds into a
// native private stage, including a separate Recovery XML when present.
// The caller must keep the VSS callback,
// source capture and both guards alive through publication. This function
// neither renames live BCD/XML nor creates a journal; a separate owned
// publication handoff is required.
[[nodiscard]] clonecore::Result<std::unique_ptr<bootrepair::IWindowsEspBcdXmlStagedPair>>
stage_online_direct_owned_gpt_bcd_xml(
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& source,
    const bootrepair::CloneSourceSnapshotGuard& source_guard,
    std::unique_ptr<bootrepair::IWindowsEspBcdEditedStore> target_bcd,
    std::unique_ptr<bootrepair::IWindowsWinReRecoveryInputs> target_recovery,
    bootrepair::IWinReRegistrationTargetGuard& target_guard);

}  // namespace ytec::windowsapp
