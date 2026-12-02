#include "esp_source_topology.h"
#include "esp_ntfs_roles.h"
#include <array>
#include <cstdlib>
#include <iostream>

using namespace ytec::vssrequester::detail;
namespace {
constexpr GUID make_id(unsigned long value) { return {value, 0, 0, {}}; }
constexpr GUID basic_data{0xebd0a0a2, 0xb9e5, 0x4433, {0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7}};
void require(bool condition, const char* why) {
  if (!condition) {
    std::cerr << "FAIL " << why << '\n';
    std::exit(1);
  }
}
struct Observation {
  DWORD disk = 3;
  GUID disk_id = make_id(5);
  std::uint64_t length = 2U << 20;
  DWORD sector = 512;
  EspVolume esp{3, {make_id(11), efi_partition_type, 1, 4096, 65536, 0}};
  std::array<EspVolume, 2> source{{
      {3, {make_id(12), basic_data, 2, 131072, 524288, 0}},
      {3, {make_id(13), basic_data, 3, 1048576, 262144, 0}}}};
  std::array<EspPartition, 3> layout{esp.partition, source[0].partition, source[1].partition};
  bool matches() const {
    return matches_esp_source(esp, source, disk, disk_id, length, sector, layout);
  }
  EspDiskIdentity identity() const { return {disk, disk_id, length, sector}; }
};

void test_ntfs_roles() {
  constexpr std::wstring_view windows_path = LR"(\\?\Volume{00000001-aaaa-bbbb-cccc-000000000001}\)";
  constexpr std::wstring_view recovery_path = LR"(\\?\Volume{00000002-aaaa-bbbb-cccc-000000000002}\)";
  const auto source = Observation{};
  std::array<ytec::vssrequester::SnapshotMapping, 2> mappings{{
      {.original_volume_guid_path = std::wstring(recovery_path)},
      {.original_volume_guid_path = std::wstring(windows_path)},
  }};
  require(esp_ntfs_windows_role(mappings, source.source, source.disk, windows_path) == 1,
      "running Windows path must choose the same-index mapping independent of ordering");
  require(!esp_ntfs_windows_role(mappings, source.source, source.disk, L"C:\\") &&
      !esp_ntfs_windows_role(mappings, source.source, source.disk + 1, windows_path) &&
      !esp_ntfs_windows_role(std::span(mappings).first(1), source.source, source.disk, windows_path),
      "missing, foreign and unpaired mapping evidence must fail");
  mappings[0].original_volume_guid_path = windows_path;
  require(!esp_ntfs_windows_role(mappings, source.source, source.disk, windows_path),
      "duplicate mappings for the Windows role must fail");
  auto location = EspNtfsLocation{source.disk_id, 0, source.source[0].partition.offset,
      LR"(\recovery\windowsre)"};
  auto recovery = esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location);
  require(recovery && recovery->index == 0 && recovery->directory == winre_recovery_directory,
      "dedicated recovery is selected by full correlated GPT evidence and a fixed directory");
  location.directory = winre_system_directory;
  require(!esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location),
      "the System32 recovery path is valid only on the running Windows mapping");
  location.offset = source.source[1].partition.offset;
  recovery = esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location);
  require(recovery && recovery->index == 1 && recovery->directory == winre_system_directory,
      "one mapping can own both Windows and recovery roles");
  location.directory = LR"(\Windows\System32\Recovery\..\test)";
  require(!esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location),
      "XML cannot supply a path");
  location.directory = winre_recovery_directory;
  location.offset += 512;
  require(!esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location),
      "suffix within a valid extent cannot acquire the recovery role");
  location.offset = source.source[1].partition.offset;
  require(!esp_ntfs_recovery_role(source.source, source.disk, make_id(999), 1, location),
      "recovery cannot bind a different GPT disk ID");
  location.mbr_signature = 1;
  require(!esp_ntfs_recovery_role(source.source, source.disk, source.disk_id, 1, location),
      "GPT may not carry an MBR signature");
  location.mbr_signature = 0;
  auto duplicated = source.source;
  duplicated[0].partition.offset = location.offset;
  require(!esp_ntfs_recovery_role(duplicated, source.disk, source.disk_id, 1, location),
      "ambiguous recovery offset cannot choose the first matching partition");
}
}
int main() {
  require(Observation{}.matches(), "same GPT disk, exact ranges and GUIDs must bind");
  auto value = Observation{};
  value.esp.disk_number = 4;
  require(!value.matches(), "cross-disk EFI alias must be rejected");
  value = Observation{}; value.source[1].disk_number = 7;
  require(!value.matches(), "a foreign snapshot source must be rejected");
  value = Observation{}; value.esp.partition.id = make_id(31);
  require(!value.matches(), "same-range alias with a different partition GUID must be rejected");
  value = Observation{}; value.esp.partition.length -= 512;
  require(!value.matches(), "same-GUID alias with a different extent must be rejected");
  value = Observation{}; value.layout[1].type = efi_partition_type;
  require(!value.matches(), "the physical GPT must have a unique ESP");
  value = Observation{}; value.layout[2] = value.layout[1];
  require(!value.matches(), "duplicate GPT entries must be rejected");
  value = Observation{}; value.source[1] = value.source[0];
  require(!value.matches(), "duplicate snapshot source observations must be rejected");
  value = Observation{}; value.source[0].partition.offset = 4096; value.layout[1] = value.source[0].partition;
  require(!value.matches(), "overlapping partitions must be rejected");
  value = Observation{}; value.disk_id = GUID{};
  require(!value.matches(), "a disk without a GPT identity must be rejected");
  value = Observation{}; value.source[1].partition.length = UINT64_MAX; value.layout[2] = value.source[1].partition;
  require(!value.matches(), "overflow or overrun must be rejected");
  value = Observation{}; value.sector = 0;
  require(!value.matches(), "invalid sector geometry must be rejected");
  const auto expected = Observation{};
  value = expected;
  require(matches_bound_esp_disk(expected.identity(), expected.layout, value.identity(), value.layout),
      "same disk handle metadata must match the previously bound disk");
  value.disk_id = make_id(6);
  require(!matches_bound_esp_disk(expected.identity(), expected.layout, value.identity(), value.layout),
      "same disk number with a different GPT disk ID must be rejected");
  value = expected; value.length += 512;
  require(!matches_bound_esp_disk(expected.identity(), expected.layout, value.identity(), value.layout),
      "changed disk length must be rejected");
  value = expected; value.sector = 4096;
  require(!matches_bound_esp_disk(expected.identity(), expected.layout, value.identity(), value.layout),
      "changed logical sector size must be rejected");
  value = expected; value.layout[2].attributes = 1;
  require(!matches_bound_esp_disk(expected.identity(), expected.layout, value.identity(), value.layout),
      "changed non-ESP partition attributes must be rejected");
  require(!matches_bound_esp_disk(expected.identity(), expected.layout, expected.identity(),
      std::span(expected.layout).first(2)), "a missing non-ESP entry must be rejected");
  test_ntfs_roles();
  std::cout << "PASS ESP and NTFS source topology cases\n";
}
