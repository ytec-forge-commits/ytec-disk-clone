#pragma once

#include "ytec/clonecore/result.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace ytec::bootrepair {
// GUID bytes use the Windows on-disk GUID layout, not textual byte order.
using BcdDeviceGuid=std::array<std::byte,16>;
struct BcdMbrPartitionReference final {
  std::uint32_t signature{};
  std::uint64_t offset{};
  bool operator==(const BcdMbrPartitionReference&) const noexcept=default;
};
struct BcdGptPartitionReference final {
  BcdDeviceGuid disk_guid{};
  BcdDeviceGuid partition_guid{};
  bool operator==(const BcdGptPartitionReference&) const noexcept=default;
};
using BcdPartitionReference=std::variant<BcdMbrPartitionReference,BcdGptPartitionReference>;
enum class BcdDeviceReferenceKind : std::uint8_t { partition,ramdisk_file };
struct BcdDeviceReference final {
  BcdDeviceReferenceKind kind{BcdDeviceReferenceKind::partition};
  BcdPartitionReference partition;
  BcdDeviceGuid additional_options{};
  std::wstring relative_file_path;
};

// Fixed storage for the shared wire decoder, usable inside a bounded
// acquisition without allocating a string or constructing a localized error.
struct BcdDeviceReferenceFields final {
    BcdDeviceReferenceKind kind{BcdDeviceReferenceKind::partition};
    BcdPartitionReference partition;
    BcdDeviceGuid additional_options{};
    std::array<wchar_t, (512U - 140U - 2U) / 2U> path{};
    std::size_t path_length{};
    [[nodiscard]] std::wstring_view relative_file_path() const noexcept {
      return {path.data(), path_length};
    }
};

[[nodiscard]] std::optional<BcdDeviceReferenceFields> decode_bcd_device_reference(
    std::uint32_t registry_type, std::span<const std::byte> bytes) noexcept;

// Pure bounded decoder for observed qualified-partition and WinRE ramdisk
// wire profiles. Microsoft WMI supplies independent typed oracle semantics;
// its documented type/style enums must NOT be assumed to be raw wire layouts.
// Unknown/reserved variants fail closed. No hive is loaded into the registry,
// no device/path is opened and no authority or physical-target proof is granted.
[[nodiscard]] clonecore::Result<BcdDeviceReference> parse_bcd_device_reference(
    std::uint32_t registry_type,std::span<const std::byte> bytes);

// Exact logical partition association only. The caller must derive expected
// from the reviewed layout and independently reidentify/hold the physical
// target; neither a disk number nor untrusted BCD data supplies that authority.
[[nodiscard]] clonecore::Status validate_bcd_partition_reference(
    const BcdDeviceReference& observed,const BcdPartitionReference& expected);
}  // namespace ytec::bootrepair
