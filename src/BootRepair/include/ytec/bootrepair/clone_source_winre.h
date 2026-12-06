#pragma once

#include "ytec/bootrepair/system_volume_mount.h"
#include "ytec/bootrepair/winre_diagnostic.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ytec::bootrepair {

struct CloneWinReFileContent final {
  std::uint64_t length{};
  std::array<std::byte, 32> sha256{};
  bool operator==(const CloneWinReFileContent&) const = default;
};

struct CloneSourceWinReSnapshotContent final {
  std::wstring snapshot_set_id;
  // XML / WIM / SDI, acquired and held inside the owning VSS callback.
  std::array<CloneWinReFileContent, 3> files;
  std::optional<CloneWinReFileContent> recovery_xml;
};

struct RunningWinReStatus final {
  WinReEnablement enablement{WinReEnablement::unknown};
  std::optional<WinReRegisteredLocation> registered_location;
};

// A read-only, point-in-time observation, not VSS content, registration,
// publication, restart authority, WIM validity or proof of target bootability.
struct CloneSourceWinReState final {
  clonecore::StableDiskIdentity source;
  WinReEnablement enablement{WinReEnablement::unknown};
  std::uint64_t windows_partition_offset{};
  std::optional<std::uint64_t> registered_partition_offset;
  std::optional<WinReRegisteredPathKind> registered_path_kind;
  // Optional content evidence, populated only after active snapshot acquisition.
  // The value alone grants no I/O, publication or persistent restart authority.
  std::optional<CloneSourceWinReSnapshotContent> snapshot_content;
};

class IRunningWindowsWinReProbe {
 public:
  virtual ~IRunningWindowsWinReProbe() = default;
  [[nodiscard]] virtual clonecore::Result<BootVolumeObservation>
  observe_running_windows_volume_read_only() = 0;
  // Native adapter uses the current Microsoft-signed System32 REAgentC /info
  // without /target. It never opens a reported registration path or WIM.
  [[nodiscard]] virtual clonecore::Result<RunningWinReStatus>
  inspect_running_status_read_only() = 0;
};

// Low-level fixed /info adapter for synthetic trust/process tests. Production
// resolves directory using GetSystemDirectoryW. This does not bind an OS disk.
[[nodiscard]] clonecore::Result<RunningWinReStatus> inspect_running_winre_status(
    const std::wstring& trusted_system_directory,
    IExecutableTrustVerifier& trust, IProcessRunner& terminal_runner);

[[nodiscard]] clonecore::Status validate_clone_source_winre_state(
    const CloneSourceWinReState& state, const diskmodel::DiskInfo& reviewed_source);

// Reidentifies the reviewed source and unchanged layout before/after the child,
// and binds the running Windows volume to one exact NTFS source partition on
// both sides. Disabled is preserved independently of registration location.
[[nodiscard]] clonecore::Result<CloneSourceWinReState> inspect_clone_source_winre(
    const diskmodel::DiskInfo& reviewed_source,
    diskmodel::IDiskInventoryProvider& inventory, IRunningWindowsWinReProbe& probe);

[[nodiscard]] clonecore::Result<CloneSourceWinReState>
inspect_clone_source_winre_with_windows_apis(const diskmodel::DiskInfo& reviewed_source);

}  // namespace ytec::bootrepair
