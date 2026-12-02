#pragma once

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <span>

namespace ytec::vssrequester::detail {

inline constexpr GUID efi_partition_type{
    0xc12a7328, 0xf81f, 0x11d2, {0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b}};

struct EspPartition final {
  GUID id{};
  GUID type{};
  DWORD number{};
  std::uint64_t offset{};
  std::uint64_t length{};
  std::uint64_t attributes{};
  bool operator==(const EspPartition&) const noexcept = default;
};

struct EspVolume final {
  DWORD disk_number{};
  EspPartition partition;
  bool operator==(const EspVolume&) const noexcept = default;
};

struct EspDiskIdentity final {
  DWORD number{};
  GUID id{};
  std::uint64_t length{};
  DWORD logical_sector{};
  bool operator==(const EspDiskIdentity&) const noexcept = default;
};

[[nodiscard]] inline bool matches_bound_esp_disk(const EspDiskIdentity& expected,
    std::span<const EspPartition> expected_layout, const EspDiskIdentity& actual,
    std::span<const EspPartition> actual_layout) noexcept {
  return expected == actual && std::equal(expected_layout.begin(), expected_layout.end(),
      actual_layout.begin(), actual_layout.end());
}

// Independent volume and physical-layout observations must agree. These values
// describe a topology only. They do not create a handle or authorize a read.
[[nodiscard]] inline bool matches_esp_source(const EspVolume& esp,
    std::span<const EspVolume> volumes, DWORD disk_number, const GUID& disk_id,
    std::uint64_t disk_size, DWORD sector_size,
    std::span<const EspPartition> partitions) noexcept {
  if (disk_id == GUID{} || disk_number == MAXDWORD || esp.disk_number != disk_number ||
      esp.partition.type != efi_partition_type || volumes.empty() ||
      (sector_size != 512 && sector_size != 4096) ||
      disk_size == 0 || disk_size % sector_size != 0) {
    return false;
  }
  std::size_t esp_count = 0;
  for (std::size_t i = 0; i < partitions.size(); ++i) {
    const auto& part = partitions[i];
    if (part.number == 0 || part.number == MAXDWORD || part.id == GUID{} ||
        part.type == GUID{} || part.offset == 0 || part.offset > disk_size ||
        part.length == 0 || part.length > disk_size - part.offset ||
        part.offset % sector_size != 0 || part.length % sector_size != 0) {
      return false;
    }
    if (part.type == efi_partition_type && (++esp_count != 1 || part != esp.partition)) {
      return false;
    }
    for (const auto& prior : partitions.first(i)) {
      if (part.number == prior.number || part.id == prior.id ||
          (part.offset < prior.offset + prior.length && prior.offset < part.offset + part.length)) {
        return false;
      }
    }
  }
  if (esp_count != 1) return false;
  for (std::size_t i = 0; i < volumes.size(); ++i) {
    const auto& volume = volumes[i];
    if (volume.disk_number != disk_number || volume.partition.type == efi_partition_type ||
        std::find(partitions.begin(), partitions.end(), volume.partition) == partitions.end()) {
      return false;
    }
    for (const auto& prior : volumes.first(i)) {
      if (prior.partition.id == volume.partition.id) return false;
    }
  }
  return true;
}
}
