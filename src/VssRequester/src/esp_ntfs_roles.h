#pragma once

#include "esp_source_topology.h"
#include "ytec/vssrequester/workflow.h"

#include <optional>
#include <string_view>

namespace ytec::vssrequester::detail {

inline constexpr std::wstring_view winre_system_directory = LR"(\Windows\System32\Recovery)";
inline constexpr std::wstring_view winre_recovery_directory = LR"(\Recovery\WindowsRE)";

[[nodiscard]] inline bool equal_ntfs_path(std::wstring_view left, std::wstring_view right) noexcept {
  return !left.empty() && left.size() == right.size() && left.size() <= 256U &&
      CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
          right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

[[nodiscard]] inline bool valid_ntfs_extent(const EspVolume& volume, DWORD disk_number) noexcept {
  return disk_number != MAXDWORD && volume.disk_number == disk_number &&
      volume.partition.type != efi_partition_type && volume.partition.id != GUID{} &&
      volume.partition.offset != 0 && volume.partition.length != 0;
}

// Same-index observations were obtained from the owning requester's mapping
// names. These selections cannot open a device or change the pinned set.
[[nodiscard]] inline std::optional<std::size_t> esp_ntfs_windows_role(
    std::span<const SnapshotMapping> mappings, std::span<const EspVolume> volumes,
    DWORD disk_number, std::wstring_view windows_name) noexcept {
  if (windows_name.size() != 49U || mappings.size() != volumes.size() || mappings.size() > 64U) return {};
  std::optional<std::size_t> selected;
  for (std::size_t i = 0; i < mappings.size(); ++i) {
    if (!equal_ntfs_path(windows_name, mappings[i].original_volume_guid_path)) continue;
    if (selected || !valid_ntfs_extent(volumes[i], disk_number)) return {};
    selected = i;
  }
  return selected;
}

struct EspNtfsLocation final {
  GUID disk_id{};
  std::uint32_t mbr_signature{};
  std::uint64_t offset{};
  std::wstring_view directory;
};

struct EspNtfsRecoveryRole final {
  std::size_t index{};
  std::wstring_view directory;
};

// The XML location can nominate a candidate only where the entire extent is
// already present in the independently observed GPT and the owned set.
[[nodiscard]] inline std::optional<EspNtfsRecoveryRole> esp_ntfs_recovery_role(
    std::span<const EspVolume> volumes, DWORD disk_number, const GUID& disk_id,
    std::size_t windows_index, const EspNtfsLocation& location) noexcept {
  if (volumes.size() > 64U || windows_index >= volumes.size() ||
      !valid_ntfs_extent(volumes[windows_index], disk_number) || disk_id == GUID{} ||
      location.disk_id != disk_id || location.mbr_signature != 0 || location.offset == 0) return {};
  const bool system_directory = equal_ntfs_path(location.directory, winre_system_directory);
  if (!system_directory && !equal_ntfs_path(location.directory, winre_recovery_directory)) return {};
  const auto fixed_directory = system_directory ? winre_system_directory : winre_recovery_directory;
  std::optional<EspNtfsRecoveryRole> selected;
  for (std::size_t i = 0; i < volumes.size(); ++i) {
    if (volumes[i].partition.offset != location.offset) continue;
    if (selected || !valid_ntfs_extent(volumes[i], disk_number) ||
        (system_directory && i != windows_index)) return {};
    selected = EspNtfsRecoveryRole{i, fixed_directory};
  }
  return selected;
}

}
