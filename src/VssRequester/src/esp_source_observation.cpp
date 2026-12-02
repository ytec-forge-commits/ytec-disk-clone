#include "esp_source_observation.h"

#include <winioctl.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

namespace ytec::vssrequester::detail {
namespace {
constexpr std::size_t max_partitions = 128;
constexpr std::size_t max_snapshot_volumes = 64;
constexpr DWORD device_share = FILE_SHARE_READ | FILE_SHARE_WRITE;

class Device final {
 public:
  explicit Device(const wchar_t* path)
      : handle_(CreateFileW(path, GENERIC_READ, device_share, nullptr, OPEN_EXISTING, 0, nullptr)) {}
  ~Device() { if (valid()) static_cast<void>(close()); }
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  [[nodiscard]] bool valid() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
  [[nodiscard]] HANDLE get() const noexcept { return handle_; }
  [[nodiscard]] bool close() noexcept {
    return CloseHandle(std::exchange(handle_, INVALID_HANDLE_VALUE)) != FALSE;
  }
 private:
  HANDLE handle_;
};

template<class T>
bool query(HANDLE device, DWORD request, T& record, DWORD& error) noexcept {
  DWORD returned = 0;
  if (!DeviceIoControl(device, request, nullptr, 0, &record,
          static_cast<DWORD>(sizeof(record)), &returned, nullptr)) {
    error = GetLastError();
    return false;
  }
  if (returned == sizeof(record)) return true;
  error = ERROR_INVALID_DATA;
  return false;
}

EspPartition partition_from(const PARTITION_INFORMATION_EX& info) noexcept {
  return {
    .id = info.Gpt.PartitionId, .type = info.Gpt.PartitionType, .number = info.PartitionNumber,
    .offset = static_cast<std::uint64_t>(info.StartingOffset.QuadPart),
    .length = static_cast<std::uint64_t>(info.PartitionLength.QuadPart),
    .attributes = info.Gpt.Attributes,
  };
}

bool observe_volume(const wchar_t* path, bool require_fat32, EspVolume& result, DWORD& error,
                    DWORD* volume_serial = nullptr) {
  Device volume(path);
  if (!volume.valid()) { error = GetLastError(); return false; }
  VOLUME_DISK_EXTENTS extents{};
  STORAGE_DEVICE_NUMBER device{};
  PARTITION_INFORMATION_EX partition{};
  if (!query(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, extents, error) ||
      !query(volume.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, device, error) ||
      !query(volume.get(), IOCTL_DISK_GET_PARTITION_INFO_EX, partition, error)) {
    return false;
  }
  if (extents.NumberOfDiskExtents != 1 || device.DeviceType != FILE_DEVICE_DISK ||
      extents.Extents[0].DiskNumber != device.DeviceNumber ||
      partition.PartitionStyle != PARTITION_STYLE_GPT ||
      device.PartitionNumber != partition.PartitionNumber ||
      partition.StartingOffset.QuadPart <= 0 || partition.PartitionLength.QuadPart <= 0 ||
      extents.Extents[0].StartingOffset.QuadPart != partition.StartingOffset.QuadPart ||
      extents.Extents[0].ExtentLength.QuadPart != partition.PartitionLength.QuadPart) {
    error = ERROR_INVALID_DATA;
    return false;
  }
  if (require_fat32) {
    wchar_t filesystem[32]{};
    DWORD serial = 0;
    if (!GetVolumeInformationByHandleW(volume.get(), nullptr, 0, &serial, nullptr, nullptr,
            filesystem, static_cast<DWORD>(std::size(filesystem)))) {
      error = GetLastError();
      return false;
    }
    if (std::wstring_view(filesystem, 5) != L"FAT32" || filesystem[5] != L'\0') {
      error = ERROR_UNRECOGNIZED_VOLUME;
      return false;
    }
    if (volume_serial) *volume_serial = serial;
  }
  if (!volume.close()) { error = GetLastError(); return false; }
  result = {device.DeviceNumber, partition_from(partition)};
  return true;
}

bool observe_layout(DWORD index, EspSourceObservation& output, DWORD& error) {
  const std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(index);
  Device disk(path.c_str());
  if (!disk.valid()) { error = GetLastError(); return false; }
  STORAGE_DEVICE_NUMBER device{};
  GET_LENGTH_INFORMATION length{};
  DISK_GEOMETRY geometry{};
  if (!query(disk.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, device, error) ||
      !query(disk.get(), IOCTL_DISK_GET_LENGTH_INFO, length, error) ||
      !query(disk.get(), IOCTL_DISK_GET_DRIVE_GEOMETRY, geometry, error)) {
    return false;
  }
  if (device.DeviceType != FILE_DEVICE_DISK || device.DeviceNumber != index ||
      length.Length.QuadPart <= 0) {
    error = ERROR_INVALID_DATA;
    return false;
  }

  constexpr auto prefix = offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry);
  constexpr auto entry_size = sizeof(PARTITION_INFORMATION_EX);
  using LayoutBuffer = std::array<std::byte, prefix + max_partitions * entry_size>;
  auto storage = std::make_unique<LayoutBuffer>();
  DWORD returned = 0;
  if (!DeviceIoControl(disk.get(), IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, storage->data(),
          static_cast<DWORD>(storage->size()), &returned, nullptr)) {
    error = GetLastError();
    return false;
  }
  if (returned < prefix || returned > storage->size()) { error = ERROR_INVALID_DATA; return false; }
  DRIVE_LAYOUT_INFORMATION_EX header{};
  std::memcpy(&header, storage->data(), prefix);
  if (header.PartitionStyle != PARTITION_STYLE_GPT || header.PartitionCount == 0 ||
      header.PartitionCount > max_partitions || header.PartitionCount > (returned - prefix) / entry_size) {
    error = ERROR_INVALID_DATA;
    return false;
  }
  output.layout.clear();
  output.layout.reserve(header.PartitionCount);
  for (DWORD i = 0; i < header.PartitionCount; ++i) {
    PARTITION_INFORMATION_EX entry{};
    std::memcpy(&entry, storage->data() + prefix + i * entry_size, entry_size);
    if (entry.PartitionStyle != PARTITION_STYLE_GPT || entry.StartingOffset.QuadPart <= 0 ||
        entry.PartitionLength.QuadPart <= 0) {
      error = ERROR_INVALID_DATA;
      return false;
    }
    output.layout.push_back(partition_from(entry));
  }
  if (!disk.close()) { error = GetLastError(); return false; }
  output.disk_id = header.Gpt.DiskId;
  output.disk_length = static_cast<std::uint64_t>(length.Length.QuadPart);
  output.logical_sector = geometry.BytesPerSector;
  return true;
}

clonecore::Result<EspSourceObservation> refused(DWORD error) {
  return clonecore::Result<EspSourceObservation>::failure({
      clonecore::ErrorCode::identity_mismatch, error,
      L"VSS ESP source binding",
      L"EFIとSnapshot元のGPT配置を確認できません。 / EFI and snapshot source GPT geometry could not be verified."});
}
}

clonecore::Result<EspSourceObservation> observe_esp_source(
    std::wstring_view asr_volume, std::span<const SnapshotMapping> mappings) {
  // The caller has already validated ASR and VSS names on the owning backend.
  if (mappings.empty() || mappings.size() > max_snapshot_volumes) return refused(ERROR_INVALID_DATA);
  EspSourceObservation result;
  DWORD error = ERROR_INVALID_DATA;
  const std::wstring alias(asr_volume);
  if (!observe_volume(alias.c_str(), true, result.esp, error, &result.volume_serial)) return refused(error);
  result.volumes.reserve(mappings.size());
  for (const auto& mapping : mappings) {
    std::wstring path = mapping.original_volume_guid_path;
    if (path.empty() || path.back() != L'\\') return refused(ERROR_INVALID_DATA);
    path.pop_back();
    EspVolume volume{};
    if (!observe_volume(path.c_str(), false, volume, error)) return refused(error);
    if (volume.disk_number != result.esp.disk_number) return refused(ERROR_INVALID_DATA);
    result.volumes.push_back(volume);
  }
  if (!observe_layout(result.esp.disk_number, result, error)) return refused(error);
  if (!matches_esp_source(result.esp, result.volumes, result.esp.disk_number, result.disk_id,
          result.disk_length, result.logical_sector, result.layout)) {
    return refused(ERROR_INVALID_DATA);
  }
  return clonecore::Result<EspSourceObservation>::success(std::move(result));
}
}
