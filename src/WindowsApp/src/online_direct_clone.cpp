#include "ytec/windowsapp/online_direct_clone.h"
#include "ytec/windowsapp/online_direct_gpt_capture_values.h"

#include "ytec/bootrepair/clone_boot_finalization.h"
#include "ytec/vssrequester/asr_bcd.h"

#include "ytec/clonecore/gpt.h"
#include "ytec/clonecore/mbr.h"
#include "ytec/clonecore/offline_mbr_clone.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/clonecore/windows_volume_bitmap.h"
#include "ytec/imageformat/tsumugi_physical_restore.h"

#include <Windows.h>
#include <winioctl.h>
#include <objbase.h>
#include <cstring>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cwctype>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace ytec::windowsapp {
namespace {

bool all_zero(const imageformat::Sha256Digest& value) noexcept {
  return std::all_of(value.begin(), value.end(), [](const std::byte byte) {
    return byte == std::byte{0};
  });
}

clonecore::Error direct_error(
    const clonecore::ErrorCode code,
    const DWORD native_code,
    std::wstring operation,
    std::wstring message) {
  return clonecore::Error{
      .code = code,
      .native_code = native_code,
      .operation = std::move(operation),
      .message = std::move(message),
  };
}

bool checked_add(
    const std::uint64_t left,
    const std::uint64_t right,
    std::uint64_t& result) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) {
    return false;
  }
  result = left + right;
  return true;
}

bool checked_multiply(
    const std::uint64_t left,
    const std::uint64_t right,
    std::uint64_t& result) noexcept {
  if (left != 0 &&
      right > std::numeric_limits<std::uint64_t>::max() / left) {
    return false;
  }
  result = left * right;
  return true;
}

bool equals_case_insensitive(
    const std::wstring_view left,
    const std::wstring_view right) {
  return left.size() == right.size() &&
      std::equal(
          left.begin(),
          left.end(),
          right.begin(),
          [](const wchar_t lhs, const wchar_t rhs) {
            return std::towlower(lhs) == std::towlower(rhs);
          });
}

bool is_hex(const wchar_t value) noexcept {
  return (value >= L'0' && value <= L'9') ||
      (value >= L'a' && value <= L'f') ||
      (value >= L'A' && value <= L'F');
}

bool is_canonical_volume_guid_path(std::wstring_view path) noexcept {
  constexpr std::wstring_view prefix = L"\\\\?\\Volume{";
  if (!path.starts_with(prefix) || !path.ends_with(L'\\')) {
    return false;
  }
  path.remove_suffix(1U);
  if (!path.ends_with(L'}') || path.size() != prefix.size() + 37U) {
    return false;
  }
  const auto body = path.substr(prefix.size(), 36U);
  for (std::size_t index = 0U; index < body.size(); ++index) {
    const bool hyphen = index == 8U || index == 13U || index == 18U ||
        index == 23U;
    if ((hyphen && body[index] != L'-') ||
        (!hyphen && !is_hex(body[index]))) {
      return false;
    }
  }
  return true;
}

std::wstring trim_volume_root_slash(std::wstring path) {
  if (!path.empty() && path.back() == L'\\') {
    path.pop_back();
  }
  return path;
}

struct ExactVolumeExtent final {
  std::uint32_t disk_number{};
  std::uint64_t offset{};
  std::uint64_t length{};
};

clonecore::Result<ExactVolumeExtent> query_exact_volume_extent(
    const HANDLE volume) {
  std::vector<std::byte> buffer(64U * 1024U);
  DWORD returned = 0U;
  if (DeviceIoControl(
          volume,
          IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
          nullptr,
          0U,
          buffer.data(),
          static_cast<DWORD>(buffer.size()),
          &returned,
          nullptr) == FALSE) {
    return clonecore::Result<ExactVolumeExtent>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::query_failed,
            L"オンラインFAT/exFAT Volume extent照会",
            GetLastError()));
  }
  constexpr std::size_t header = offsetof(VOLUME_DISK_EXTENTS, Extents);
  if (returned < header + sizeof(DISK_EXTENT)) {
    return clonecore::Result<ExactVolumeExtent>::failure(direct_error(
        clonecore::ErrorCode::invalid_data,
        ERROR_INVALID_DATA,
        L"オンラインFAT/exFAT Volume extent応答",
        L"Volume extent応答が固定headerより短いです"));
  }
  const auto* extents =
      reinterpret_cast<const VOLUME_DISK_EXTENTS*>(buffer.data());
  if (extents->NumberOfDiskExtents != 1U ||
      extents->Extents[0].StartingOffset.QuadPart < 0 ||
      extents->Extents[0].ExtentLength.QuadPart <= 0) {
    return clonecore::Result<ExactVolumeExtent>::failure(direct_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_NOT_SUPPORTED,
        L"オンラインFAT/exFAT Volume extent一意性",
        L"Volumeを単一の正の物理範囲へ拘束できません"));
  }
  return clonecore::Result<ExactVolumeExtent>::success({
      .disk_number = extents->Extents[0].DiskNumber,
      .offset = static_cast<std::uint64_t>(
          extents->Extents[0].StartingOffset.QuadPart),
      .length = static_cast<std::uint64_t>(
          extents->Extents[0].ExtentLength.QuadPart),
  });
}

clonecore::Result<clonecore::ByteRange> make_partition_range(
    const std::uint64_t first_lba,
    const std::uint64_t sector_count,
    const std::uint32_t sector_size,
    const std::uint64_t disk_size,
    const std::wstring_view operation) {
  std::uint64_t offset{};
  std::uint64_t length{};
  std::uint64_t end{};
  if (sector_count == 0 ||
      !checked_multiply(first_lba, sector_size, offset) ||
      !checked_multiply(sector_count, sector_size, length) ||
      !checked_add(offset, length, end) || end > disk_size) {
    return clonecore::Result<clonecore::ByteRange>::failure(direct_error(
        clonecore::ErrorCode::invalid_data,
        ERROR_ARITHMETIC_OVERFLOW,
        std::wstring(operation),
        L"パーティション位置がオーバーフローまたはディスク境界外です"));
  }
  return clonecore::Result<clonecore::ByteRange>::success(
      clonecore::ByteRange{.offset = offset, .length = length});
}

clonecore::Status validate_boot_read(
    const clonecore::ISourceDiskReader& source,
    const clonecore::ByteRange& range,
    const bool ntfs) {
  const auto boot = source.read(
      range.offset, source.logical_sector_size());
  if (!boot) {
    return clonecore::Status::failure(boot.error());
  }
  if (boot.value().size() != source.logical_sector_size()) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::io_failed,
        ERROR_HANDLE_EOF,
        L"オンライン直接クローン ブートセクター読取り",
        L"コピー元から論理セクターを完全に読み取れませんでした"));
  }
  if (ntfs) {
    const auto geometry = clonecore::parse_ntfs_geometry(
        boot.value(), source.logical_sector_size(), range.length);
    return geometry ? clonecore::success_status()
                    : clonecore::Status::failure(geometry.error());
  }
  return clonecore::validate_fat32_boot_sector(
      boot.value(), source.logical_sector_size(), range.length);
}

clonecore::Result<clonecore::BasicDataFileSystem>
classify_basic_file_system_read(
    const clonecore::ISourceDiskReader& source,
    const clonecore::ByteRange& range) {
  const auto boot = source.read(range.offset, source.logical_sector_size());
  if (!boot) {
    return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
        boot.error());
  }
  if (boot.value().size() != source.logical_sector_size()) {
    return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
        direct_error(
            clonecore::ErrorCode::io_failed,
            ERROR_HANDLE_EOF,
            L"オンライン基本データ ブートセクター読取り",
            L"コピー元から論理セクターを完全に読み取れませんでした"));
  }
  const auto identified = clonecore::classify_basic_data_file_system(
      boot.value(), source.logical_sector_size(), range.length);
  if (!identified ||
      identified.value() == clonecore::BasicDataFileSystem::ntfs) {
    return identified;
  }

  std::uint64_t declared_volume_bytes{};
  if (identified.value() == clonecore::BasicDataFileSystem::fat32) {
    const auto geometry = clonecore::parse_fat32_geometry(
        boot.value(), source.logical_sector_size(), range.length);
    if (!geometry) {
      return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
          geometry.error());
    }
    if (!checked_multiply(
            geometry.value().total_sectors,
            geometry.value().bytes_per_sector,
            declared_volume_bytes)) {
      return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
          direct_error(
              clonecore::ErrorCode::invalid_data,
              ERROR_ARITHMETIC_OVERFLOW,
              L"オンラインFAT32 Volume境界",
              L"FAT32宣言容量を安全に計算できません"));
    }
  } else {
    const auto geometry = clonecore::parse_exfat_geometry(
        boot.value(), source.logical_sector_size(), range.length);
    if (!geometry) {
      return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
          geometry.error());
    }
    if (!checked_multiply(
            geometry.value().total_sectors,
            geometry.value().bytes_per_sector,
            declared_volume_bytes)) {
      return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
          direct_error(
              clonecore::ErrorCode::invalid_data,
              ERROR_ARITHMETIC_OVERFLOW,
              L"オンラインexFAT Volume境界",
              L"exFAT宣言容量を安全に計算できません"));
    }
  }
  if (declared_volume_bytes != range.length) {
    return clonecore::Result<clonecore::BasicDataFileSystem>::failure(
        direct_error(
            clonecore::ErrorCode::unsupported_layout,
            ERROR_NOT_SUPPORTED,
            L"オンラインFAT/exFAT Volume境界",
            L"排他lockで固定できるVolume宣言範囲がパーティション全体と一致しません"));
  }
  return identified;
}

clonecore::Result<std::size_t> find_binding(
    const std::uint32_t partition_index,
    const std::span<const clonecore::VolumeBitmapBinding> bindings,
    const std::span<const std::uint8_t> used) {
  std::size_t found = bindings.size();
  for (std::size_t index = 0; index < bindings.size(); ++index) {
    if (bindings[index].partition_entry_index != partition_index) {
      continue;
    }
    if (found != bindings.size() || used[index] != 0 ||
        bindings[index].volume_device_path.empty()) {
      return clonecore::Result<std::size_t>::failure(direct_error(
          clonecore::ErrorCode::identity_mismatch,
          ERROR_DUP_NAME,
          L"オンライン直接クローン Volume対応",
          L"NTFSパーティションへのVolume対応が空または重複しています"));
    }
    found = index;
  }
  if (found == bindings.size()) {
    return clonecore::Result<std::size_t>::failure(direct_error(
        clonecore::ErrorCode::identity_mismatch,
        ERROR_NOT_FOUND,
        L"オンライン直接クローン Volume対応",
        L"NTFSパーティションに対応するVolume GUIDがありません"));
  }
  return clonecore::Result<std::size_t>::success(found);
}

clonecore::Status reject_unused_or_duplicate_bindings(
    const std::span<const clonecore::VolumeBitmapBinding> bindings,
    const std::span<const std::uint8_t> used) {
  for (std::size_t index = 0; index < bindings.size(); ++index) {
    if (used[index] == 0) {
      return clonecore::Status::failure(direct_error(
          clonecore::ErrorCode::identity_mismatch,
          ERROR_INVALID_DATA,
          L"オンライン直接クローン Volume対応件数",
          L"パーティション計画にないVolume対応が含まれています"));
    }
    for (std::size_t previous = 0; previous < index; ++previous) {
      if (equals_case_insensitive(
              bindings[index].volume_device_path,
              bindings[previous].volume_device_path)) {
        return clonecore::Status::failure(direct_error(
            clonecore::ErrorCode::identity_mismatch,
            ERROR_DUP_NAME,
            L"オンライン直接クローン Volume重複",
            L"複数パーティションが同じVolume GUIDを示しています"));
      }
    }
  }
  return clonecore::success_status();
}

bool range_less(
    const clonecore::ByteRange& left,
    const clonecore::ByteRange& right) noexcept {
  return left.offset < right.offset;
}

clonecore::Status validate_layout_ranges(OnlineDirectSourceLayout& layout) {
  if (layout.snapshot_partitions.empty() && layout.locked_partitions.empty()) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_NOT_SUPPORTED,
        L"オンライン直接クローン 整合性対象",
        L"VSS Snapshotまたは排他Volume lockで固定できるパーティションがありません"));
  }
  std::sort(
      layout.snapshot_partitions.begin(),
      layout.snapshot_partitions.end(),
      [](const auto& left, const auto& right) {
        return left.disk_offset < right.disk_offset;
      });
  std::sort(
      layout.locked_partitions.begin(),
      layout.locked_partitions.end(),
      [](const auto& left, const auto& right) {
        return left.disk_offset < right.disk_offset;
      });
  std::sort(
      layout.static_physical_ranges.begin(),
      layout.static_physical_ranges.end(),
      range_less);
  std::uint64_t previous_end{};
  for (std::size_t index = 0;
       index < layout.snapshot_partitions.size(); ++index) {
    const auto& route = layout.snapshot_partitions[index];
    std::uint64_t end{};
    if (route.length == 0 || route.volume_guid_path.empty() ||
        !checked_add(route.disk_offset, route.length, end) ||
        (index != 0 && route.disk_offset < previous_end)) {
      return clonecore::Status::failure(direct_error(
          clonecore::ErrorCode::invalid_data,
          ERROR_INVALID_DATA,
          L"オンライン直接クローン Snapshot範囲",
          L"Snapshot対象範囲が空、重複、またはオーバーフローしています"));
    }
    previous_end = end;
  }
  previous_end = 0;
  for (std::size_t index = 0;
       index < layout.locked_partitions.size(); ++index) {
    const auto& route = layout.locked_partitions[index];
    std::uint64_t end{};
    if (route.length == 0 || route.volume_guid_path.empty() ||
        !checked_add(route.disk_offset, route.length, end) ||
        (index != 0 && route.disk_offset < previous_end)) {
      return clonecore::Status::failure(direct_error(
          clonecore::ErrorCode::invalid_data,
          ERROR_INVALID_DATA,
          L"オンライン直接クローン Volume lock範囲",
          L"Volume lock対象範囲が空、重複、またはオーバーフローしています"));
    }
    previous_end = end;
  }
  previous_end = 0;
  for (std::size_t index = 0;
       index < layout.static_physical_ranges.size(); ++index) {
    const auto& range = layout.static_physical_ranges[index];
    std::uint64_t end{};
    if (range.length == 0 || !checked_add(range.offset, range.length, end) ||
        (index != 0 && range.offset < previous_end)) {
      return clonecore::Status::failure(direct_error(
          clonecore::ErrorCode::invalid_data,
          ERROR_INVALID_DATA,
          L"オンライン直接クローン 固定領域",
          L"固定領域が空、重複、またはオーバーフローしています"));
    }
    previous_end = end;
  }
  for (const auto& snapshot : layout.snapshot_partitions) {
    const std::uint64_t snapshot_end =
        snapshot.disk_offset + snapshot.length;
    for (const auto& fixed : layout.static_physical_ranges) {
      const std::uint64_t fixed_end = fixed.offset + fixed.length;
      if (snapshot.disk_offset < fixed_end && fixed.offset < snapshot_end) {
        return clonecore::Status::failure(direct_error(
            clonecore::ErrorCode::invalid_data,
            ERROR_INVALID_DATA,
            L"オンライン直接クローン 読取り経路分離",
            L"Snapshot領域と物理固定領域が重複しています"));
      }
    }
    for (const auto& locked : layout.locked_partitions) {
      const std::uint64_t locked_end = locked.disk_offset + locked.length;
      if (snapshot.disk_offset < locked_end &&
          locked.disk_offset < snapshot_end) {
        return clonecore::Status::failure(direct_error(
            clonecore::ErrorCode::invalid_data,
            ERROR_INVALID_DATA,
            L"オンライン直接クローン 読取り経路分離",
            L"Snapshot領域とVolume lock領域が重複しています"));
      }
    }
  }
  for (const auto& locked : layout.locked_partitions) {
    const std::uint64_t locked_end = locked.disk_offset + locked.length;
    for (const auto& fixed : layout.static_physical_ranges) {
      const std::uint64_t fixed_end = fixed.offset + fixed.length;
      if (locked.disk_offset < fixed_end && fixed.offset < locked_end) {
        return clonecore::Status::failure(direct_error(
            clonecore::ErrorCode::invalid_data,
            ERROR_INVALID_DATA,
            L"オンライン直接クローン 読取り経路分離",
            L"Volume lock領域と物理固定領域が重複しています"));
      }
    }
  }
  return clonecore::success_status();
}

bool same_range(
    const clonecore::ByteRange& left,
    const clonecore::ByteRange& right) noexcept {
  return left.offset == right.offset && left.length == right.length;
}

bool same_source_layout(
    const OnlineDirectSourceLayout& left,
    const OnlineDirectSourceLayout& right) {
  if (left.partition_style != right.partition_style ||
      left.snapshot_partitions.size() != right.snapshot_partitions.size() ||
      left.locked_partitions.size() != right.locked_partitions.size() ||
      left.esp_partition.has_value() != right.esp_partition.has_value() ||
      left.static_physical_ranges.size() !=
          right.static_physical_ranges.size()) {
    return false;
  }
  if (left.esp_partition) {
    const auto& lhs = *left.esp_partition;
    const auto& rhs = *right.esp_partition;
    if (lhs.partition_index != rhs.partition_index ||
        lhs.disk_offset != rhs.disk_offset || lhs.length != rhs.length ||
        lhs.unique_guid != rhs.unique_guid) {
      return false;
    }
  }
  for (std::size_t index = 0;
       index < left.locked_partitions.size(); ++index) {
    const auto& lhs = left.locked_partitions[index];
    const auto& rhs = right.locked_partitions[index];
    if (lhs.partition_index != rhs.partition_index ||
        lhs.disk_offset != rhs.disk_offset || lhs.length != rhs.length ||
        lhs.file_system != rhs.file_system ||
        !equals_case_insensitive(
            lhs.volume_guid_path, rhs.volume_guid_path)) {
      return false;
    }
  }
  for (std::size_t index = 0;
       index < left.snapshot_partitions.size(); ++index) {
    const auto& lhs = left.snapshot_partitions[index];
    const auto& rhs = right.snapshot_partitions[index];
    if (lhs.partition_index != rhs.partition_index ||
        lhs.disk_offset != rhs.disk_offset || lhs.length != rhs.length ||
        !equals_case_insensitive(
            lhs.volume_guid_path, rhs.volume_guid_path)) {
      return false;
    }
  }
  for (std::size_t index = 0;
       index < left.static_physical_ranges.size(); ++index) {
    if (!same_range(
            left.static_physical_ranges[index],
            right.static_physical_ranges[index])) {
      return false;
    }
  }
  return true;
}

clonecore::Status validate_observation(
    const diskmodel::ReidentifiedPhysicalClone& observed) {
  if (!observed.source.offline.has_value() ||
      !observed.source.read_only.has_value() ||
      !observed.source.removable.has_value() ||
      !observed.target.offline.has_value() ||
      !observed.target.read_only.has_value() ||
      !observed.target.removable.has_value()) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::query_failed,
        ERROR_INVALID_DATA,
        L"オンライン直接クローン ディスク属性",
        L"コピー元またはコピー先の安全属性を確定できません"));
  }
  if (observed.source.offline.value() ||
      observed.source.removable.value()) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_NOT_SUPPORTED,
        L"オンライン直接クローン コピー元状態",
        L"オンラインの固定基本ディスクだけをコピー元にできます"));
  }
  if (observed.target.read_only.value() ||
      observed.target.removable.value()) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::access_denied,
        observed.target.read_only.value()
            ? ERROR_WRITE_PROTECT
            : ERROR_NOT_SUPPORTED,
        L"オンライン直接クローン コピー先属性",
        L"読取り専用ディスクまたはremovable媒体はコピー先にできません"));
  }
  if (diskmodel::disk_health_operation_advice(
          observed.target.health, false) ==
      diskmodel::DiskHealthOperationAdvice::block_target) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::verification_failed,
        ERROR_DEVICE_HARDWARE_ERROR,
        L"オンライン直接クローン コピー先健康状態",
        L"SMARTまたはNVMeが注意・異常を報告しているディスクはコピー先にできません"));
  }
  const auto style = diskmodel::normalize_disk_partition_style(
      observed.target.partition_style,
      observed.target.partitions.size());
  if (style != diskmodel::PartitionStyle::raw &&
      style != diskmodel::PartitionStyle::gpt &&
      style != diskmodel::PartitionStyle::mbr) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_NOT_SUPPORTED,
        L"オンライン直接クローン コピー先形式",
        L"RAW、GPT、MBRとして確定できないコピー先は消去できません"));
  }
  return clonecore::success_status();
}

clonecore::Status validate_reviewed_layouts(
    const OnlineDirectCloneRequest& request,
    const diskmodel::ReidentifiedPhysicalClone& observed,
    const std::wstring_view phase) {
  auto source_hash = imageformat::
      hash_tsumugi_physical_restore_target_layout_v1(observed.source);
  auto target_hash = imageformat::
      hash_tsumugi_physical_restore_target_layout_v1(observed.target);
  if (!source_hash || !target_hash) {
    return clonecore::Status::failure(
        !source_hash ? source_hash.error() : target_hash.error());
  }
  if (source_hash.value() != request.expected_source_layout_hash ||
      target_hash.value() != request.expected_target_layout_hash) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::identity_mismatch,
        ERROR_DEVICE_REINITIALIZATION_NEEDED,
        std::wstring(L"オンライン直接クローン ") +
            std::wstring(phase) + L"レイアウト照合",
        L"最終確認画面の後にコピー元またはコピー先のパーティション形式・配置が変化しました"));
  }
  return clonecore::success_status();
}

clonecore::Status validate_copied_gpt_target_layout(
    const diskmodel::ReidentifiedPhysicalClone& observed) {
  const auto& source=observed.source;
  const auto& target=observed.target;
  if(source.partition_style!=diskmodel::PartitionStyle::gpt ||
      target.partition_style!=diskmodel::PartitionStyle::gpt ||
      source.disk_identifier.empty() || target.disk_identifier.empty() ||
      equals_case_insensitive(source.disk_identifier,target.disk_identifier) ||
      source.partitions.empty() ||
      source.partitions.size()!=target.partitions.size())
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::identity_mismatch,ERROR_DEVICE_REINITIALIZATION_NEEDED,
        L"GPT synthetic copied target layout",
        L"コピー後の対象GPT配置を一意に確認できません。 / Copied GPT layout is not unique."));
  auto source_parts=source.partitions;
  auto target_parts=target.partitions;
  const auto by_offset=[](const auto& left,const auto& right){
    return left.offset_bytes<right.offset_bytes;};
  std::sort(source_parts.begin(),source_parts.end(),by_offset);
  std::sort(target_parts.begin(),target_parts.end(),by_offset);
  for(std::size_t i=0;i<source_parts.size();++i){
    const auto& before=source_parts[i];
    const auto& copied=target_parts[i];
    if(before.type!=copied.type ||
        before.offset_bytes!=copied.offset_bytes ||
        before.size_bytes!=copied.size_bytes ||
        before.identifier.empty() || copied.identifier.empty() ||
        equals_case_insensitive(before.identifier,copied.identifier))
      return clonecore::Status::failure(direct_error(
          clonecore::ErrorCode::identity_mismatch,ERROR_DEVICE_REINITIALIZATION_NEEDED,
          L"GPT synthetic copied target partition",
          L"コピー後の対象区画がコピー元の役割・配置と一致しません。 / Copied GPT partition roles or ranges differ."));
  }
  return clonecore::success_status();
}

clonecore::Status publish_prepared_gpt_boot_files(
    const OnlineDirectGptBootStagePreparer& prepare,
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& capture,
    const bootrepair::CloneSourceSnapshotGuard& check_owner,
    const clonecore::StableDiskIdentity& reviewed, const diskmodel::DiskInfo& disk,
    const OnlineDirectGptTargetVolumes& volumes) {
  const auto layout = bootrepair::build_esp_bcd_xml_target_binding(reviewed, disk,
      {volumes.esp.partition.offset_bytes, volumes.windows.partition.offset_bytes,
       volumes.recovery.partition.offset_bytes});
  if (!layout) return clonecore::Status::failure(layout.error());
  const auto source = capture.held_recovery.get();
  if (!source) return clonecore::Status::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
      ERROR_INVALID_HANDLE, L"GPT source owner", L"コピー元の回復ファイルを照合できません。 / Missing source recovery owner."));
  bootrepair::EspBcdXmlPublicationGuard target_guard([&] {
    auto checked = check_owner();
    return checked ? capture.revalidate_recovery_owner(source) : checked;
  });
  const bootrepair::CloneSourceSnapshotGuard source_guard = [&] { return target_guard.revalidate_target(); };
  try {
    const auto& content = capture.values.evidence.content;
    if (context.snapshot_set_id != content.snapshot_set_id)
      return clonecore::Status::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
          ERROR_INVALID_STATE, L"GPT source generation", L"コピー元の世代が変わりました。 / The source snapshot set changed."));
    auto checked = bootrepair::verify_held_clone_source_winre_snapshot_content(content, *source);
    if (!checked) return checked;
    auto generated = bootrepair::provision_windows_recovery_boot_workspace(reviewed, layout.value(),
        volumes.windows.volume_name, volumes.recovery.volume_name, content, target_guard);
    if (!generated) return clonecore::Status::failure(generated.error());
    auto staged = prepare(context, capture, source_guard, target_guard, reviewed, volumes);
    if (!staged) return clonecore::Status::failure(staged.error());
    checked = source_guard();
    if (checked) checked = generated.value()->revalidate();
    if (!checked) return checked;
    auto publication = bootrepair::open_windows_target_recovery_boot_publication(
        staged.take_value(), *source, context.snapshot_set_id, layout.value(),
        {volumes.esp.volume_name, volumes.windows.volume_name, volumes.recovery.volume_name}, target_guard);
    if (!publication) return clonecore::Status::failure(publication.error());
    auto result = publication.value()->publish();
    if (!result) return clonecore::Status::failure(result.error());
    const auto& report = result.value();
    if (report.outcome == bootrepair::EspBcdXmlOutcome::committed &&
        report.prepared_record_verified && report.replacement_set_verified &&
        report.terminal_record_verified && !report.primary_failure && !report.recovery_failure) {
      return publication.value()->revalidate();
    }
    const bool restored = report.outcome == bootrepair::EspBcdXmlOutcome::rolled_back &&
        report.original_set_verified && report.terminal_record_verified;
    auto failure = report.recovery_failure.value_or(report.primary_failure.value_or(
        direct_error(clonecore::ErrorCode::verification_failed, ERROR_INVALID_DATA, L"", L"")));
    failure.operation = restored ? L"GPT boot publication rolled back" : L"GPT boot publication incomplete";
    failure.message = (restored
        ? L"以前の起動設定を復元しました。 / The previous boot files were restored. "
        : L"起動設定を確定できません。 / Boot file publication is incomplete. ") + failure.message;
    return clonecore::Status::failure(std::move(failure));
  } catch (...) {
    return clonecore::Status::failure(direct_error(clonecore::ErrorCode::internal_error,
        ERROR_UNHANDLED_EXCEPTION, L"GPT boot publication incomplete",
        L"起動設定の照合が中断されました。 / Boot file verification was interrupted."));
  }
}

clonecore::Status validate_dependencies(
    const OnlineDirectCloneRequest& request,
    const OnlineDirectCloneDependencies& dependencies) {
  if (!request.administrator) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::access_denied,
        ERROR_ELEVATION_REQUIRED,
        L"オンライン直接クローン 管理者確認",
        L"アプリ起動時の管理者権限が必要です"));
  }
  if (all_zero(request.expected_source_layout_hash) ||
      all_zero(request.expected_target_layout_hash)) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_DATA,
        L"オンライン直接クローン レビューHash",
        L"最終確認したコピー元・コピー先レイアウトHashがありません"));
  }
  if (request.maximum_chunk_bytes == 0 ||
      request.maximum_chunk_bytes > 16U * 1024U * 1024U) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER,
        L"オンライン直接クローン 要求",
        L"コピー元または転送チャンク寸法が不正です"));
  }
  if (dependencies.prepare_gpt_boot_files &&
      (dependencies.synthetic_gpt_post_copy_trial || dependencies.synthetic_gpt_existing_target_trial)) {
    return clonecore::Status::failure(direct_error(clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER, L"GPT boot publication",
        L"起動設定の確定処理が重複しています。 / Conflicting GPT boot publishers."));
  }
  if (!dependencies.reidentify_clone ||
      !dependencies.open_read_only_source ||
      !dependencies.query_gpt_bindings ||
      !dependencies.query_mbr_bindings ||
      !dependencies.run_snapshot_workflow ||
      !dependencies.open_snapshot_reader ||
      !dependencies.open_locked_volume ||
      !dependencies.make_snapshot_bitmap_provider ||
      !dependencies.set_clone_target_offline ||
      !dependencies.set_physical_target_offline ||
      !dependencies.open_offline_target ||
      !dependencies.collect_mbr_signatures ||
      !dependencies.execute_clone_engine ||
      !dependencies.finalize_target_boot ||
      (request.expected_source.is_system_disk &&
       (!dependencies.inspect_source_winre || !dependencies.open_source_winre_snapshot))) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER,
        L"オンライン直接クローン 依存境界",
        L"再識別、VSS/Volume lock Reader、コピー先、またはClone Engineがありません"));
  }
  return clonecore::success_status();
}

class LockedVolumeReader final : public clonecore::ISourceDiskReader {
 public:
  LockedVolumeReader(
      clonecore::UniqueHandle handle,
      const std::uint64_t size,
      const std::uint32_t sector_size)
      : handle_(std::move(handle)), size_(size), sector_size_(sector_size) {}

  [[nodiscard]] std::uint64_t size_bytes() const noexcept override {
    return size_;
  }

  [[nodiscard]] std::uint32_t logical_sector_size() const noexcept override {
    return sector_size_;
  }

  [[nodiscard]] clonecore::Result<std::vector<std::byte>> read(
      const std::uint64_t offset,
      const std::size_t length) const override {
    std::uint64_t end{};
    if (!handle_ || length == 0U || length > MAXDWORD ||
        offset > static_cast<std::uint64_t>((std::numeric_limits<LONGLONG>::max)()) ||
        !checked_add(offset, length, end) || end > size_) {
      return clonecore::Result<std::vector<std::byte>>::failure(direct_error(
          clonecore::ErrorCode::invalid_argument,
          ERROR_INVALID_PARAMETER,
          L"オンラインFAT/exFAT lock Reader範囲",
          L"読取り要求が空、過大、オーバーフロー、またはVolume境界外です"));
    }
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (SetFilePointerEx(handle_.get(), position, nullptr, FILE_BEGIN) == FALSE) {
      return clonecore::Result<std::vector<std::byte>>::failure(
          clonecore::make_win32_error(
              clonecore::ErrorCode::io_failed,
              L"オンラインFAT/exFAT lock Reader seek",
              GetLastError()));
    }
    std::vector<std::byte> bytes(length);
    DWORD received = 0U;
    if (ReadFile(
            handle_.get(),
            bytes.data(),
            static_cast<DWORD>(length),
            &received,
            nullptr) == FALSE || received != length) {
      const DWORD native_code = GetLastError();
      return clonecore::Result<std::vector<std::byte>>::failure(direct_error(
          clonecore::ErrorCode::io_failed,
          native_code == ERROR_SUCCESS ? ERROR_HANDLE_EOF : native_code,
          L"オンラインFAT/exFAT lock Reader読取り",
          L"排他lockしたVolumeから要求長を完全に読み取れませんでした"));
    }
    return clonecore::Result<std::vector<std::byte>>::success(
        std::move(bytes));
  }

 private:
  mutable clonecore::UniqueHandle handle_;
  std::uint64_t size_{};
  std::uint32_t sector_size_{};
};

class RejectingNtfsUsedRangeProvider final
    : public clonecore::INtfsUsedRangeProvider {
 public:
  [[nodiscard]] clonecore::Result<std::vector<clonecore::ByteRange>>
  query_used_ranges(
      const std::uint32_t,
      const clonecore::NtfsGeometry&) override {
    return clonecore::Result<std::vector<clonecore::ByteRange>>::failure(
        direct_error(
            clonecore::ErrorCode::unsupported_layout,
            ERROR_NOT_SUPPORTED,
            L"オンラインFAT/exFAT NTFS Bitmap",
            L"Snapshotのない経路でNTFS Bitmapが要求されました"));
  }
};

// Borrows the retained ESP only while the owning VSS callback and its GPT
// recovery capture remain in scope. Every copy read crosses both guards.
class OnlineDirectOwnedGptEspReader final : public clonecore::ISourceDiskReader {
 public:
  OnlineDirectOwnedGptEspReader(
      OnlineDirectGptOwnedCapture& capture,
      bootrepair::CloneSourceSnapshotGuard guard)
      : capture_(capture), guard_(std::move(guard)) {}

  [[nodiscard]] std::uint64_t size_bytes() const noexcept override {
    return capture_.delivery.esp_reader().size_bytes();
  }
  [[nodiscard]] std::uint32_t logical_sector_size() const noexcept override {
    return capture_.delivery.esp_reader().logical_sector_size();
  }
  [[nodiscard]] clonecore::Result<std::vector<std::byte>> read(
      std::uint64_t offset, std::size_t length) const override {
    using R = clonecore::Result<std::vector<std::byte>>;
    if (!capture_.held_recovery || !guard_)
      return R::failure(direct_error(clonecore::ErrorCode::verification_failed,
          ERROR_INVALID_HANDLE, L"GPT owned ESP copy route",
          L"回復入力の所有が失われました。 / Recovery input ownership was lost."));
    auto checked = guard_();
    if (!checked) return R::failure(checked.error());
    checked = capture_.held_recovery->revalidate();
    if (!checked) return R::failure(checked.error());
    auto bytes = capture_.delivery.esp_reader().read(offset, length);
    if (!bytes) return bytes;
    if (bytes.value().size() != length)
      return R::failure(direct_error(clonecore::ErrorCode::io_failed,
          ERROR_HANDLE_EOF, L"GPT owned ESP copy route",
          L"保持ESPを完全に読み取れませんでした。 / Retained ESP read was short."));
    checked = capture_.held_recovery->revalidate();
    if (!checked) return R::failure(checked.error());
    checked = guard_();
    if (!checked) return R::failure(checked.error());
    return bytes;
  }

 private:
  OnlineDirectGptOwnedCapture& capture_;
  bootrepair::CloneSourceSnapshotGuard guard_;
};

class OnlineDirectCompositeReader final
    : public clonecore::ISourceDiskReader {
 public:
  OnlineDirectCompositeReader(
      const clonecore::ISourceDiskReader* physical,
      std::vector<OnlineDirectSnapshotReader> snapshots,
      std::vector<OnlineDirectLockedReader> locked,
      std::vector<clonecore::ByteRange> fixed,
      std::optional<OnlineDirectEspReaderRoute> esp)
      : physical_(physical),
        snapshots_(std::move(snapshots)),
        locked_(std::move(locked)),
        fixed_(std::move(fixed)),
        esp_(std::move(esp)) {}

  [[nodiscard]] std::uint64_t size_bytes() const noexcept override {
    return physical_->size_bytes();
  }

  [[nodiscard]] std::uint32_t logical_sector_size() const noexcept override {
    return physical_->logical_sector_size();
  }

  [[nodiscard]] clonecore::Result<std::vector<std::byte>> read(
      const std::uint64_t offset,
      const std::size_t length) const override {
    std::uint64_t end{};
    if (length == 0 || !checked_add(offset, length, end) ||
        end > size_bytes()) {
      return clonecore::Result<std::vector<std::byte>>::failure(
          direct_error(
              clonecore::ErrorCode::invalid_argument,
              ERROR_INVALID_PARAMETER,
              L"オンラインSnapshot合成Reader範囲",
              L"読取り要求が空、オーバーフロー、またはディスク境界外です"));
    }
    for (const auto& snapshot : snapshots_) {
      const std::uint64_t route_end =
          snapshot.disk_offset + snapshot.length;
      if (offset >= snapshot.disk_offset && end <= route_end) {
        auto bytes = snapshot.reader->read(
            offset - snapshot.disk_offset, length);
        if (!bytes || bytes.value().size() != length) {
          return bytes
              ? clonecore::Result<std::vector<std::byte>>::failure(
                    direct_error(
                        clonecore::ErrorCode::io_failed,
                        ERROR_HANDLE_EOF,
                        L"オンラインSnapshot合成Reader",
                        L"Snapshotから要求長を完全に読み取れませんでした"))
              : clonecore::Result<std::vector<std::byte>>::failure(
                    bytes.error());
        }
        return bytes;
      }
      if (offset < route_end && snapshot.disk_offset < end) {
        return clonecore::Result<std::vector<std::byte>>::failure(
            direct_error(
                clonecore::ErrorCode::unsupported_layout,
                ERROR_NOT_SUPPORTED,
                L"オンラインSnapshot合成Reader境界",
                L"1回の読取りがSnapshot境界をまたいでいます"));
      }
    }
    for (const auto& locked : locked_) {
      const std::uint64_t route_end = locked.disk_offset + locked.length;
      if (offset >= locked.disk_offset && end <= route_end) {
        auto bytes = locked.reader->read(
            offset - locked.disk_offset, length);
        if (!bytes || bytes.value().size() != length) {
          return bytes
              ? clonecore::Result<std::vector<std::byte>>::failure(
                    direct_error(
                        clonecore::ErrorCode::io_failed,
                        ERROR_HANDLE_EOF,
                        L"オンラインVolume lock合成Reader",
                        L"排他lock Volumeから要求長を完全に読み取れませんでした"))
              : clonecore::Result<std::vector<std::byte>>::failure(
                    bytes.error());
        }
        return bytes;
      }
      if (offset < route_end && locked.disk_offset < end) {
        return clonecore::Result<std::vector<std::byte>>::failure(
            direct_error(
                clonecore::ErrorCode::unsupported_layout,
                ERROR_NOT_SUPPORTED,
                L"オンラインVolume lock合成Reader境界",
                L"1回の読取りがVolume lock境界をまたいでいます"));
      }
    }
    if (esp_) {
      const auto& esp = *esp_;
      const std::uint64_t route_end = esp.disk_offset + esp.length;
      if (offset >= esp.disk_offset && end <= route_end) {
        auto bytes = esp.reader->read(offset - esp.disk_offset, length);
        if (!bytes || bytes.value().size() != length) {
          return bytes
              ? clonecore::Result<std::vector<std::byte>>::failure(
                    direct_error(
                        clonecore::ErrorCode::io_failed,
                        ERROR_HANDLE_EOF,
                        L"オンラインESP合成Reader",
                        L"保持ESPから要求長を完全に読み取れませんでした"))
              : clonecore::Result<std::vector<std::byte>>::failure(
                    bytes.error());
        }
        return bytes;
      }
      if (offset < route_end && esp.disk_offset < end) {
        return clonecore::Result<std::vector<std::byte>>::failure(
            direct_error(
                clonecore::ErrorCode::unsupported_layout,
                ERROR_NOT_SUPPORTED,
                L"オンラインESP合成Reader境界",
                L"1回の読取りがESP境界をまたいでいます"));
      }
    }
    for (const auto& fixed : fixed_) {
      const std::uint64_t route_end = fixed.offset + fixed.length;
      if (offset >= fixed.offset && end <= route_end) {
        auto bytes = physical_->read(offset, length);
        if (!bytes || bytes.value().size() != length) {
          return bytes
              ? clonecore::Result<std::vector<std::byte>>::failure(
                    direct_error(
                        clonecore::ErrorCode::io_failed,
                        ERROR_HANDLE_EOF,
                        L"オンライン固定領域Reader",
                        L"物理ディスクから要求長を完全に読み取れませんでした"))
              : clonecore::Result<std::vector<std::byte>>::failure(
                    bytes.error());
        }
        return bytes;
      }
    }
    return clonecore::Result<std::vector<std::byte>>::failure(direct_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_NOT_SUPPORTED,
        L"オンラインSnapshot合成Reader経路",
        L"Snapshotまたは検証済み固定領域に含まれない読取りを拒否しました"));
  }

 private:
  const clonecore::ISourceDiskReader* physical_{};
  std::vector<OnlineDirectSnapshotReader> snapshots_;
  std::vector<OnlineDirectLockedReader> locked_;
  std::vector<clonecore::ByteRange> fixed_;
  std::optional<OnlineDirectEspReaderRoute> esp_;
};

clonecore::Error append_offline_failure(
    clonecore::Error primary,
    const clonecore::Status& offline) {
  if (!offline) {
    primary.message +=
        L"。コピー先offline状態の再確認にも失敗しました: " +
        offline.error().operation;
  }
  return primary;
}

clonecore::Status run_synthetic_existing_gpt_target_trial(
    const OnlineDirectCloneRequest& request,
    const OnlineDirectCloneDependencies& dependencies,
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& capture,
    const bootrepair::CloneSourceSnapshotGuard& source_guard) {
  auto checked=source_guard();
  if(checked){
    auto current=dependencies.reidentify_clone(
        request.expected_source,request.expected_target,request.confirmation);
    if(!current)checked=clonecore::Status::failure(current.error());
    else checked=validate_copied_gpt_target_layout(current.value());
  }
  if(checked)checked=dependencies.synthetic_gpt_existing_target_trial(
      context,capture,source_guard,request.expected_target);
  const auto protected_offline=dependencies.set_physical_target_offline(
      request.expected_target,request.confirmation,true);
  if(!checked)return clonecore::Status::failure(
      append_offline_failure(checked.error(),protected_offline));
  if(!protected_offline)return protected_offline;
  checked=context.revalidate_snapshot_generation();
  if(checked)checked=context.revalidate_asr_evidence(context);
  if(checked)checked=capture.held_recovery->revalidate();
  if(!checked)return checked;
  return clonecore::Status::failure(direct_error(
      clonecore::ErrorCode::unsupported_layout,ERROR_NOT_SUPPORTED,
      L"GPT synthetic existing target publication diagnostic",
      L"合成VMの保持済みGPT対象で同一VSS世代の公開を検証しました。製品完了権限は発行しません。 / The synthetic existing GPT target publication was tested under an active VSS set; no product completion authority was issued."));
}

clonecore::Status reprotect_target_offline_after_exception(
    const OnlineDirectCloneRequest& request,
    const OnlineDirectCloneDependencies& dependencies) {
  try {
    return dependencies.set_physical_target_offline(
        request.expected_target, request.confirmation, true);
  } catch (...) {
    return clonecore::Status::failure(direct_error(
        clonecore::ErrorCode::internal_error,
        ERROR_UNHANDLED_EXCEPTION,
        L"オンライン直接クローン 例外後offline保護",
        L"例外後のコピー先offline化でも例外が発生し、状態を確認できません"));
  }
}

clonecore::Result<std::vector<std::uint32_t>>
collect_connected_mbr_signatures_with_windows_apis(
    const clonecore::StableDiskIdentity& expected_source,
    const clonecore::MbrDisk& source_mbr) {
  auto inventory = diskmodel::make_windows_disk_inventory_provider();
  const auto report = inventory->enumerate();
  if (!report) {
    return clonecore::Result<std::vector<std::uint32_t>>::failure(
        report.error());
  }
  if (!report.value().issues.empty()) {
    return clonecore::Result<std::vector<std::uint32_t>>::failure(
        direct_error(
            clonecore::ErrorCode::query_failed,
            ERROR_INVALID_DATA,
            L"オンラインMBR署名 全ディスク列挙",
            L"未解決の列挙診断があるため署名衝突を確認できません"));
  }
  std::vector<std::uint32_t> signatures{source_mbr.disk_signature};
  for (const auto& disk : report.value().disks) {
    if (diskmodel::normalize_disk_partition_style(
            disk.partition_style, disk.partitions.size()) !=
        diskmodel::PartitionStyle::mbr) {
      continue;
    }
    const auto identity = diskmodel::make_stable_disk_identity(
        disk, disk.is_system_disk);
    if (!identity) {
      return clonecore::Result<std::vector<std::uint32_t>>::failure(
          identity.error());
    }
    if (clonecore::validate_stable_identity(
            expected_source, identity.value(), L"オンラインMBRコピー元")) {
      continue;
    }
    auto handle =
        diskmodel::open_verified_read_only_physical_disk_with_windows_apis(
            identity.value());
    if (!handle) {
      return clonecore::Result<std::vector<std::uint32_t>>::failure(
          handle.error());
    }
    const auto mbr = clonecore::parse_mbr(*handle.value().reader);
    if (!mbr) {
      return clonecore::Result<std::vector<std::uint32_t>>::failure(
          mbr.error());
    }
    signatures.push_back(mbr.value().disk_signature);
  }
  std::sort(signatures.begin(), signatures.end());
  signatures.erase(
      std::unique(signatures.begin(), signatures.end()),
      signatures.end());
  return clonecore::Result<std::vector<std::uint32_t>>::success(
      std::move(signatures));
}

clonecore::Result<OnlineDirectCloneEngineReport>
execute_clone_engine_with_native_core(
    const OnlineDirectCloneEngineContext& context) {
  const auto invalid_context = [] {
    return clonecore::Result<OnlineDirectCloneEngineReport>::failure(direct_error(
        clonecore::ErrorCode::invalid_argument, ERROR_INVALID_PARAMETER, L"オンラインClone Engine接続",
        L"要求、識別情報、Reader、Writer、またはBitmap Providerの接続が不正です。 / Invalid clone engine context."));
  };
  const bool has_writer = context.target != nullptr;
  const bool has_opener = static_cast<bool>(context.open_planned_gpt_target);
  if (!context.request || !context.observed_source || !context.observed_target ||
      !context.source || !context.snapshot_bitmap_provider || has_writer == has_opener) {
    return invalid_context();
  }
  if (context.partition_style ==
      OnlineDirectClonePartitionStyle::gpt) {
    auto guid_generator = clonecore::make_windows_guid_generator();
    const clonecore::OfflineGptCloneRequest clone_request{
        .expected_source = context.request->expected_source,
        .observed_source = *context.observed_source,
        .expected_target = context.request->expected_target,
        .observed_target = *context.observed_target,
        .confirmation = context.request->confirmation,
        .maximum_chunk_bytes = context.request->maximum_chunk_bytes,
        .callbacks = context.request->callbacks,
    };
    const auto report = context.target
        ? clonecore::execute_offline_gpt_clone(clone_request, *context.source, *context.target,
              *context.snapshot_bitmap_provider, *guid_generator)
        : clonecore::execute_gpt_clone_with_target_opener(clone_request, *context.source,
              *context.snapshot_bitmap_provider, *guid_generator, context.open_planned_gpt_target);
    if (!report) {
      return clonecore::Result<OnlineDirectCloneEngineReport>::failure(
          report.error());
    }
    return clonecore::Result<OnlineDirectCloneEngineReport>::success(
        OnlineDirectCloneEngineReport{
            .copied_data_bytes = report.value().copied_data_bytes,
            .copied_partition_count =
                report.value().copied_partition_count,
            .recreated_partition_count =
                report.value().recreated_partition_count,
            .verified_write_digest =
                report.value().verified_write_digest,
            .read_back_verified = report.value().read_back_verified,
            .partition_table_committed =
                report.value().primary_gpt_committed,
        });
  }

  if (context.partition_style != OnlineDirectClonePartitionStyle::mbr || !context.target) {
    return invalid_context();
  }
  auto signature_generator =
      clonecore::make_windows_mbr_signature_generator();
  const auto report = clonecore::execute_offline_mbr_clone(
      clonecore::OfflineMbrCloneRequest{
          .expected_source = context.request->expected_source,
          .observed_source = *context.observed_source,
          .expected_target = context.request->expected_target,
          .observed_target = *context.observed_target,
          .confirmation = context.request->confirmation,
          .maximum_chunk_bytes =
              context.request->maximum_chunk_bytes,
          .connected_mbr_signatures =
              std::vector<std::uint32_t>(
                  context.connected_mbr_signatures.begin(),
                  context.connected_mbr_signatures.end()),
          .callbacks = context.request->callbacks,
      },
      *context.source,
      *context.target,
      *context.snapshot_bitmap_provider,
      *signature_generator);
  if (!report) {
    return clonecore::Result<OnlineDirectCloneEngineReport>::failure(
        report.error());
  }
  return clonecore::Result<OnlineDirectCloneEngineReport>::success(
      OnlineDirectCloneEngineReport{
          .copied_data_bytes = report.value().copied_data_bytes,
          .copied_partition_count =
              report.value().copied_partition_count,
          .recreated_partition_count = 0,
          .verified_write_digest =
              report.value().verified_write_digest,
          .read_back_verified = report.value().read_back_verified,
          .partition_table_committed =
              report.value().target_mbr_committed,
      });
}

}  // namespace

clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
open_locked_file_system_volume_with_windows_apis(
    const OnlineDirectLockedVolumeOpenRequest& request) {
  std::uint64_t end{};
  if (!is_canonical_volume_guid_path(request.volume_guid_path) ||
      request.length == 0U || request.logical_sector_size == 0U ||
      request.disk_offset % request.logical_sector_size != 0U ||
      request.length % request.logical_sector_size != 0U ||
      !checked_add(request.disk_offset, request.length, end)) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::invalid_argument,
            ERROR_INVALID_PARAMETER,
            L"オンラインFAT/exFAT Volume lock要求",
            L"canonical Volume GUID、範囲、または論理セクターが不正です"));
  }

  clonecore::UniqueHandle volume(CreateFileW(
      trim_volume_root_slash(request.volume_guid_path).c_str(),
      GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE,
      nullptr,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL,
      nullptr));
  if (!volume) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::access_denied,
            L"オンラインFAT/exFAT Volume読取り専用open",
            GetLastError()));
  }

  auto extent = query_exact_volume_extent(volume.get());
  if (!extent) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        extent.error());
  }
  if (extent.value().disk_number != request.physical_disk_number ||
      extent.value().offset != request.disk_offset ||
      extent.value().length != request.length) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::identity_mismatch,
            ERROR_DEVICE_REINITIALIZATION_NEEDED,
            L"オンラインFAT/exFAT Volume extent照合",
            L"Volumeのdisk、offset、またはlengthが解析済みパーティションと一致しません"));
  }

  DWORD returned = 0U;
  if (DeviceIoControl(
          volume.get(),
          FSCTL_LOCK_VOLUME,
          nullptr,
          0U,
          nullptr,
          0U,
          &returned,
          nullptr) == FALSE) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::access_denied,
            L"オンラインFAT/exFAT 排他Volume lock",
            GetLastError()));
  }

  extent = query_exact_volume_extent(volume.get());
  if (!extent || extent.value().disk_number != request.physical_disk_number ||
      extent.value().offset != request.disk_offset ||
      extent.value().length != request.length) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        extent
            ? direct_error(
                  clonecore::ErrorCode::identity_mismatch,
                  ERROR_DEVICE_REINITIALIZATION_NEEDED,
                  L"オンラインFAT/exFAT lock後extent再照合",
                  L"排他lock後にVolumeの物理範囲が変化しました")
            : extent.error());
  }

  DISK_GEOMETRY_EX geometry{};
  const BOOL geometry_queried = DeviceIoControl(
          volume.get(),
          IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
          nullptr,
          0U,
          &geometry,
          static_cast<DWORD>(sizeof(geometry)),
          &returned,
          nullptr);
  const DWORD geometry_error =
      geometry_queried == FALSE ? GetLastError() : ERROR_SUCCESS;
  if (geometry_queried == FALSE ||
      geometry.Geometry.BytesPerSector != request.logical_sector_size) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::identity_mismatch,
            geometry_error == ERROR_SUCCESS
                ? ERROR_INVALID_DATA
                : geometry_error,
            L"オンラインFAT/exFAT 論理セクター再照合",
            L"排他lock Volumeの論理セクター寸法がコピー計画と一致しません"));
  }

  std::array<wchar_t, 32U> file_system{};
  if (GetVolumeInformationByHandleW(
          volume.get(),
          nullptr,
          0U,
          nullptr,
          nullptr,
          nullptr,
          file_system.data(),
          static_cast<DWORD>(file_system.size())) == FALSE) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::query_failed,
            L"オンラインFAT/exFAT ファイルシステム再照合",
            GetLastError()));
  }
  const std::wstring_view expected_name =
      request.expected_file_system == OnlineDirectLockedFileSystem::fat32
      ? L"FAT32"
      : L"exFAT";
  if (!equals_case_insensitive(file_system.data(), expected_name)) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::identity_mismatch,
            ERROR_DEVICE_REINITIALIZATION_NEEDED,
            L"オンラインFAT/exFAT ファイルシステム再照合",
            L"Volume APIが返したファイルシステムが解析済み形式と一致しません"));
  }

  auto locked_reader = std::make_unique<LockedVolumeReader>(
      std::move(volume), request.length, request.logical_sector_size);
  const auto boot = locked_reader->read(0U, request.logical_sector_size);
  if (!boot) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        boot.error());
  }
  const auto identified = clonecore::classify_basic_data_file_system(
      boot.value(), request.logical_sector_size, request.length);
  const auto expected_type =
      request.expected_file_system == OnlineDirectLockedFileSystem::fat32
      ? clonecore::BasicDataFileSystem::fat32
      : clonecore::BasicDataFileSystem::exfat;
  if (!identified || identified.value() != expected_type) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        identified
            ? direct_error(
                  clonecore::ErrorCode::identity_mismatch,
                  ERROR_DEVICE_REINITIALIZATION_NEEDED,
                  L"オンラインFAT/exFAT boot signature再照合",
                  L"排他lock handleのboot signatureが解析済み形式と一致しません")
            : identified.error());
  }

  std::uint64_t declared_volume_bytes{};
  if (expected_type == clonecore::BasicDataFileSystem::fat32) {
    const auto file_system_geometry = clonecore::parse_fat32_geometry(
        boot.value(), request.logical_sector_size, request.length);
    if (!file_system_geometry ||
        !checked_multiply(
            file_system_geometry.value().total_sectors,
            file_system_geometry.value().bytes_per_sector,
            declared_volume_bytes)) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          file_system_geometry
              ? direct_error(
                    clonecore::ErrorCode::invalid_data,
                    ERROR_ARITHMETIC_OVERFLOW,
                    L"オンラインFAT32 lock後Volume境界",
                    L"FAT32宣言容量を安全に計算できません")
              : file_system_geometry.error());
    }
  } else {
    const auto file_system_geometry = clonecore::parse_exfat_geometry(
        boot.value(), request.logical_sector_size, request.length);
    if (!file_system_geometry ||
        !checked_multiply(
            file_system_geometry.value().total_sectors,
            file_system_geometry.value().bytes_per_sector,
            declared_volume_bytes)) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          file_system_geometry
              ? direct_error(
                    clonecore::ErrorCode::invalid_data,
                    ERROR_ARITHMETIC_OVERFLOW,
                    L"オンラインexFAT lock後Volume境界",
                    L"exFAT宣言容量を安全に計算できません")
              : file_system_geometry.error());
    }
  }
  if (declared_volume_bytes != request.length) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::identity_mismatch,
            ERROR_DEVICE_REINITIALIZATION_NEEDED,
            L"オンラインFAT/exFAT lock後Volume境界",
            L"排他lock handleのVolume宣言範囲がパーティション全体と一致しません"));
  }

  std::unique_ptr<clonecore::ISourceDiskReader> result =
      std::move(locked_reader);
  return clonecore::Result<
      std::unique_ptr<clonecore::ISourceDiskReader>>::success(
      std::move(result));
}

clonecore::Result<OnlineDirectSourceLayout>
build_online_direct_source_layout(
    const diskmodel::DiskInfo& observed_source,
    const clonecore::ISourceDiskReader& read_only_source,
    const std::span<const clonecore::VolumeBitmapBinding> volume_bindings) {
  if (observed_source.size_bytes != read_only_source.size_bytes() ||
      observed_source.logical_sector_size !=
          read_only_source.logical_sector_size() ||
      observed_source.size_bytes == 0 || volume_bindings.empty()) {
    return clonecore::Result<OnlineDirectSourceLayout>::failure(
        direct_error(
            clonecore::ErrorCode::identity_mismatch,
            ERROR_INVALID_DATA,
            L"オンライン直接クローン コピー元寸法",
        L"ディスク、Reader寸法、またはVolume対応が一致しません"));
  }

  OnlineDirectSourceLayout layout;
  std::vector<std::uint8_t> used(volume_bindings.size(), 0);
  if (observed_source.partition_style ==
      diskmodel::PartitionStyle::gpt) {
    const auto gpt = clonecore::parse_gpt(read_only_source);
    if (!gpt) {
      return clonecore::Result<OnlineDirectSourceLayout>::failure(
          gpt.error());
    }
    layout.partition_style = OnlineDirectClonePartitionStyle::gpt;
    const auto leading = make_partition_range(
        0,
        gpt.value().first_usable_lba,
        gpt.value().logical_sector_size,
        read_only_source.size_bytes(),
        L"オンラインGPT先頭メタデータ");
    const auto trailing = make_partition_range(
        gpt.value().last_usable_lba + 1,
        gpt.value().sector_count - gpt.value().last_usable_lba - 1,
        gpt.value().logical_sector_size,
        read_only_source.size_bytes(),
        L"オンラインGPT末尾メタデータ");
    if (!leading || !trailing) {
      return clonecore::Result<OnlineDirectSourceLayout>::failure(
          leading ? trailing.error() : leading.error());
    }
    layout.static_physical_ranges.push_back(leading.value());
    layout.static_physical_ranges.push_back(trailing.value());

    for (const auto& partition : gpt.value().partitions) {
      const auto range = make_partition_range(
          partition.first_lba,
          partition.last_lba - partition.first_lba + 1,
          gpt.value().logical_sector_size,
          read_only_source.size_bytes(),
          L"オンラインGPTパーティション");
      if (!range) {
        return clonecore::Result<OnlineDirectSourceLayout>::failure(
            range.error());
      }
      if (partition.type_guid == clonecore::gpt_type_basic_data()) {
        const auto file_system = classify_basic_file_system_read(
            read_only_source, range.value());
        if (!file_system) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              file_system.error());
        }
        const auto binding = find_binding(
            partition.entry_index, volume_bindings, used);
        if (!binding) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              binding.error());
        }
        used[binding.value()] = 1;
        if (file_system.value() ==
            clonecore::BasicDataFileSystem::ntfs) {
          layout.snapshot_partitions.push_back(
              OnlineDirectSnapshotPartition{
                .partition_index = partition.entry_index,
                .disk_offset = range.value().offset,
                .length = range.value().length,
                .volume_guid_path =
                    volume_bindings[binding.value()].volume_device_path,
              });
        } else {
          layout.locked_partitions.push_back(
              OnlineDirectLockedPartition{
                  .partition_index = partition.entry_index,
                  .disk_offset = range.value().offset,
                  .length = range.value().length,
                  .volume_guid_path =
                      volume_bindings[binding.value()].volume_device_path,
                  .file_system = file_system.value() ==
                          clonecore::BasicDataFileSystem::fat32
                      ? OnlineDirectLockedFileSystem::fat32
                      : OnlineDirectLockedFileSystem::exfat,
              });
        }
      } else if (
          partition.type_guid == clonecore::gpt_type_efi_system()) {
        if (layout.esp_partition) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              direct_error(
                  clonecore::ErrorCode::unsupported_layout,
                  ERROR_NOT_SUPPORTED,
                  L"オンラインGPT ESP一意性",
                  L"複数のESPを保持元として選択できません"));
        }
        const auto fat = validate_boot_read(
            read_only_source, range.value(), false);
        if (!fat) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              fat.error());
        }
        layout.esp_partition = OnlineDirectEspPartition{
            .partition_index = partition.entry_index,
            .disk_offset = range.value().offset,
            .length = range.value().length,
            .unique_guid = partition.unique_guid,
        };
      } else if (
          partition.type_guid ==
          clonecore::gpt_type_windows_recovery()) {
        const auto ntfs = validate_boot_read(
            read_only_source, range.value(), true);
        if (!ntfs) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              ntfs.error());
        }
        const auto binding = find_binding(
            partition.entry_index, volume_bindings, used);
        if (!binding) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(binding.error());
        }
        used[binding.value()] = 1;
        layout.snapshot_partitions.push_back(OnlineDirectSnapshotPartition{
            .partition_index = partition.entry_index,
            .disk_offset = range.value().offset,
            .length = range.value().length,
            .volume_guid_path = volume_bindings[binding.value()].volume_device_path,
        });
      } else if (
          partition.type_guid !=
          clonecore::gpt_type_microsoft_reserved()) {
        return clonecore::Result<OnlineDirectSourceLayout>::failure(
            direct_error(
                clonecore::ErrorCode::unsupported_layout,
                ERROR_NOT_SUPPORTED,
                L"オンラインGPTパーティション種別",
                L"Snapshot整合性を保証できないGPTパーティションがあります"));
      }
    }
  } else if (
      observed_source.partition_style == diskmodel::PartitionStyle::mbr) {
    const auto mbr = clonecore::parse_mbr(read_only_source);
    if (!mbr) {
      return clonecore::Result<OnlineDirectSourceLayout>::failure(
          mbr.error());
    }
    layout.partition_style = OnlineDirectClonePartitionStyle::mbr;
    layout.static_physical_ranges.push_back(
        clonecore::ByteRange{.offset = 0, .length = 512});
    for (const auto& partition : mbr.value().partitions) {
      const auto range = make_partition_range(
          partition.first_lba,
          partition.sector_count,
          mbr.value().logical_sector_size,
          read_only_source.size_bytes(),
          L"オンラインMBRパーティション");
      if (!range) {
        return clonecore::Result<OnlineDirectSourceLayout>::failure(
            range.error());
      }
      if (partition.type == 0x07) {
        const auto file_system = classify_basic_file_system_read(
            read_only_source, range.value());
        if (!file_system) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              file_system.error());
        }
        if (file_system.value() ==
            clonecore::BasicDataFileSystem::fat32) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              direct_error(
                  clonecore::ErrorCode::unsupported_layout,
                  ERROR_NOT_SUPPORTED,
                  L"オンラインMBR 0x07ファイルシステム",
                  L"MBR 0x07上のFAT32は型と実形式が一致しないため拒否します"));
        }
        const auto binding = find_binding(
            partition.table_index, volume_bindings, used);
        if (!binding) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              binding.error());
        }
        used[binding.value()] = 1;
        if (file_system.value() ==
            clonecore::BasicDataFileSystem::ntfs) {
          layout.snapshot_partitions.push_back(
              OnlineDirectSnapshotPartition{
                .partition_index = partition.table_index,
                .disk_offset = range.value().offset,
                .length = range.value().length,
                .volume_guid_path =
                    volume_bindings[binding.value()].volume_device_path,
              });
        } else {
          layout.locked_partitions.push_back(
              OnlineDirectLockedPartition{
                  .partition_index = partition.table_index,
                  .disk_offset = range.value().offset,
                  .length = range.value().length,
                  .volume_guid_path =
                      volume_bindings[binding.value()].volume_device_path,
                  .file_system = OnlineDirectLockedFileSystem::exfat,
              });
        }
      } else if (partition.type == 0x27 && !partition.active) {
        const auto ntfs = validate_boot_read(
            read_only_source, range.value(), true);
        if (!ntfs) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              ntfs.error());
        }
        const auto binding = find_binding(
            partition.table_index, volume_bindings, used);
        if (!binding) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(binding.error());
        }
        used[binding.value()] = 1;
        layout.snapshot_partitions.push_back(OnlineDirectSnapshotPartition{
            .partition_index = partition.table_index,
            .disk_offset = range.value().offset,
            .length = range.value().length,
            .volume_guid_path = volume_bindings[binding.value()].volume_device_path,
        });
      } else if (
          (partition.type == 0x0B || partition.type == 0x0C) &&
          partition.active) {
        const auto fat = validate_boot_read(
            read_only_source, range.value(), false);
        if (!fat) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              fat.error());
        }
        layout.static_physical_ranges.push_back(range.value());
      } else if (partition.type == 0x0B || partition.type == 0x0C) {
        const auto fat = validate_boot_read(
            read_only_source, range.value(), false);
        if (!fat) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              fat.error());
        }
        const auto binding = find_binding(
            partition.table_index, volume_bindings, used);
        if (!binding) {
          return clonecore::Result<OnlineDirectSourceLayout>::failure(
              binding.error());
        }
        used[binding.value()] = 1;
        layout.locked_partitions.push_back(
            OnlineDirectLockedPartition{
                .partition_index = partition.table_index,
                .disk_offset = range.value().offset,
                .length = range.value().length,
                .volume_guid_path =
                    volume_bindings[binding.value()].volume_device_path,
                .file_system = OnlineDirectLockedFileSystem::fat32,
            });
      } else {
        return clonecore::Result<OnlineDirectSourceLayout>::failure(
            direct_error(
                clonecore::ErrorCode::unsupported_layout,
                ERROR_NOT_SUPPORTED,
                L"オンラインMBRパーティション種別",
                L"Snapshot整合性を保証できないMBRパーティションがあります"));
      }
    }
  } else {
    return clonecore::Result<OnlineDirectSourceLayout>::failure(
        direct_error(
            clonecore::ErrorCode::unsupported_layout,
            ERROR_NOT_SUPPORTED,
            L"オンライン直接クローン コピー元形式",
        L"GPTまたはMBRの基本ディスクだけを扱えます"));
  }

  const auto all_used = reject_unused_or_duplicate_bindings(
      volume_bindings, used);
  if (!all_used) {
    return clonecore::Result<OnlineDirectSourceLayout>::failure(
        all_used.error());
  }
  const auto ranges = validate_layout_ranges(layout);
  if (!ranges) {
    return clonecore::Result<OnlineDirectSourceLayout>::failure(
        ranges.error());
  }
  return clonecore::Result<OnlineDirectSourceLayout>::success(
      std::move(layout));
}

clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_online_direct_composite_reader(
    const clonecore::ISourceDiskReader* read_only_physical_source,
    std::vector<OnlineDirectSnapshotReader> snapshot_readers,
    std::vector<clonecore::ByteRange> static_physical_ranges) {
  return make_online_direct_composite_reader(
      read_only_physical_source,
      std::move(snapshot_readers),
      {},
      std::move(static_physical_ranges));
}

static clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_online_direct_composite_reader_impl(
    const clonecore::ISourceDiskReader* read_only_physical_source,
    std::vector<OnlineDirectSnapshotReader> snapshot_readers,
    std::vector<OnlineDirectLockedReader> locked_readers,
    std::vector<clonecore::ByteRange> static_physical_ranges,
    std::optional<OnlineDirectEspReaderRoute> esp_reader) {
  if (read_only_physical_source == nullptr ||
      (snapshot_readers.empty() && locked_readers.empty()) ||
      static_physical_ranges.empty() ||
      read_only_physical_source->logical_sector_size() == 0) {
    return clonecore::Result<
        std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
        direct_error(
            clonecore::ErrorCode::invalid_argument,
            ERROR_INVALID_PARAMETER,
            L"オンラインSnapshot合成Reader生成",
            L"物理Reader、整合性Reader、または固定領域がありません"));
  }
  std::sort(
      snapshot_readers.begin(),
      snapshot_readers.end(),
      [](const auto& left, const auto& right) {
        return left.disk_offset < right.disk_offset;
      });
  std::sort(
      locked_readers.begin(),
      locked_readers.end(),
      [](const auto& left, const auto& right) {
        return left.disk_offset < right.disk_offset;
      });
  std::sort(
      static_physical_ranges.begin(),
      static_physical_ranges.end(),
      range_less);
  std::uint64_t previous_end{};
  for (std::size_t index = 0; index < snapshot_readers.size(); ++index) {
    const auto& route = snapshot_readers[index];
    std::uint64_t end{};
    if (!route.reader || route.length == 0 ||
        !checked_add(route.disk_offset, route.length, end) ||
        end > read_only_physical_source->size_bytes() ||
        (index != 0 && route.disk_offset < previous_end) ||
        route.reader->size_bytes() != route.length ||
        route.reader->logical_sector_size() !=
            read_only_physical_source->logical_sector_size()) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          direct_error(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_INVALID_DATA,
              L"オンラインSnapshot Reader再確認",
              L"Snapshot Readerの範囲、寸法、セクター、または重複が不正です"));
    }
    previous_end = end;
  }
  previous_end = 0;
  for (std::size_t index = 0; index < locked_readers.size(); ++index) {
    const auto& route = locked_readers[index];
    std::uint64_t end{};
    if (!route.reader || route.length == 0 ||
        !checked_add(route.disk_offset, route.length, end) ||
        end > read_only_physical_source->size_bytes() ||
        (index != 0 && route.disk_offset < previous_end) ||
        route.reader->size_bytes() != route.length ||
        route.reader->logical_sector_size() !=
            read_only_physical_source->logical_sector_size()) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          direct_error(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_INVALID_DATA,
              L"オンラインVolume lock Reader再確認",
              L"Volume lock Readerの範囲、寸法、セクター、または重複が不正です"));
    }
    previous_end = end;
  }
  previous_end = 0;
  for (std::size_t index = 0;
       index < static_physical_ranges.size(); ++index) {
    const auto& fixed = static_physical_ranges[index];
    std::uint64_t end{};
    if (fixed.length == 0 || !checked_add(fixed.offset, fixed.length, end) ||
        end > read_only_physical_source->size_bytes() ||
        (index != 0 && fixed.offset < previous_end)) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          direct_error(
              clonecore::ErrorCode::invalid_data,
              ERROR_INVALID_DATA,
              L"オンライン固定領域Reader再確認",
              L"固定領域がディスク境界外または重複しています"));
    }
    previous_end = end;
  }
  if (esp_reader) {
    const auto& esp = *esp_reader;
    std::uint64_t end{};
    if (!esp.reader || esp.length == 0 ||
        !checked_add(esp.disk_offset, esp.length, end) ||
        end > read_only_physical_source->size_bytes() ||
        esp.reader->size_bytes() != esp.length ||
        esp.reader->logical_sector_size() !=
            read_only_physical_source->logical_sector_size() ||
        esp.disk_offset % read_only_physical_source->logical_sector_size() != 0 ||
        esp.length % read_only_physical_source->logical_sector_size() != 0) {
      return clonecore::Result<
          std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
          direct_error(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_INVALID_DATA,
              L"オンラインESP Reader再確認",
              L"保持ESP Readerの範囲、寸法、またはセクターが不正です"));
    }
    const auto overlaps_esp = [&](const std::uint64_t offset,
                                  const std::uint64_t length) {
      return esp.disk_offset < offset + length && offset < end;
    };
    for (const auto& snapshot : snapshot_readers) {
      if (overlaps_esp(snapshot.disk_offset, snapshot.length)) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンラインESP Reader経路分離",
                L"ESP領域とSnapshot領域が重複しています"));
      }
    }
    for (const auto& locked : locked_readers) {
      if (overlaps_esp(locked.disk_offset, locked.length)) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンラインESP Reader経路分離",
                L"ESP領域とVolume lock領域が重複しています"));
      }
    }
    for (const auto& fixed : static_physical_ranges) {
      if (overlaps_esp(fixed.offset, fixed.length)) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンラインESP Reader経路分離",
                L"ESP領域と固定領域が重複しています"));
      }
    }
  }
  for (const auto& snapshot : snapshot_readers) {
    const std::uint64_t snapshot_end =
        snapshot.disk_offset + snapshot.length;
    for (const auto& fixed : static_physical_ranges) {
      const std::uint64_t fixed_end = fixed.offset + fixed.length;
      if (snapshot.disk_offset < fixed_end && fixed.offset < snapshot_end) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンライン合成Reader経路分離",
                L"Snapshot領域と固定領域が重複しています"));
      }
    }
    for (const auto& locked : locked_readers) {
      const std::uint64_t locked_end = locked.disk_offset + locked.length;
      if (snapshot.disk_offset < locked_end &&
          locked.disk_offset < snapshot_end) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンライン合成Reader経路分離",
                L"Snapshot領域とVolume lock領域が重複しています"));
      }
    }
  }
  for (const auto& locked : locked_readers) {
    const std::uint64_t locked_end = locked.disk_offset + locked.length;
    for (const auto& fixed : static_physical_ranges) {
      const std::uint64_t fixed_end = fixed.offset + fixed.length;
      if (locked.disk_offset < fixed_end && fixed.offset < locked_end) {
        return clonecore::Result<
            std::unique_ptr<clonecore::ISourceDiskReader>>::failure(
            direct_error(
                clonecore::ErrorCode::invalid_data,
                ERROR_INVALID_DATA,
                L"オンライン合成Reader経路分離",
                L"Volume lock領域と固定領域が重複しています"));
      }
    }
  }
  std::unique_ptr<clonecore::ISourceDiskReader> reader =
      std::make_unique<OnlineDirectCompositeReader>(
          read_only_physical_source,
          std::move(snapshot_readers),
          std::move(locked_readers),
          std::move(static_physical_ranges),
          std::move(esp_reader));
  return clonecore::Result<
      std::unique_ptr<clonecore::ISourceDiskReader>>::success(
      std::move(reader));
}

clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_online_direct_composite_reader(
    const clonecore::ISourceDiskReader* read_only_physical_source,
    std::vector<OnlineDirectSnapshotReader> snapshot_readers,
    std::vector<OnlineDirectLockedReader> locked_readers,
    std::vector<clonecore::ByteRange> static_physical_ranges) {
  return make_online_direct_composite_reader_impl(
      read_only_physical_source, std::move(snapshot_readers),
      std::move(locked_readers), std::move(static_physical_ranges),
      std::nullopt);
}

clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_online_direct_composite_reader(
    const clonecore::ISourceDiskReader* read_only_physical_source,
    std::vector<OnlineDirectSnapshotReader> snapshot_readers,
    std::vector<OnlineDirectLockedReader> locked_readers,
    std::vector<clonecore::ByteRange> static_physical_ranges,
    OnlineDirectEspReaderRoute esp_reader) {
  return make_online_direct_composite_reader_impl(
      read_only_physical_source, std::move(snapshot_readers),
      std::move(locked_readers), std::move(static_physical_ranges),
      std::move(esp_reader));
}

bool matches_online_direct_gpt_copy_plan(
    const clonecore::GptDisk& plan, const diskmodel::DiskInfo& observed) {
  const auto matches_guid = [](const clonecore::GptGuid& guid, const std::wstring& text) {
    GUID native{};
    static_assert(sizeof(native) == sizeof(guid.bytes));
    std::memcpy(&native, guid.bytes.data(), sizeof(native));
    wchar_t expected[39]{};
    return !guid.is_zero() && StringFromGUID2(native, expected, 39) == 39 &&
        equals_case_insensitive(text, expected);
  };
  if (!plan.logical_sector_size || observed.partition_style != diskmodel::PartitionStyle::gpt ||
      observed.logical_sector_size != plan.logical_sector_size || !plan.sector_count ||
      observed.size_bytes % plan.logical_sector_size != 0 ||
      observed.size_bytes / plan.logical_sector_size != plan.sector_count ||
      !matches_guid(plan.disk_guid, observed.disk_identifier) || plan.partitions.empty() ||
      observed.partitions.size() != plan.partitions.size()) return false;
  for (const auto& expected : plan.partitions) {
    if (expected.first_lba > expected.last_lba || expected.last_lba >= plan.sector_count) return false;
    const auto offset = expected.first_lba * plan.logical_sector_size;
    const auto length = (expected.last_lba - expected.first_lba + 1) * plan.logical_sector_size;
    const auto matches = std::count_if(observed.partitions.begin(), observed.partitions.end(),
        [&](const auto& part) {
          return part.style == diskmodel::PartitionStyle::gpt && part.offset_bytes == offset &&
              part.size_bytes == length && matches_guid(expected.type_guid, part.type) &&
              matches_guid(expected.unique_guid, part.identifier);
        });
    if (matches != 1) return false;
  }
  return true;
}

clonecore::Result<OnlineDirectGptTargetVolumes> resolve_online_direct_gpt_target_volumes(
    const clonecore::GptDisk& plan, const diskmodel::DiskInfo& target,
    std::uint64_t esp_offset, std::uint64_t windows_offset, std::uint64_t recovery_offset,
    std::span<const bootrepair::BootVolumeObservation> volumes) {
  using Result = clonecore::Result<OnlineDirectGptTargetVolumes>;
  const auto mismatch = [] {
    return Result::failure(direct_error(clonecore::ErrorCode::identity_mismatch, ERROR_INVALID_DATA,
        L"GPT target volume binding",
        L"コピー先区画とボリュームの対応を確認できません。 / Target partition and volume identities do not match."));
  };
  if (target.is_system_disk || target.offline != false || target.read_only != false ||
      target.removable != false || !matches_online_direct_gpt_copy_plan(plan, target) ||
      esp_offset == windows_offset || windows_offset == recovery_offset || esp_offset == recovery_offset) {
    return mismatch();
  }

  OnlineDirectGptTargetVolumes bound;
  struct Role {
    std::uint64_t offset;
    const clonecore::GptGuid& type;
    const wchar_t* filesystem;
    OnlineDirectGptTargetVolume& binding;
  };
  const std::array roles{
      Role{esp_offset, clonecore::gpt_type_efi_system(), L"FAT32", bound.esp},
      Role{windows_offset, clonecore::gpt_type_basic_data(), L"NTFS", bound.windows},
      Role{recovery_offset, clonecore::gpt_type_windows_recovery(), L"NTFS", bound.recovery}};
  bool missing = false;
  for (const auto& role : roles) {
    const auto planned = std::find_if(plan.partitions.begin(), plan.partitions.end(), [&](const auto& part) {
      return part.first_lba * plan.logical_sector_size == role.offset && part.type_guid == role.type;
    });
    if (planned == plan.partitions.end()) return mismatch();
    const auto partition = std::find_if(target.partitions.begin(), target.partitions.end(),
        [&](const auto& part) { return part.offset_bytes == role.offset; });
    if (partition == target.partitions.end()) return mismatch();
    role.binding.partition = *partition;
    for (const auto& volume : volumes) {
      const auto& location = volume.location;
      if (location.disk_number != target.disk_number || location.starting_offset != role.offset) continue;
      if (!role.binding.volume_name.empty() || location.extent_length != partition->size_bytes ||
          !equals_case_insensitive(location.file_system, role.filesystem) ||
          !is_canonical_volume_guid_path(volume.volume_name) ||
          equals_case_insensitive(volume.volume_name, LR"(\\?\Volume{00000000-0000-0000-0000-000000000000}\)")) {
        return mismatch();
      }
      if (std::count_if(volumes.begin(), volumes.end(), [&](const auto& other) {
            return equals_case_insensitive(other.volume_name, volume.volume_name);
          }) != 1) return mismatch();
      role.binding.volume_name = volume.volume_name;
    }
    if (role.binding.volume_name.empty()) missing = true;
  }
  if (missing) {
    return Result::failure(direct_error(clonecore::ErrorCode::verification_failed, ERROR_NOT_FOUND,
        L"GPT target volume arrival",
        L"コピー先のボリュームがまだ列挙されていません。 / A target volume has not appeared."));
  }
  return Result::success(std::move(bound));
}

clonecore::Result<OnlineDirectCloneReport>
execute_online_direct_clone(
    const OnlineDirectCloneRequest& request,
    const OnlineDirectCloneDependencies& dependencies,
    const std::function<clonecore::Status()>& recheck_operation_slot) {
  const auto valid = validate_dependencies(request, dependencies);
  if (!valid) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        valid.error());
  }

  auto initial = dependencies.reidentify_clone(
      request.expected_source,
      request.expected_target,
      request.confirmation);
  if (!initial) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        initial.error());
  }
  const auto initial_safe = validate_observation(initial.value());
  if (!initial_safe) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        initial_safe.error());
  }
  const auto initial_layouts = validate_reviewed_layouts(
      request, initial.value(), L"開始時");
  if (!initial_layouts) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        initial_layouts.error());
  }

  auto source = dependencies.open_read_only_source(
      request.expected_source);
  if (!source) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        source.error());
  }
  if (!source.value().reader) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        direct_error(
            clonecore::ErrorCode::internal_error,
            ERROR_INVALID_HANDLE,
            L"オンライン直接クローン コピー元Reader",
            L"検証済みの読取り専用物理Readerがありません"));
  }
  const auto source_identity = clonecore::validate_stable_identity(
      request.expected_source,
      source.value().observed.identity,
      L"オンライン直接クローン コピー元");
  if (!source_identity) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        source_identity.error());
  }

  std::vector<clonecore::VolumeBitmapBinding> volume_bindings;
  std::vector<std::uint32_t> connected_mbr_signatures;
  if (source.value().observed.observed.partition_style ==
      diskmodel::PartitionStyle::gpt) {
    const auto gpt = clonecore::parse_gpt(*source.value().reader);
    if (!gpt) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          gpt.error());
    }
    auto bindings = dependencies.query_gpt_bindings(
        source.value().observed.observed, gpt.value());
    if (!bindings) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          bindings.error());
    }
    volume_bindings = bindings.take_value();
  } else if (
      source.value().observed.observed.partition_style ==
      diskmodel::PartitionStyle::mbr) {
    const auto mbr = clonecore::parse_mbr(*source.value().reader);
    if (!mbr) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          mbr.error());
    }
    auto bindings = dependencies.query_mbr_bindings(
        source.value().observed.observed, mbr.value());
    if (!bindings) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          bindings.error());
    }
    volume_bindings = bindings.take_value();
    auto signatures = dependencies.collect_mbr_signatures(
        request.expected_source, mbr.value());
    if (!signatures) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          signatures.error());
    }
    connected_mbr_signatures = signatures.take_value();
  } else {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        direct_error(
            clonecore::ErrorCode::unsupported_layout,
            ERROR_NOT_SUPPORTED,
            L"オンライン直接クローン コピー元形式",
            L"GPTまたはMBRコピー元だけを扱えます"));
  }

  auto layout = build_online_direct_source_layout(
      source.value().observed.observed,
      *source.value().reader,
      volume_bindings);
  if (!layout) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        layout.error());
  }
  if (layout.value().esp_partition && !dependencies.synthetic_gpt_capture_trial &&
      (!request.expected_source.is_system_disk || dependencies.synthetic_gpt_copy_admission ||
       dependencies.synthetic_gpt_post_copy_trial || dependencies.synthetic_gpt_existing_target_trial)) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        direct_error(
            clonecore::ErrorCode::unsupported_layout,
            ERROR_NOT_SUPPORTED,
            L"GPT source capture admission",
            L"通常のGPT照合にはシステムコピー元と製品の取得経路が必要です。 / GPT source verification requires the system disk and the product capture path."));
  }
  std::optional<bootrepair::CloneSourceWinReState> source_winre;
  if (request.expected_source.is_system_disk) {
    auto inspected = [&]() -> clonecore::Result<bootrepair::CloneSourceWinReState> {
      try {
        return dependencies.inspect_source_winre(initial.value().source);
      } catch (...) {
        return clonecore::Result<bootrepair::CloneSourceWinReState>::failure(direct_error(
            clonecore::ErrorCode::internal_error, ERROR_UNHANDLED_EXCEPTION,
            L"オンライン直接クローン WinRE元状態診断", L"読取り専用診断の例外により書込み前に停止しました"));
      }
    }();
    if (!inspected) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(inspected.error());
    }
    const auto state_valid = bootrepair::validate_clone_source_winre_state(
        inspected.value(), initial.value().source);
    if (!state_valid) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(state_valid.error());
    }
    if(inspected.value().snapshot_content)
      return clonecore::Result<OnlineDirectCloneReport>::failure(direct_error(
          clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,L"Clone source preflight content",
          L"事前診断をSnapshot所有の証明として使用できません。 / Preflight cannot supply snapshot ownership evidence."));
    // The current native metadata backend accepts Enabled sources only.
    // Disabled-preservation must acquire its own verified backend before this
    // preflight gate is removed; do not copy the target and fail deterministically later.
    if(inspected.value().enablement!=bootrepair::WinReEnablement::enabled)
      return clonecore::Result<OnlineDirectCloneReport>::failure(direct_error(
          clonecore::ErrorCode::unsupported_layout,ERROR_NOT_SUPPORTED,L"Online direct clone WinRE policy",
          L"WinREが無効な状態を保持する処理は未対応のため、書込み前に停止します。 / Disabled WinRE preservation is not yet supported; no target writes were started."));
    const bool windows_snapshotted = std::any_of(
        layout.value().snapshot_partitions.begin(), layout.value().snapshot_partitions.end(),
        [&](const auto& p) { return p.disk_offset == inspected.value().windows_partition_offset; });
    if (!windows_snapshotted) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(direct_error(
          clonecore::ErrorCode::identity_mismatch, ERROR_INVALID_DATA,
          L"オンライン直接クローン WinRE元Windows区画", L"診断したWindows区画がNTFS Snapshot計画にありません"));
    }
    source_winre = inspected.take_value();
  }
  vssrequester::WorkflowRequest workflow{
      .administrator = request.administrator,
      .capture_system_esp = layout.value().esp_partition.has_value(),
  };
  workflow.volumes.reserve(layout.value().snapshot_partitions.size());
  for (const auto& partition : layout.value().snapshot_partitions) {
    workflow.volumes.push_back(vssrequester::VolumeRequest{
        .volume_guid_path = partition.volume_guid_path,
        .file_system = L"NTFS",
    });
  }

  bool copy_callback_called = false;
  bool destructive_phase_started = false;
  bool target_offline_verified = false;
  const bool boot_finalization_required =
      request.expected_source.is_system_disk;
  bool boot_finalization_completed = false;
  std::optional<bootrepair::CloneBootFinalizationReport> finalized_boot;
  std::optional<OnlineDirectCloneEngineReport> engine_report;
  const bool used_vss_snapshot = !layout.value().snapshot_partitions.empty();
  const auto copy_consistent_source =
      [&](const vssrequester::SnapshotCopyContext& snapshot_context) {
        try {
          const auto& mappings = snapshot_context.mappings;
        if (copy_callback_called ||
            snapshot_context.snapshot_set_id.empty() ||
            mappings.size() != layout.value().snapshot_partitions.size()) {
          return clonecore::Status::failure(direct_error(
              clonecore::ErrorCode::identity_mismatch,
              ERROR_INVALID_DATA,
              L"オンライン直接クローン Snapshot対応件数",
              L"Snapshotコピーは1回だけ、計画と同じ件数でなければなりません"));
        }
        copy_callback_called = true;

        // The workflow supplies request order, but verify the volume binding
        // again at the reader boundary before opening any snapshot or target.
        for (std::size_t index = 0; index < mappings.size(); ++index) {
          if (!equals_case_insensitive(
                  mappings[index].original_volume_guid_path,
                  layout.value().snapshot_partitions[index].volume_guid_path)) {
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::identity_mismatch,
                ERROR_INVALID_DATA,
                L"オンライン直接クローン Snapshot元Volume対応",
                L"Snapshotが確認済みコピー元Volumeに一致しません。 / Snapshot does not match the verified source volume."));
          }
        }

        std::optional<OnlineDirectGptOwnedCapture> owned_gpt;
        bootrepair::CloneSourceSnapshotGuard owned_gpt_guard;
        bool gpt_target_layout_mutable=false;
        if (layout.value().esp_partition) {
          if (!source_winre ||
              !snapshot_context.acquire_owned_esp ||
              !snapshot_context.owned_esp_ntfs_evidence) {
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::verification_failed,
                ERROR_INVALID_HANDLE,
                L"GPT source capture ownership",
                L"同一Snapshot世代のESP・回復入力を所有できません。 / The same-set ESP and recovery inputs are not owned."));
          }
          owned_gpt_guard = [&]() {
            auto current = dependencies.reidentify_clone(
                request.expected_source, request.expected_target,
                request.confirmation);
            if (!current) return clonecore::Status::failure(current.error());
            const auto safe = validate_observation(current.value());
            if (!safe) return safe;
            auto source_hash=imageformat::hash_tsumugi_physical_restore_target_layout_v1(
                current.value().source);
            if(!source_hash)return clonecore::Status::failure(source_hash.error());
            if(source_hash.value()!=request.expected_source_layout_hash)
              return clonecore::Status::failure(direct_error(
                  clonecore::ErrorCode::identity_mismatch,ERROR_DEVICE_REINITIALIZATION_NEEDED,
                  L"GPT source recovery owner layout",
                  L"保持中にコピー元配置が変化しました。 / Source layout changed while held."));
            if(!gpt_target_layout_mutable){
              const auto layouts=validate_reviewed_layouts(
                  request,current.value(),L"GPT回復入力保持中");
              if(!layouts)return layouts;
            }
            return bootrepair::validate_clone_source_winre_state(
                *source_winre, current.value().source);
          };
          auto delivery = snapshot_context.acquire_owned_esp();
          if (!delivery) {
            return clonecore::Status::failure(delivery.error());
          }
          auto captured = open_online_direct_owned_gpt_capture(
              snapshot_context, layout.value(), *source_winre,
              source.value().observed.observed, delivery.take_value(),
              owned_gpt_guard);
          if (!captured) {
            return clonecore::Status::failure(captured.error());
          }
          owned_gpt.emplace(captured.take_value());
          if (dependencies.synthetic_gpt_existing_target_trial) {
            return run_synthetic_existing_gpt_target_trial(
                request,dependencies,snapshot_context,*owned_gpt,
                owned_gpt_guard);
          }
        }

        std::vector<OnlineDirectSnapshotReader> snapshot_readers;
        std::vector<clonecore::SnapshotVolumeBitmapBinding>
            bitmap_bindings;
        snapshot_readers.reserve(mappings.size());
        bitmap_bindings.reserve(mappings.size());
        for (std::size_t index = 0;
             index < mappings.size(); ++index) {
          const auto& partition =
              layout.value().snapshot_partitions[index];
          if (mappings[index].snapshot_id.empty()) {
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::identity_mismatch,
                ERROR_INVALID_DATA,
                L"オンライン直接クローン Snapshot ID",
                L"Snapshot IDが空のためコピーを開始できません"));
          }
          auto reader = dependencies.open_snapshot_reader(
              vssrequester::SnapshotVolumeOpenRequest{
                  .snapshot_device_path =
                      mappings[index].snapshot_device_path,
                  .expected_size_bytes = partition.length,
                  .logical_sector_size =
                      request.expected_source.logical_sector_size,
              });
          if (!reader) {
            return clonecore::Status::failure(reader.error());
          }
          snapshot_readers.push_back(OnlineDirectSnapshotReader{
              .partition_index = partition.partition_index,
              .disk_offset = partition.disk_offset,
              .length = partition.length,
              .reader = reader.take_value(),
          });
          bitmap_bindings.push_back(
              clonecore::SnapshotVolumeBitmapBinding{
                  .partition_entry_index = partition.partition_index,
                  .snapshot_device_path =
                      mappings[index].snapshot_device_path,
              });
        }
        std::vector<OnlineDirectLockedReader> locked_readers;
        locked_readers.reserve(layout.value().locked_partitions.size());
        for (const auto& partition : layout.value().locked_partitions) {
          auto reader = dependencies.open_locked_volume(
              OnlineDirectLockedVolumeOpenRequest{
                  .physical_disk_number =
                      source.value().observed.observed.disk_number,
                  .partition_index = partition.partition_index,
                  .disk_offset = partition.disk_offset,
                  .length = partition.length,
                  .logical_sector_size =
                      request.expected_source.logical_sector_size,
                  .volume_guid_path = partition.volume_guid_path,
                  .expected_file_system = partition.file_system,
              });
          if (!reader || !reader.value()) {
            return clonecore::Status::failure(
                reader
                    ? direct_error(
                          clonecore::ErrorCode::internal_error,
                          ERROR_INVALID_HANDLE,
                          L"オンラインFAT/exFAT Volume lock Reader",
                          L"Volume lock openerが空のReaderを返しました")
                    : reader.error());
          }
          locked_readers.push_back(OnlineDirectLockedReader{
              .partition_index = partition.partition_index,
              .disk_offset = partition.disk_offset,
              .length = partition.length,
              .file_system = partition.file_system,
              .reader = reader.take_value(),
          });
        }
        std::optional<OnlineDirectEspReaderRoute> esp_route;
        if (owned_gpt) {
          const auto& esp = *layout.value().esp_partition;
          esp_route.emplace(OnlineDirectEspReaderRoute{
              .partition_index = esp.partition_index,
              .disk_offset = esp.disk_offset,
              .length = esp.length,
              .reader = std::make_unique<OnlineDirectOwnedGptEspReader>(
                  *owned_gpt, owned_gpt_guard),
          });
        }
        auto composite = esp_route
            ? make_online_direct_composite_reader(
                  source.value().reader.get(), std::move(snapshot_readers),
                  std::move(locked_readers),
                  layout.value().static_physical_ranges,
                  std::move(*esp_route))
            : make_online_direct_composite_reader(
                  source.value().reader.get(), std::move(snapshot_readers),
                  std::move(locked_readers),
                  layout.value().static_physical_ranges);
        if (!composite) {
          return clonecore::Status::failure(composite.error());
        }
        std::unique_ptr<clonecore::INtfsUsedRangeProvider> bitmap_provider;
        if (bitmap_bindings.empty()) {
          bitmap_provider =
              std::make_unique<RejectingNtfsUsedRangeProvider>();
        } else {
          auto made_provider =
              dependencies.make_snapshot_bitmap_provider(
                  std::move(bitmap_bindings));
          if (!made_provider || !made_provider.value()) {
            return clonecore::Status::failure(
                made_provider
                    ? direct_error(
                          clonecore::ErrorCode::internal_error,
                          ERROR_INVALID_HANDLE,
                          L"オンラインSnapshot Bitmap Provider",
                          L"Bitmap Provider Factoryが空を返しました")
                    : made_provider.error());
          }
          bitmap_provider = made_provider.take_value();
        }

        // This is the final source/target reidentification immediately before
        // the first target state change. Rebuild the source route plan from
        // the still-open physical reader to reject a layout change that the
        // stable device identity alone cannot detect.
        auto final_observation = dependencies.reidentify_clone(
            request.expected_source,
            request.expected_target,
            request.confirmation);
        if (!final_observation) {
          return clonecore::Status::failure(final_observation.error());
        }
        const auto final_safe =
            validate_observation(final_observation.value());
        if (!final_safe) {
          return final_safe;
        }
        const auto final_reviewed_layouts = validate_reviewed_layouts(
            request, final_observation.value(), L"書込み直前");
        if (!final_reviewed_layouts) {
          return final_reviewed_layouts;
        }
        auto current_layout = build_online_direct_source_layout(
            final_observation.value().source,
            *composite.value(),
            volume_bindings);
        if (!current_layout ||
            !same_source_layout(layout.value(), current_layout.value())) {
          return clonecore::Status::failure(
              current_layout
                  ? direct_error(
                        clonecore::ErrorCode::identity_mismatch,
                        ERROR_INVALID_DATA,
                        L"オンライン直接クローン レイアウト再検査",
                        L"Snapshot取得後にコピー元レイアウトが変更されました")
                   : current_layout.error());
        }
        if (owned_gpt) {
          auto checked = owned_gpt->held_recovery->revalidate();
          if (!checked) return checked;
          const auto& esp = *layout.value().esp_partition;
          const auto first = composite.value()->read(
              esp.disk_offset, request.expected_source.logical_sector_size);
          if (!first) return clonecore::Status::failure(first.error());
          const auto last = composite.value()->read(
              esp.disk_offset + esp.length - request.expected_source.logical_sector_size,
              request.expected_source.logical_sector_size);
          if (!last) return clonecore::Status::failure(last.error());
          checked = owned_gpt_guard();
          if (!checked) return checked;
          if (dependencies.synthetic_gpt_capture_trial && !dependencies.synthetic_gpt_copy_admission) {
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::unsupported_layout, ERROR_NOT_SUPPORTED,
                L"GPT synthetic product composite proof",
                L"合成VMで同一世代ESP・NTFS複合Readerを照合しました。 / The synthetic same-set source reader was verified."));
          }
        }

        std::unique_ptr<vssrequester::VssDiffAreaOperationMonitor>
            diff_area_monitor;
        OnlineDirectCloneRequest active_request = request;
        if (used_vss_snapshot && dependencies.make_diff_area_monitor) {
          if (clonecore::disk_operation_cancellation_requested(
                  request.callbacks)) {
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::cancelled,
                ERROR_CANCELLED,
                L"オンライン直接クローン VSS差分領域初回poll",
                L"初回target変更前に取消要求を確認しました"));
          }
          auto made_monitor =
              dependencies.make_diff_area_monitor(snapshot_context);
          if (!made_monitor || !made_monitor.value()) {
            return clonecore::Status::failure(
                made_monitor
                    ? direct_error(
                          clonecore::ErrorCode::internal_error,
                          ERROR_INVALID_HANDLE,
                          L"オンライン直接クローン VSS差分領域monitor",
                          L"製品monitor factoryが空のmonitorを返しました")
                    : made_monitor.error());
          }
          diff_area_monitor = made_monitor.take_value();
          const auto monitored = diff_area_monitor->initial_poll();
          if (!monitored) {
            return monitored;
          }
          active_request.callbacks =
              diff_area_monitor->callbacks(request.callbacks);
        }

        std::unique_ptr<bootrepair::ICloneSourceRegisteredWinReSnapshot> source_snapshot;
        if (owned_gpt) {
          auto checked = owned_gpt->held_recovery->revalidate();
          if (!checked) return checked;
          checked = owned_gpt_guard();
          if (!checked) return checked;
          const auto& content = owned_gpt->values.evidence.content;
          checked = bootrepair::verify_held_clone_source_winre_snapshot_content(
              content, *owned_gpt->held_recovery);
          if (!checked) return checked;
          source_winre->snapshot_content = content;
        }
        if(boot_finalization_required && !owned_gpt) {
          if(!snapshot_context.revalidate_snapshot_generation)
            return clonecore::Status::failure(direct_error(clonecore::ErrorCode::verification_failed,
                ERROR_INVALID_HANDLE,L"Clone source snapshot generation",
                L"所有中のSnapshot世代を確認できません。 / Active snapshot generation is not verified."));
          bootrepair::CloneSourceWinReSnapshotRequest capture{
              .source=*source_winre,.reviewed_source=final_observation.value().source,
              .snapshot_set_id=snapshot_context.snapshot_set_id};
          const std::array<std::uint64_t,2> offsets{source_winre->windows_partition_offset,
              *source_winre->registered_partition_offset};
          for(std::size_t role=0;role<offsets.size();++role) {
            const auto part=std::find_if(layout.value().snapshot_partitions.begin(),
                layout.value().snapshot_partitions.end(),[&](const auto& p){return p.disk_offset==offsets[role];});
            if(part==layout.value().snapshot_partitions.end())
              return clonecore::Status::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
                  ERROR_NOT_FOUND,L"Clone source recovery snapshot mapping",
                  L"回復入力のSnapshot対応がありません。 / Recovery inputs have no snapshot mapping."));
            const auto index=static_cast<std::size_t>(part-layout.value().snapshot_partitions.begin());
            const auto& mapping=mappings[index];
            capture.volumes[role]={mapping.original_volume_guid_path,mapping.snapshot_device_path,
                mapping.snapshot_id,mapping.provider_id,mapping.creation_timestamp,part->disk_offset,part->length};
          }
          const diskmodel::PartitionInfo* system_partition=nullptr;
          for(const auto& partition:capture.reviewed_source.partitions) {
            if(!partition.bootable)continue;
            if(system_partition || !equals_case_insensitive(partition.type,L"0x07"))
              return clonecore::Status::failure(direct_error(clonecore::ErrorCode::verification_failed,
                  ERROR_NOT_SUPPORTED,L"Clone source system partition",
                  L"起動領域を一意に確認できません。 / System partition is not uniquely verified."));
            system_partition=&partition;
          }
          const auto system_part=std::find_if(layout.value().snapshot_partitions.begin(),
              layout.value().snapshot_partitions.end(),[&](const auto& p){return system_partition &&
                  p.disk_offset==system_partition->offset_bytes && p.length==system_partition->size_bytes;});
          if(system_part==layout.value().snapshot_partitions.end())
            return clonecore::Status::failure(direct_error(clonecore::ErrorCode::verification_failed,
                ERROR_NOT_FOUND,L"Clone source system snapshot",
                L"起動領域のSnapshotがありません。 / System partition has no snapshot mapping."));
          const auto system_index=static_cast<std::size_t>(system_part-layout.value().snapshot_partitions.begin());
          const auto system_mapping=mappings[system_index];
          const bootrepair::CloneWinReSnapshotVolume system_volume{
              system_mapping.original_volume_guid_path,system_mapping.snapshot_device_path,
              system_mapping.snapshot_id,system_mapping.provider_id,system_mapping.creation_timestamp,
              system_part->disk_offset,system_part->length};
          const auto asr=vssrequester::validate_asr_ntfs_bcd_snapshot(snapshot_context,system_mapping);
          if(!asr)return asr;
          const auto planned=bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(capture,system_volume);
          if(!planned)return clonecore::Status::failure(planned.error());
          const auto guard=[&,system_mapping]() -> clonecore::Status {
            auto active=vssrequester::validate_asr_ntfs_bcd_snapshot(snapshot_context,system_mapping);if(!active)return active;
            const auto current=dependencies.reidentify_clone_selection(request.expected_source,request.expected_target);
            if(!current)return clonecore::Status::failure(current.error());
            const auto identity=clonecore::validate_stable_identity(request.expected_source,
                current.value().source_identity,L"Retained clone source");
            if(!identity)return identity;
            const auto source_valid=bootrepair::validate_clone_source_winre_state(*source_winre,current.value().source);
            if(!source_valid)return source_valid;
            const auto hash=imageformat::hash_tsumugi_physical_restore_target_layout_v1(current.value().source);
            if(!hash)return clonecore::Status::failure(hash.error());
            if(hash.value()!=request.expected_source_layout_hash)
              return clonecore::Status::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
                  ERROR_DEVICE_REINITIALIZATION_NEEDED,L"Retained clone source layout",
                  L"コピー元構成が変更されました。 / Source layout changed."));
            return vssrequester::validate_asr_ntfs_bcd_snapshot(snapshot_context,system_mapping);
          };
          auto opened=dependencies.open_source_winre_snapshot(capture,system_volume,guard);
          if(!opened)return clonecore::Status::failure(opened.error());
          if(!opened.value())return clonecore::Status::failure(direct_error(clonecore::ErrorCode::internal_error,
              ERROR_INVALID_HANDLE,L"Clone source snapshot ownership",
              L"回復入力を保持できません。 / Recovery inputs were not retained."));
          source_snapshot=opened.take_value();
          auto checked=source_snapshot->revalidate();if(!checked)return checked;
          bootrepair::CloneSourceWinReSnapshotContent content{.snapshot_set_id=snapshot_context.snapshot_set_id};
          const auto& files=source_snapshot->files();
          for(std::size_t i=0;i<files.size();++i)content.files[i]={files[i].identity.length,files[i].sha256};
          checked=bootrepair::verify_clone_source_winre_snapshot_content(content,files);if(!checked)return checked;
          if(source_snapshot->xml_snapshot().size()!=content.files[0].length)
            return clonecore::Status::failure(direct_error(clonecore::ErrorCode::verification_failed,
                ERROR_INVALID_DATA,L"Clone source retained XML",
                L"保持したXMLの長さが一致しません。 / Retained XML length does not match."));
          source_winre->snapshot_content=std::move(content);
        }

        using Writer = clonecore::Result<clonecore::ITargetDiskWriter*>;
        std::optional<diskmodel::PhysicalTargetHandle> target_handle;
        std::optional<clonecore::GptDisk> planned_gpt;
        const auto open_reviewed_target = [&]() -> Writer {
          const auto offline = dependencies.set_clone_target_offline(
              request.expected_source, request.expected_target, request.confirmation, true);
          if (!offline) return Writer::failure(offline.error());
          destructive_phase_started = true;

          auto target = dependencies.open_offline_target(request.expected_target, request.confirmation);
          if (!target) return Writer::failure(target.error());
          const auto identities = clonecore::validate_clone_identities(
              request.expected_source, final_observation.value().source_identity,
              request.expected_target, target.value().observed.target_identity, request.confirmation);
          if (!identities) return Writer::failure(identities.error());
          auto hash = imageformat::hash_tsumugi_physical_restore_target_layout_v1(target.value().observed.target);
          if (!hash) return Writer::failure(hash.error());
          if (!target.value().target || hash.value() != request.expected_target_layout_hash) {
            return Writer::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
                ERROR_DEVICE_REINITIALIZATION_NEEDED, L"オンライン直接クローン 開いたコピー先レイアウト照合",
                L"開いたコピー先を最終確認の配置と照合できません。 / The opened target does not match the reviewed layout."));
          }
          target_handle.emplace(target.take_value());
          return Writer::success(target_handle->target.get());
        };

        OnlineDirectCloneEngineContext engine{
            .partition_style = layout.value().partition_style,
            .request = &active_request,
            .observed_source = &final_observation.value().source_identity,
            .observed_target = &final_observation.value().target_identity,
            .source = composite.value().get(),
            .snapshot_bitmap_provider = bitmap_provider.get(),
            .connected_mbr_signatures = connected_mbr_signatures,
        };
        if (owned_gpt) {
          engine.open_planned_gpt_target = [&](const clonecore::GptDisk& plan) -> Writer {
            if (planned_gpt || destructive_phase_started) {
              return Writer::failure(direct_error(clonecore::ErrorCode::verification_failed,
                  ERROR_INVALID_STATE, L"GPT target admission", L"コピー先の再利用を拒否しました。 / Repeated target admission."));
            }
            const auto revalidate_before_write = [&]() -> clonecore::Status {
              auto checked = snapshot_context.revalidate_snapshot_generation();
              if (checked) checked = snapshot_context.revalidate_asr_evidence(snapshot_context);
              if (checked) checked = owned_gpt->held_recovery->revalidate();
              if (checked) checked = owned_gpt_guard();
              if (!checked) return checked;
              if (recheck_operation_slot) return recheck_operation_slot();
              if (dependencies.synthetic_gpt_capture_trial) return clonecore::success_status();
              return clonecore::Status::failure(direct_error(clonecore::ErrorCode::confirmation_required,
                  ERROR_INVALID_STATE, L"GPT clone operation review",
                  L"元の操作計画に結び付いた中断記録の確認が必要です。 / The original operation's resume-slot review is required."));
            };
            auto checked = revalidate_before_write();
            if (!checked) return Writer::failure(checked.error());

            if (!dependencies.synthetic_gpt_capture_trial) {
              std::wstring message = L"EFI起動区画と回復データを照合し、GPTコピー計画を作成しました。 / "
                  L"The live ESP, recovery data and GPT copy plan were verified. ";
              if (owned_gpt->delivery.locked_log_uncompared()) {
                message += L"使用中のBCD.LOGは生データを二回読んで一致を確認しました。論理内容は比較できませんでした。 / "
                           L"Two raw reads of the locked BCD.LOG matched. Its logical contents could not be compared. ";
              }
              message += L"GPTシステムクローンのコピー先への書込みは未対応です。 / GPT system clone target writes are not yet supported.";
              return Writer::failure(direct_error(clonecore::ErrorCode::unsupported_layout,
                  ERROR_NOT_SUPPORTED, L"GPT target plan verified before writing", std::move(message)));
            }
            // Only the isolated copy trial has a target finalization adapter today.
            auto current = dependencies.reidentify_clone(request.expected_source, request.expected_target,
                                                         request.confirmation);
            if (!current) return Writer::failure(current.error());
            checked = validate_observation(current.value());
            if (checked) checked = validate_reviewed_layouts(request, current.value(), L"GPTコピー先を開く直前");
            if (checked) checked = dependencies.synthetic_gpt_copy_admission(current.value());
            if (!checked) return Writer::failure(checked.error());
            if (clonecore::disk_operation_cancellation_requested(active_request.callbacks)) {
              return Writer::failure(direct_error(clonecore::ErrorCode::cancelled, ERROR_CANCELLED,
                  L"GPT target admission", L"コピー先の変更前に中止しました。 / Cancelled before changing the target."));
            }
            planned_gpt.emplace(plan);
            auto opened = open_reviewed_target();
            if (!opened) return opened;
            checked = revalidate_before_write();
            if (!checked) return Writer::failure(checked.error());
            gpt_target_layout_mutable = true;
            return opened;
          };
        } else {
          const auto opened = open_reviewed_target();
          if (!opened) {
            if (!destructive_phase_started) return clonecore::Status::failure(opened.error());
            return clonecore::Status::failure(append_offline_failure(opened.error(),
                dependencies.set_physical_target_offline(request.expected_target, request.confirmation, true)));
          }
          engine.target = opened.value();
          engine.observed_target = &target_handle->observed.target_identity;
        }

        auto executed = dependencies.execute_clone_engine(engine);
        target_handle.reset();
        if (!destructive_phase_started) {
          if (!executed) return clonecore::Status::failure(executed.error());
          return clonecore::Status::failure(direct_error(clonecore::ErrorCode::verification_failed,
              ERROR_INVALID_STATE, L"GPT target admission", L"コピー先を開いた記録がありません。 / No target was opened."));
        }
        if (!executed) {
          return clonecore::Status::failure(append_offline_failure(executed.error(),
              dependencies.set_physical_target_offline(request.expected_target, request.confirmation, true)));
        }
        const std::uint64_t accounted_partitions =
            static_cast<std::uint64_t>(
                executed.value().copied_partition_count) +
            static_cast<std::uint64_t>(
                executed.value().recreated_partition_count);
        if (executed.value().copied_data_bytes == 0U ||
            executed.value().copied_data_bytes >
                request.expected_source.size_bytes ||
            accounted_partitions !=
                final_observation.value().source.partitions.size() ||
            !executed.value().read_back_verified ||
            all_zero(executed.value().verified_write_digest) ||
            !executed.value().partition_table_committed) {
          const auto protected_offline =
              dependencies.set_physical_target_offline(
                  request.expected_target,
                  request.confirmation,
                  true);
          return clonecore::Status::failure(append_offline_failure(
              direct_error(
                  clonecore::ErrorCode::verification_failed,
                  ERROR_CRC,
                  L"オンライン直接クローン 完了検証",
                  L"転送量、全パーティション、書込み証跡、読戻し検証、またはパーティション表確定が完了していません"),
              protected_offline));
        }

        if(source_snapshot) {
          const auto checked=source_snapshot->revalidate();
          if(!checked)return clonecore::Status::failure(append_offline_failure(checked.error(),
              dependencies.set_physical_target_offline(request.expected_target,request.confirmation,true)));
        }
        if (owned_gpt) {
          auto checked = owned_gpt->held_recovery->revalidate();
          if (checked) checked = owned_gpt_guard();
          if (checked) checked = snapshot_context.revalidate_snapshot_generation();
          if (checked) checked = snapshot_context.revalidate_asr_evidence(snapshot_context);
          if (!checked) {
            return clonecore::Status::failure(append_offline_failure(
                checked.error(), dependencies.set_physical_target_offline(
                    request.expected_target, request.confirmation, true)));
          }
          if (dependencies.prepare_gpt_boot_files || dependencies.synthetic_gpt_post_copy_trial) {
            checked = dependencies.set_physical_target_offline(
                request.expected_target, request.confirmation, false);
            if (!checked) {
              return clonecore::Status::failure(append_offline_failure(
                  checked.error(), dependencies.set_physical_target_offline(
                      request.expected_target, request.confirmation, true)));
            }
            using Bindings = clonecore::Result<OnlineDirectGptTargetVolumes>;
            const auto observe_target = [&]() -> clonecore::Result<diskmodel::DiskInfo> {
              using Disk = clonecore::Result<diskmodel::DiskInfo>;
              auto valid = snapshot_context.revalidate_snapshot_generation();
              if (valid) valid = snapshot_context.revalidate_asr_evidence(snapshot_context);
              if (valid) valid = owned_gpt_guard();
              if (!valid) return Disk::failure(valid.error());
              auto current = dependencies.reidentify_clone(request.expected_source, request.expected_target,
                                                          request.confirmation);
              if (!current) return Disk::failure(current.error());
              valid = validate_observation(current.value());
              if (!valid) return Disk::failure(valid.error());
              auto& disk = current.value().target;
              if (!planned_gpt || disk.disk_number != request.expected_target.disk_number ||
                  disk.offline != false || disk.read_only != false || disk.removable != false ||
                  disk.is_system_disk || !matches_online_direct_gpt_copy_plan(*planned_gpt, disk)) {
                return Disk::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
                    ERROR_DEVICE_REINITIALIZATION_NEEDED, L"GPT copied target plan",
                    L"コピー先の構成または状態が変わりました。 / Copied target layout or state changed."));
              }
              return Disk::success(std::move(disk));
            };
            const auto read_volumes = [&](bool wait_for_arrival) -> Bindings {
              for (unsigned attempt = 0;; ++attempt) {
                const auto before = observe_target();
                if (!before) return Bindings::failure(before.error());
                const auto volumes = bootrepair::enumerate_windows_boot_volumes_read_only();
                if (!volumes) return Bindings::failure(volumes.error());
                const auto after = observe_target();
                if (!after) return Bindings::failure(after.error());
                const auto& source_volumes = owned_gpt->values.request.volumes;
                auto bound = resolve_online_direct_gpt_target_volumes(*planned_gpt, after.value(),
                    layout.value().esp_partition->disk_offset, source_volumes[0].partition_offset,
                    source_volumes[1].partition_offset, volumes.value());
                if (bound || !wait_for_arrival || bound.error().native_code != ERROR_NOT_FOUND ||
                    attempt >= 120U) return bound;
                Sleep(250);
              }
            };
            const auto pinned = read_volumes(true);
            const bootrepair::CloneSourceSnapshotGuard publication_guard = [&] {
              if (clonecore::disk_operation_cancellation_requested(active_request.callbacks)) {
                return clonecore::Status::failure(direct_error(clonecore::ErrorCode::cancelled, ERROR_CANCELLED,
                    L"GPT boot publication", L"起動設定の確定を中止しました。 / Boot file publication cancelled."));
              }
              if (!pinned) return clonecore::Status::failure(pinned.error());
              const auto current = read_volumes(false);
              if (!current) return clonecore::Status::failure(current.error());
              const auto& initial = pinned.value();
              const auto& now = current.value();
              if (!equals_case_insensitive(initial.esp.volume_name, now.esp.volume_name) ||
                  !equals_case_insensitive(initial.windows.volume_name, now.windows.volume_name) ||
                  !equals_case_insensitive(initial.recovery.volume_name, now.recovery.volume_name)) {
                return clonecore::Status::failure(direct_error(clonecore::ErrorCode::identity_mismatch,
                    ERROR_DEVICE_REINITIALIZATION_NEEDED, L"GPT target volume binding",
                    L"コピー先のボリューム識別子が変わりました。 / A target volume identity changed."));
              }
              return clonecore::success_status();
            };
            checked = publication_guard();
            if(!checked){
              return clonecore::Status::failure(append_offline_failure(
                  checked.error(),dependencies.set_physical_target_offline(
                      request.expected_target,request.confirmation,true)));
            }
            if (dependencies.prepare_gpt_boot_files) {
              const auto disk = observe_target();
              checked = disk ? publish_prepared_gpt_boot_files(dependencies.prepare_gpt_boot_files,
                  snapshot_context, *owned_gpt, publication_guard, request.expected_target, disk.value(), pinned.value())
                  : clonecore::Status::failure(disk.error());
            } else {
              checked = dependencies.synthetic_gpt_post_copy_trial(
                  snapshot_context, *owned_gpt, publication_guard, request.expected_target, pinned.value());
            }
            if (checked) checked = publication_guard();
            const auto protected_offline = dependencies.set_physical_target_offline(
                request.expected_target, request.confirmation, true);
            if (!checked) {
              return clonecore::Status::failure(append_offline_failure(
                  checked.error(), protected_offline));
            }
            if (!protected_offline) return protected_offline;
            checked = owned_gpt->held_recovery->revalidate();
            if (checked) checked = owned_gpt_guard();
            if (checked) checked = snapshot_context.revalidate_snapshot_generation();
            if (checked) checked = snapshot_context.revalidate_asr_evidence(snapshot_context);
            if (!checked) return clonecore::Status::failure(checked.error());
            return clonecore::Status::failure(direct_error(
                clonecore::ErrorCode::unsupported_layout, ERROR_NOT_SUPPORTED,
                dependencies.prepare_gpt_boot_files ? L"GPT boot publication verified" : L"GPT synthetic product post-copy diagnostic",
                L"合成VMの同一VSS世代後処理を試験しました。通常製品の完了権限は発行しません。 / Same-set synthetic post-copy trial finished; no product completion authority was issued."));
          }
          const auto protected_offline = dependencies.set_physical_target_offline(
              request.expected_target, request.confirmation, true);
          if (!protected_offline) return protected_offline;
          return clonecore::Status::failure(direct_error(
              clonecore::ErrorCode::unsupported_layout, ERROR_NOT_SUPPORTED,
              L"GPT synthetic product copy proof",
              L"合成VMのコピーと読戻しを検証しました。BCD・WinRE公開前の対象をofflineで保持します。 / Synthetic copy and read-back verified; target remains offline before BCD and WinRE publication."));
        }
        if (boot_finalization_required) {
          const auto brought_online =
              dependencies.set_physical_target_offline(
                  request.expected_target,
                  request.confirmation,
                  false);
          if (!brought_online) {
            const auto protected_offline =
                dependencies.set_physical_target_offline(
                    request.expected_target,
                    request.confirmation,
                    true);
            return clonecore::Status::failure(append_offline_failure(
                brought_online.error(), protected_offline));
          }
          auto boot_finalized = dependencies.finalize_target_boot(
              request.expected_target, layout.value().partition_style, source_winre.value());
          const auto protected_offline =
              dependencies.set_physical_target_offline(
                  request.expected_target,
                  request.confirmation,
                  true);
          if (!boot_finalized) {
            return clonecore::Status::failure(append_offline_failure(
                boot_finalized.error(), protected_offline));
          }
          if (!protected_offline) {
            return protected_offline;
          }
          const auto source_checked=source_snapshot->revalidate();
          if(!source_checked)return source_checked;
          const auto& proof=boot_finalized.value();
          const auto& repaired=proof.boot_repair;
          const auto identity=clonecore::validate_stable_identity(request.expected_target,repaired.repaired.identity,
              L"Clone finalization report target");
          const bool recovery_verified=source_winre->enablement!=bootrepair::WinReEnablement::enabled ||
              (proof.winre_metadata && proof.winre_metadata->outcome==bootrepair::WinReMetadataOutcome::committed &&
               proof.winre_metadata->prepared_record_verified && proof.winre_metadata->replacement_pair_verified &&
               proof.winre_metadata->terminal_record_verified);
          if(!identity || !proof.temporary_mounts_released || !proof.final_target_reidentified ||
              !proof.partition_layout_unchanged || !repaired.bcdboot.microsoft_signature_verified ||
              repaired.bcdboot.exit_code!=0 || !repaired.bcdboot.fresh_store_verified || !repaired.boot_store_verified ||
              !repaired.efi_ownership_revalidated || !repaired.nvram_unchanged ||
              repaired.repaired.windows_partition.offset_bytes!=source_winre->windows_partition_offset ||
              repaired.repaired.disk.partition_style!=(layout.value().partition_style==OnlineDirectClonePartitionStyle::gpt?
                  diskmodel::PartitionStyle::gpt:diskmodel::PartitionStyle::mbr) || !recovery_verified)
            return clonecore::Status::failure(identity?direct_error(clonecore::ErrorCode::verification_failed,
                ERROR_INVALID_DATA,L"Clone finalization completion proof",
                L"起動情報・回復設定・後処理の完了を確認できません。 / Boot, recovery metadata or cleanup is not verified."):identity.error());
          finalized_boot=boot_finalized.take_value();
          boot_finalization_completed = true;
        } else {
          const auto protected_offline =
              dependencies.set_physical_target_offline(
                  request.expected_target,
                  request.confirmation,
                  true);
          if (!protected_offline) {
            return protected_offline;
          }
        }
        target_offline_verified = true;
        if (diff_area_monitor) {
          auto monitored = diff_area_monitor->completion_poll();
          if (monitored) {
            monitored = vssrequester::
                validate_completed_vss_diff_area_operation_evidence(
                    diff_area_monitor->evidence());
          }
          if (!monitored) {
            return monitored;
          }
        }
        engine_report = executed.take_value();
        return clonecore::success_status();
        } catch (...) {
          auto error = direct_error(
              clonecore::ErrorCode::internal_error,
              ERROR_UNHANDLED_EXCEPTION,
              L"オンライン直接クローン 実行例外",
              L"依存処理が例外を送出したため安全側に停止しました");
          if (!destructive_phase_started) {
            return clonecore::Status::failure(std::move(error));
          }
          const auto protected_offline =
              reprotect_target_offline_after_exception(
                  request, dependencies);
          return clonecore::Status::failure(append_offline_failure(
              std::move(error), protected_offline));
        }
      };

  const auto workflow_report = [&]()
      -> clonecore::Result<vssrequester::WorkflowReport> {
    if (used_vss_snapshot) {
      return dependencies.run_snapshot_workflow(
          workflow,
          request.async_wait,
          request.logger,
          copy_consistent_source);
    }
    const vssrequester::SnapshotCopyContext locked_context{
        .snapshot_set_id = L"LOCKED-VOLUME-CONSISTENCY",
    };
    const auto copied = copy_consistent_source(locked_context);
    if (!copied) {
      return clonecore::Result<vssrequester::WorkflowReport>::failure(
          copied.error());
    }
    return clonecore::Result<vssrequester::WorkflowReport>::success(
        vssrequester::WorkflowReport{
            .snapshot_set_id = locked_context.snapshot_set_id,
            .volume_count = layout.value().locked_partitions.size(),
            .snapshot_data_copied = true,
            .backup_completed = false,
            .snapshots_deleted = false,
        });
  }();

  if (!workflow_report) {
    if (!destructive_phase_started) {
      return clonecore::Result<OnlineDirectCloneReport>::failure(
          workflow_report.error());
    }
    const auto protected_offline =
        reprotect_target_offline_after_exception(
            request, dependencies);
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        append_offline_failure(
            workflow_report.error(), protected_offline));
  }
  if (!copy_callback_called || !engine_report.has_value() ||
      !target_offline_verified ||
      (boot_finalization_required && !boot_finalization_completed) ||
      !workflow_report.value().snapshot_data_copied ||
      (used_vss_snapshot && !workflow_report.value().backup_completed) ||
      (used_vss_snapshot && !workflow_report.value().snapshots_deleted)) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        direct_error(
            clonecore::ErrorCode::verification_failed,
            ERROR_INVALID_STATE,
            L"オンライン直接クローン 整合性完了状態",
            L"Clone Engine、VSS/Volume lock、Snapshot削除、またはoffline検証が完了していません"));
  }
  return clonecore::Result<OnlineDirectCloneReport>::success(
      OnlineDirectCloneReport{
          .partition_style = layout.value().partition_style,
          .copied_data_bytes = engine_report->copied_data_bytes,
          .copied_partition_count =
              engine_report->copied_partition_count,
          .recreated_partition_count =
              engine_report->recreated_partition_count,
          .verified_write_digest =
              engine_report->verified_write_digest,
          .read_back_verified = engine_report->read_back_verified,
          .partition_table_committed =
              engine_report->partition_table_committed,
          .snapshot_backup_completed =
              workflow_report.value().backup_completed,
          .snapshots_deleted =
              workflow_report.value().snapshots_deleted,
          .used_vss_snapshot = used_vss_snapshot,
          .locked_volume_count = static_cast<std::uint32_t>(
              layout.value().locked_partitions.size()),
          .source_consistency_verified = true,
          .target_left_offline = true,
          .boot_finalization_required = boot_finalization_required,
          .boot_finalization_completed = boot_finalization_completed,
          .source_winre_state = std::move(source_winre),
          .boot_finalization = std::move(finalized_boot),
      });
}

OnlineDirectCloneDependencies
make_online_direct_clone_windows_dependencies() {
  return OnlineDirectCloneDependencies{
          .reidentify_clone_selection =
              [](const clonecore::StableDiskIdentity& source,
                 const clonecore::StableDiskIdentity& target) {
                auto inventory =
                    diskmodel::make_windows_disk_inventory_provider();
                return diskmodel::reidentify_physical_clone_selection(
                    source, target, *inventory);
              },
          .reidentify_clone =
              [](const clonecore::StableDiskIdentity& source,
                 const clonecore::StableDiskIdentity& target,
                 const clonecore::TargetConfirmation& confirmation) {
                auto inventory =
                    diskmodel::make_windows_disk_inventory_provider();
                return diskmodel::reidentify_physical_clone(
                    source,
                    target,
                    confirmation,
                    *inventory);
              },
          .open_read_only_source =
              [](const clonecore::StableDiskIdentity& source) {
                return diskmodel::
                    open_verified_read_only_physical_disk_with_windows_apis(
                        source);
              },
          .query_gpt_bindings =
              [](const diskmodel::DiskInfo& disk,
                 const clonecore::GptDisk& gpt) {
                return diskmodel::query_windows_volume_bitmap_bindings(
                    disk, gpt, true);
              },
          .query_mbr_bindings =
              [](const diskmodel::DiskInfo& disk,
                 const clonecore::MbrDisk& mbr) {
                return diskmodel::query_windows_volume_bitmap_bindings(
                    disk, mbr, true);
              },
          .run_snapshot_workflow =
              [](const vssrequester::WorkflowRequest& workflow,
                 const vssrequester::AsyncWaitOptions& async_wait,
                 const clonecore::Logger* logger,
                 vssrequester::SnapshotCopyCallback callback) {
                vssrequester::WindowsVssBackend backend(
                    vssrequester::WindowsVssBackendOptions{
                        .async_wait = async_wait,
                        .copy_snapshot_data = std::move(callback),
                        .logger = logger,
                        .capture_system_esp = workflow.capture_system_esp,
                    });
                return vssrequester::execute_backup_workflow(
                    workflow, backend);
              },
          .open_snapshot_reader =
              [](const vssrequester::SnapshotVolumeOpenRequest& open) {
                return vssrequester::
                    open_snapshot_volume_reader_with_windows_apis(open);
              },
          .open_locked_volume =
              open_locked_file_system_volume_with_windows_apis,
          .make_snapshot_bitmap_provider =
              [](std::vector<clonecore::SnapshotVolumeBitmapBinding>
                     bindings) {
                std::unique_ptr<clonecore::INtfsUsedRangeProvider> provider =
                    std::make_unique<
                        clonecore::WindowsSnapshotVolumeBitmapProvider>(
                        std::move(bindings));
                return clonecore::Result<std::unique_ptr<
                    clonecore::INtfsUsedRangeProvider>>::success(
                    std::move(provider));
              },
          .set_clone_target_offline =
              [](const clonecore::StableDiskIdentity& source,
                 const clonecore::StableDiskIdentity& target,
                 const clonecore::TargetConfirmation& confirmation,
                 const bool offline) {
                return diskmodel::
                    set_verified_target_offline_with_windows_apis(
                        source, target, confirmation, offline);
              },
          .set_physical_target_offline =
              [](const clonecore::StableDiskIdentity& target,
                 const clonecore::TargetConfirmation& confirmation,
                 const bool offline) {
                return diskmodel::
                    set_verified_physical_target_offline_with_windows_apis(
                        target, confirmation, offline);
              },
          .open_offline_target =
              [](const clonecore::StableDiskIdentity& target,
                 const clonecore::TargetConfirmation& confirmation) {
                return diskmodel::
                    open_verified_physical_target_with_windows_apis(
                        target, confirmation);
              },
          .collect_mbr_signatures =
              collect_connected_mbr_signatures_with_windows_apis,
          .execute_clone_engine = execute_clone_engine_with_native_core,
          .inspect_source_winre = bootrepair::inspect_clone_source_winre_with_windows_apis,
          .open_source_winre_snapshot = bootrepair::open_clone_source_registered_winre_snapshot,
          .finalize_target_boot =
              [](const clonecore::StableDiskIdentity& target,
                  const OnlineDirectClonePartitionStyle style,
                  const bootrepair::CloneSourceWinReState& source_winre) {
                auto inventory =
                    diskmodel::make_windows_disk_inventory_provider();
                auto finalizer = bootrepair::
                    make_windows_clone_boot_finalization_service(*inventory);
                const auto finalized = finalizer->execute(
                    bootrepair::CloneBootFinalizationRequest{
                        .expected_target = target,
                        .expected_style =
                            style == OnlineDirectClonePartitionStyle::gpt
                            ? diskmodel::PartitionStyle::gpt
                            : diskmodel::PartitionStyle::mbr,
                        .expected_windows_partition_offset = source_winre.windows_partition_offset,
                        .source_winre = source_winre,
                    });
                return finalized;
              },
      };
}

clonecore::Result<OnlineDirectCloneReport>
execute_online_direct_clone_with_windows_apis(
    const OnlineDirectCloneRequest& request) {
  auto source_token =
      vssrequester::encode_vss_diff_area_source_epoch_token(
          std::span<const std::byte>(request.expected_source_layout_hash));
  if (!source_token || !request.diff_area_review_callback) {
    return clonecore::Result<OnlineDirectCloneReport>::failure(
        source_token
            ? direct_error(
                  clonecore::ErrorCode::invalid_argument,
                  ERROR_INVALID_PARAMETER,
                  L"オンライン直接クローン VSS差分領域監視",
                  L"source epochまたは利用者review callbackがありません")
            : source_token.error());
  }
  const std::wstring expected_source_token = source_token.take_value();
  auto dependencies = make_online_direct_clone_windows_dependencies();
  dependencies.make_diff_area_monitor =
      [request, expected_source_token](
          const vssrequester::SnapshotCopyContext& context) {
        return vssrequester::make_windows_vss_diff_area_operation_monitor(
            context,
            vssrequester::WindowsVssDiffAreaOperationMonitorOptions{
                .expected_source_identity_token = expected_source_token,
                .probe_source_identity =
                    [request, expected_source_token](
                        const vssrequester::VssDiffAreaSnapshotBinding&) {
                      auto inventory =
                          diskmodel::make_windows_disk_inventory_provider();
                      auto observed =
                          diskmodel::reidentify_physical_clone(
                              request.expected_source,
                              request.expected_target,
                              request.confirmation,
                              *inventory);
                      if (!observed) {
                        return clonecore::Result<std::wstring>::failure(
                            observed.error());
                      }
                      auto status = clonecore::validate_clone_identities(
                          request.expected_source,
                          observed.value().source_identity,
                          request.expected_target,
                          observed.value().target_identity,
                          request.confirmation);
                      if (status) {
                        status = validate_reviewed_layouts(
                            request,
                            observed.value(),
                            L"VSS差分領域source epoch再識別");
                      }
                      return status
                          ? clonecore::Result<std::wstring>::success(
                                expected_source_token)
                          : clonecore::Result<std::wstring>::failure(
                                status.error());
                    },
                .review_callback = request.diff_area_review_callback,
                .logger = request.logger,
            });
      };
  return execute_online_direct_clone(request, dependencies);
}

}  // namespace ytec::windowsapp
