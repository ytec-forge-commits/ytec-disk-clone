#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include <objbase.h>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
bootrepair::BcdDeviceGuid guid_bytes(const std::wstring& text) {
  GUID guid{};
  check(SUCCEEDED(CLSIDFromString(text.c_str(), &guid)), "Fixture GUID must parse");
  bootrepair::BcdDeviceGuid bytes{};
  std::memcpy(bytes.data(), &guid, bytes.size());
  return bytes;
}
bootrepair::CloneSourceWinReSnapshotRequest recovery_request() {
  diskmodel::DiskInfo disk{.disk_number=3,.device_instance_id=L"SYNTHETIC\\SOURCE",
      .model=L"Synthetic source",.size_bytes=256ULL*1024*1024,
      .logical_sector_size=512,.physical_sector_size=4096,.bus_type=L"SATA",
      .serial_suffix="11223344",.partition_style=diskmodel::PartitionStyle::mbr,
      .disk_identifier=L"0x12345678",.offline=false,.read_only=false,.removable=false,
      .is_system_disk=true,.partitions={
          {.number=1,.offset_bytes=1048576,.size_bytes=32ULL*1024*1024,
              .style=diskmodel::PartitionStyle::mbr,.type=L"0x07",.bootable=true},
          {.number=2,.offset_bytes=34603008,.size_bytes=128ULL*1024*1024,
              .style=diskmodel::PartitionStyle::mbr,.type=L"0x07"},
          {.number=3,.offset_bytes=168820736,.size_bytes=32ULL*1024*1024,
              .style=diskmodel::PartitionStyle::mbr,.type=L"0x27"}}};
  bootrepair::CloneSourceWinReSnapshotRequest r{
      .source={.source=diskmodel::make_stable_disk_identity(disk,true).value(),
          .enablement=bootrepair::WinReEnablement::enabled,.windows_partition_offset=34603008,
          .registered_partition_offset=168820736,
          .registered_path_kind=bootrepair::WinReRegisteredPathKind::recovery_windows_re},
      .reviewed_source=disk,.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}"};
  r.volumes={bootrepair::CloneWinReSnapshotVolume{
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000002}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8",
      L"{00000000-0000-0000-0000-000000000008}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1008,34603008,134217728},bootrepair::CloneWinReSnapshotVolume{
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000003}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy9",
      L"{00000000-0000-0000-0000-000000000009}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1009,168820736,33554432}};
  return r;
}
bootrepair::CloneWinReSnapshotVolume system_volume() {
  return {L"\\\\?\\Volume{00000000-0000-0000-0000-000000000001}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7",
      L"{00000000-0000-0000-0000-000000000007}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1007,1048576,33554432};
}
bootrepair::CloneSourceWinReSnapshotRequest gpt_recovery_request() {
  auto r = recovery_request();
  r.reviewed_source.partition_style = diskmodel::PartitionStyle::gpt;
  r.reviewed_source.disk_identifier =
      L"{11223344-5566-7788-99aa-bbccddeeff00}";
  auto& parts = r.reviewed_source.partitions;
  for (auto& part : parts) {
    part.style = diskmodel::PartitionStyle::gpt;
    part.bootable = false;
  }
  parts[0].type = L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}";
  parts[0].identifier = L"{00000000-0000-0000-0000-000000000001}";
  parts[1].type = L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}";
  parts[1].identifier = L"{00000000-0000-0000-0000-000000000002}";
  parts[2].type = L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}";
  parts[2].identifier = L"{00000000-0000-0000-0000-000000000003}";
  r.source.source =
      diskmodel::make_stable_disk_identity(r.reviewed_source, true).value();
  return r;
}
void binds_gpt_windows_and_recovery_to_one_snapshot_set() {
  const auto r = gpt_recovery_request();
  const auto plan = bootrepair::build_clone_source_gpt_snapshot_plan(r);
  check(plan.has_value(), "Coherent GPT volumes should produce a plan");
  check(plan.value().disk_guid == r.reviewed_source.disk_identifier &&
            plan.value().esp_partition_guid ==
                r.reviewed_source.partitions[0].identifier &&
            plan.value().windows_partition_guid ==
                r.reviewed_source.partitions[1].identifier &&
            plan.value().recovery_partition_guid ==
                r.reviewed_source.partitions[2].identifier,
        "GPT plan must carry independent disk and exact role GUIDs");
  check(plan.value().recovery.paths[0] ==
            r.volumes[0].snapshot_device_path +
                L"\\Windows\\System32\\Recovery\\ReAgent.xml" &&
            plan.value().recovery.paths[1] ==
                r.volumes[1].snapshot_device_path +
                    L"\\Recovery\\WindowsRE\\Winre.wim",
        "Recovery files must use only the two reviewed VSS mappings");
  const auto& registration = plan.value().registration;
  const auto& disk_guid = std::get<bootrepair::BcdGptPartitionReference>(
      registration.windows_partition).disk_guid;
  check(disk_guid[0] == std::byte{0x44} &&
            disk_guid[1] == std::byte{0x33} &&
            disk_guid[2] == std::byte{0x22} &&
            disk_guid[3] == std::byte{0x11} &&
            disk_guid[4] == std::byte{0x66} &&
            disk_guid[5] == std::byte{0x55} &&
            disk_guid[6] == std::byte{0x88} &&
            disk_guid[7] == std::byte{0x77},
        "GPT registration GUID must use the BCD on-disk byte order");
  check(registration.windows_partition == bootrepair::BcdPartitionReference{
            bootrepair::BcdGptPartitionReference{
                guid_bytes(r.reviewed_source.disk_identifier),
                guid_bytes(r.reviewed_source.partitions[1].identifier)}} &&
            registration.recovery_partition == bootrepair::BcdPartitionReference{
            bootrepair::BcdGptPartitionReference{
                guid_bytes(r.reviewed_source.disk_identifier),
                guid_bytes(r.reviewed_source.partitions[2].identifier)}} &&
            registration.recovery_partition_offset ==
                r.reviewed_source.partitions[2].offset_bytes &&
            registration.firmware == bootrepair::BcdBootFirmware::uefi &&
            registration.recovery_directory == L"\\Recovery\\WindowsRE",
        "Registration must bind independent GPT disk and partition GUIDs, offset and UEFI path");
}
void permits_a_distinct_non_role_gpt_partition() {
  auto r = gpt_recovery_request();
  auto extra = r.reviewed_source.partitions[2];
  extra.number = 4;
  extra.offset_bytes = 209715200;
  extra.size_bytes = 16ULL * 1024 * 1024;
  extra.type = L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}";
  extra.identifier = L"{00000000-0000-0000-0000-000000000004}";
  r.reviewed_source.partitions.push_back(extra);
  r.source.source =
      diskmodel::make_stable_disk_identity(r.reviewed_source, true).value();
  check(bootrepair::build_clone_source_gpt_snapshot_plan(r).has_value(),
        "A distinct non-role GPT partition must not invalidate the role plan");
}
void binds_gpt_windows_recovery_fallback_to_one_partition() {
  auto r = gpt_recovery_request();
  r.source.registered_partition_offset = r.source.windows_partition_offset;
  r.source.registered_path_kind =
      bootrepair::WinReRegisteredPathKind::windows_system32_recovery;
  r.volumes[1] = r.volumes[0];
  const auto plan = bootrepair::build_clone_source_gpt_snapshot_plan(r);
  check(plan.has_value() &&
            plan.value().registration.windows_partition ==
                plan.value().registration.recovery_partition &&
            plan.value().registration.recovery_directory ==
                L"\\Windows\\System32\\Recovery" &&
            plan.value().recovery.paths[1] ==
                r.volumes[0].snapshot_device_path +
                    L"\\Windows\\System32\\Recovery\\Winre.wim",
        "Windows recovery fallback must use its exact GPT partition and same VSS mapping");
}
void rejects_gpt_role_and_mapping_drift() {
  for (unsigned mode = 0; mode < 13; ++mode) {
    auto r = gpt_recovery_request();
    if (mode == 0) r.reviewed_source.partitions[0].type = L"foreign";
    if (mode == 1) r.reviewed_source.partitions[1].type = L"foreign";
    if (mode == 2) r.reviewed_source.partitions[2].type = L"foreign";
    if (mode == 3) r.reviewed_source.partitions[0].identifier =
        L"{00000000-0000-0000-0000-000000000000}";
    if (mode == 4) r.reviewed_source.partitions[2].identifier =
        r.reviewed_source.partitions[1].identifier;
    if (mode == 5) r.reviewed_source.partitions[0].offset_bytes =
        r.reviewed_source.partitions[1].offset_bytes;
    if (mode == 6) r.volumes[0].snapshot_id = r.volumes[1].snapshot_id;
    if (mode == 7) r.reviewed_source.partitions[1].size_bytes -= 512;
    if (mode == 8) r.reviewed_source.partitions[2].offset_bytes += 512;
    if (mode >= 9) {
      auto extra = r.reviewed_source.partitions[2];
      extra.number = 4;
      extra.offset_bytes = 209715200;
      extra.size_bytes = 16ULL * 1024 * 1024;
      extra.type = L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}";
      extra.identifier = L"{00000000-0000-0000-0000-000000000004}";
      if (mode == 9) extra.identifier = r.reviewed_source.partitions[0].identifier;
      if (mode == 10) extra.offset_bytes = r.reviewed_source.partitions[0].offset_bytes + 512;
      if (mode == 11) extra.number = r.reviewed_source.partitions[1].number;
      if (mode == 12) extra.identifier = L"{00000000-0000-0000-0000-000000000000}";
      r.reviewed_source.partitions.push_back(extra);
      r.source.source =
          diskmodel::make_stable_disk_identity(r.reviewed_source, true).value();
    }
    check(!bootrepair::build_clone_source_gpt_snapshot_plan(r),
          "GPT role, GUID, range and VSS mapping drift must refuse");
  }
}
void binds_unique_system_snapshot_to_fixed_bcd_and_full_references() {
  const auto plan=bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(recovery_request(),system_volume());
  check(plan.has_value(),"Unique Active system snapshot must produce a BCD capture plan");
  check(plan.value().bcd_path==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7\\Boot\\BCD",
      "BCD path must use the reviewed system snapshot, not Windows, recovery, or a live root");
  check(plan.value().registration.windows_partition==bootrepair::BcdPartitionReference{
          bootrepair::BcdMbrPartitionReference{0x12345678U,34603008ULL}} &&
      plan.value().registration.recovery_partition==bootrepair::BcdPartitionReference{
          bootrepair::BcdMbrPartitionReference{0x12345678U,168820736ULL}} &&
      plan.value().registration.recovery_partition_offset==168820736ULL &&
      plan.value().registration.firmware==bootrepair::BcdBootFirmware::bios &&
      plan.value().registration.recovery_directory==L"\\Recovery\\WindowsRE",
      "All logical references must be derived from the reviewed source layout");
}
void permits_exact_windows_alias_and_windows_recovery_fallback() {
  auto r=recovery_request();
  r.reviewed_source.partitions[0].bootable=false;
  r.reviewed_source.partitions[1].bootable=true;
  auto plan=bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(r,r.volumes[0]);
  check(plan && plan.value().bcd_path==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8\\Boot\\BCD",
      "An Active Windows partition may own BCD only through its exact same snapshot mapping");
  r=recovery_request();
  r.source.registered_partition_offset=r.source.windows_partition_offset;
  r.source.registered_path_kind=bootrepair::WinReRegisteredPathKind::windows_system32_recovery;
  r.volumes[1]=r.volumes[0];
  plan=bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(r,system_volume());
  check(plan && plan.value().registration.recovery_directory==L"\\Windows\\System32\\Recovery" &&
      plan.value().registration.windows_partition==plan.value().registration.recovery_partition,
      "Fallback recovery must preserve the exact Windows snapshot and directory");
}
void rejects_wrong_role_foreign_mapping_and_invalid_generation() {
  for(unsigned mode=0;mode<23U;++mode) {
    auto r=recovery_request(); auto system=system_volume();
    if(mode==0)r.reviewed_source.partitions[0].bootable=false;
    if(mode==1)r.reviewed_source.partitions[1].bootable=true;
    if(mode==2)r.reviewed_source.partitions[0].type=L"0x0c";
    if(mode==3)system.partition_offset+=512;
    if(mode==4)system.length+=512;
    if(mode==5)system.original_volume_name=L"C:\\";
    if(mode==6)system.snapshot_device_path=L"C:\\";
    if(mode==7)system.snapshot_device_path+=L"\\Boot";
    if(mode==8)system.snapshot_id=L"{00000000-0000-0000-0000-000000000000}";
    if(mode==9)system.provider_id=L"invalid";
    if(mode==10)system.creation_timestamp=0;
    if(mode==11)system.creation_timestamp=-1;
    if(mode==12)system.original_volume_name=r.volumes[0].original_volume_name;
    if(mode==13)system.snapshot_device_path=r.volumes[0].snapshot_device_path;
    if(mode==14)system.snapshot_id=r.volumes[0].snapshot_id;
    if(mode==15)system.original_volume_name=r.volumes[1].original_volume_name;
    if(mode==16)system.snapshot_device_path=r.volumes[1].snapshot_device_path;
    if(mode==17)system.snapshot_id=r.volumes[1].snapshot_id;
    if(mode==18)r.source.enablement=bootrepair::WinReEnablement::disabled;
    if(mode==19)r.source.source.serial_suffix="foreign";
    if(mode==20)r.snapshot_set_id=L"invalid";
    if(mode==21)r.reviewed_source.disk_identifier=L"0x00000000";
    if(mode==22)r.reviewed_source.partitions[0].style=diskmodel::PartitionStyle::gpt;
    check(!bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(r,system),
        "Unknown/ambiguous role, source drift or foreign snapshot mapping must fail before file I/O");
  }
}
void rejects_same_extent_with_different_snapshot_provenance() {
  for(unsigned mode=0;mode<5U;++mode) {
    auto r=recovery_request();
    r.reviewed_source.partitions[0].bootable=false;
    r.reviewed_source.partitions[1].bootable=true;
    auto system=r.volumes[0];
    const auto other=system_volume();
    if(mode==0)system.original_volume_name=other.original_volume_name;
    if(mode==1)system.snapshot_device_path=other.snapshot_device_path;
    if(mode==2)system.snapshot_id=other.snapshot_id;
    if(mode==3)system.provider_id=L"{cccccccc-cccc-cccc-cccc-cccccccccccc}";
    if(mode==4)++system.creation_timestamp;
    check(!bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(r,system),
        "Same physical extent cannot be associated with a different snapshot generation or provider");
  }
}
void rejects_gpt_esp_instead_of_using_a_live_bcd_fallback() {
  auto r=recovery_request();
  r.reviewed_source.partition_style=diskmodel::PartitionStyle::gpt;
  r.reviewed_source.disk_identifier=L"{11223344-5566-7788-99aa-bbccddeeff00}";
  for(auto& p:r.reviewed_source.partitions)p.style=diskmodel::PartitionStyle::gpt;
  r.source.source=diskmodel::make_stable_disk_identity(r.reviewed_source,true).value();
  check(!bootrepair::build_clone_source_ntfs_bcd_snapshot_plan(r,system_volume()),
      "FAT32 ESP requires a separate ASR-aware acquisition path, not a fictitious NTFS snapshot");
}
void native_capture_requires_the_owner_before_any_file_read() {
  unsigned calls{};
  const auto result=bootrepair::open_clone_source_registered_winre_snapshot(
      recovery_request(),system_volume(),[&] {
        ++calls;return clonecore::Status::failure({.code=clonecore::ErrorCode::cancelled,
            .native_code=ERROR_CANCELLED,.operation=L"synthetic owner refusal"});
      });
  check(!result && calls==1U && result.error().operation==L"synthetic owner refusal" &&
      result.error().native_code==ERROR_CANCELLED,
      "A valid native capture must propagate ownership refusal before acquiring snapshot files");
}
void invalid_native_mapping_never_enters_the_owner_or_file_system() {
  for(unsigned mode=0;mode<7U;++mode) {
    auto r=recovery_request();auto system=system_volume();unsigned calls{};
    if(mode==0)system.snapshot_device_path=L"C:\\";
    if(mode==1)system.partition_offset+=512;
    if(mode==2)system.snapshot_id=r.volumes[0].snapshot_id;
    if(mode==3)r.source.enablement=bootrepair::WinReEnablement::disabled;
    if(mode==4)r.source.source.serial_suffix="foreign";
    if(mode==5)r.reviewed_source.partitions[1].bootable=true;
    if(mode==6)r.snapshot_set_id=L"invalid";
    const auto result=bootrepair::open_clone_source_registered_winre_snapshot(r,system,[&] {
      ++calls;return clonecore::success_status();
    });
    check(!result && calls==0U,"Invalid mapping must fail before ownership or native acquisition");
  }
  check(!bootrepair::open_clone_source_registered_winre_snapshot(recovery_request(),system_volume(),{}),
      "A missing owner guard cannot acquire files");
}
void owner_exception_cannot_escape_or_authorize_native_capture() {
  unsigned calls{};
  const auto result=bootrepair::open_clone_source_registered_winre_snapshot(
      recovery_request(),system_volume(),[&]() -> clonecore::Status {
        ++calls;throw std::runtime_error("synthetic owner exception");
      });
  check(!result && calls==1U,"Owner exception must terminate capture without native reads");
}
}
int main() {
  try {
    binds_unique_system_snapshot_to_fixed_bcd_and_full_references();
    permits_exact_windows_alias_and_windows_recovery_fallback();
    rejects_wrong_role_foreign_mapping_and_invalid_generation();
    rejects_same_extent_with_different_snapshot_provenance();
    rejects_gpt_esp_instead_of_using_a_live_bcd_fallback();
    binds_gpt_windows_and_recovery_to_one_snapshot_set();
    permits_a_distinct_non_role_gpt_partition();
    binds_gpt_windows_recovery_fallback_to_one_partition();
    rejects_gpt_role_and_mapping_drift();
    native_capture_requires_the_owner_before_any_file_read();
    invalid_native_mapping_never_enters_the_owner_or_file_system();
    owner_exception_cannot_escape_or_authorize_native_capture();
    std::cout<<"Source NTFS BCD snapshot plan: PASS\n"; return 0;
  } catch (const std::exception& e) {
    std::cerr<<"Source NTFS BCD snapshot plan: FAIL: "<<e.what()<<'\n'; return 1;
  }
}
