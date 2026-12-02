#pragma once

#include "ytec/bootrepair/winre_bcd_stage_windows.h"

namespace ytec::bootrepair {

// Pure comparison of the two legal native Volume GUID root spellings, with
// or without the final separator. No drive aliases or child paths are accepted.
// A string match does not establish a physical target binding.
[[nodiscard]] clonecore::Status validate_cloned_winre_root_observation(
    std::wstring_view expected_root,std::wstring_view observed_handle_path);

struct ClonedWinReTargetLayoutRequest final {
  CloneSourceWinReState source;
  clonecore::StableDiskIdentity expected_target;
  diskmodel::DiskInfo observed_target;
  // Independently observed volume roots, with their serials. No mount aliases
  // or relative directories. The native consumer rebinds every physical extent.
  std::vector<WinReMetadataDirectoryBinding> volume_roots;
  std::uint64_t system_partition_offset{};
  std::array<std::byte,16> transaction_id{};
  std::wstring new_recovery_guid;
  std::wstring new_options_guid;
};

// Pure exact-layout Enabled-source bridge. Derives logical MBR/GPT references
// and fixed BCD/Windows/recovery locations from a reviewed target layout.
// Rejects ambiguous extents, aliases, changed identity and unknown profiles.
// The result grants no I/O, snapshot, publication, restart or boot authority.
// GPT/FAT32 mapping is represented honestly; native FAT32 publication remains
// a separate required backend. Disabled and relocated/shrunken layouts require
// their own explicit policy/mapping rather than an inferred offset here.
[[nodiscard]] clonecore::Result<WindowsClonedWinRePreparationRequest>
build_cloned_winre_target_request(const ClonedWinReTargetLayoutRequest& request);

// Derives the request above and enters the native holding/preparation backend.
// The guard must outlive the returned context and own the confirmed operation.
// No live publication or journal is performed. FAT32 is rejected by the native
// backend, preserving its real filesystem rather than relabeling it as NTFS.
[[nodiscard]] clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_target(const ClonedWinReTargetLayoutRequest& request,
    IWinReRegistrationTargetGuard& guard);

// Native adapter for the clone finalizer's independently reviewed selection.
// Reidentifies the whole target layout before/after read-only root observations,
// derives serials from root handles and creates fresh transaction/BCD IDs.
// It never mounts a volume, brings a disk online, publishes live names or adopts
// an old transaction. The caller keeps the reviewed target online and the owning
// layout guard alive through preparation/publication. Current backend: NTFS.
[[nodiscard]] clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_target_from_selection(
    const CloneSourceWinReState& source,
    const clonecore::StableDiskIdentity& expected_target,
    const diskmodel::DiskInfo& reviewed_target,
    std::uint64_t system_partition_offset,
    IWinReRegistrationTargetGuard& guard);

}  // namespace ytec::bootrepair
