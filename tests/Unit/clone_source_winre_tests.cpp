#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/clone_source_winre_snapshot.h"
#include <Windows.h>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;
void check(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
diskmodel::DiskInfo source() {
  return {.disk_number=3,.device_instance_id=L"SYNTHETIC\\SOURCE",.model=L"Synthetic source",
      .size_bytes=128ULL*1024*1024,.logical_sector_size=512,.physical_sector_size=4096,
      .bus_type=L"SATA",.serial_suffix="11223344",.partition_style=diskmodel::PartitionStyle::mbr,
      .disk_identifier=L"0x12345678",.offline=false,.read_only=false,.removable=false,
      .is_system_disk=true,.partitions={
          {.number=1,.offset_bytes=1048576,.size_bytes=64ULL*1024*1024,
              .style=diskmodel::PartitionStyle::mbr,.type=L"0x07",.identifier=L"0x00000001",.bootable=true},
          {.number=2,.offset_bytes=65ULL*1024*1024,.size_bytes=32ULL*1024*1024,
              .style=diskmodel::PartitionStyle::mbr,.type=L"0x27",.identifier=L"0x00000002"}}};
}
struct Inventory final:diskmodel::IDiskInventoryProvider {
  diskmodel::DiskInfo disk=source(); int calls{}; bool drift{}; bool identity_drift{}; bool system_flag_drift{};
  clonecore::Result<diskmodel::InventoryReport> enumerate() override {
    ++calls; auto observed=disk;
    if(calls>1 && drift) observed.partitions[0].size_bytes+=512;
    if(calls>1 && identity_drift) observed.serial_suffix="99887766";
    if(calls>1 && system_flag_drift) observed.is_system_disk=false;
    return clonecore::Result<diskmodel::InventoryReport>::success({.disks={observed}});
  }
};
struct Probe final:bootrepair::IRunningWindowsWinReProbe {
  bootrepair::BootVolumeObservation volume{
      .volume_name=L"\\\\?\\Volume{00000000-0000-0000-0000-000000000001}\\",
      .location={.disk_number=3,.starting_offset=1048576,.extent_length=64ULL*1024*1024,.file_system=L"NTFS"}};
  bootrepair::RunningWinReStatus status{.enablement=bootrepair::WinReEnablement::enabled,
      .registered_location=bootrepair::WinReRegisteredLocation{.disk_number=3,.partition_number=2}};
  int observations{}; int status_calls{}; bool drift{}; bool fail_status{};
  clonecore::Result<bootrepair::BootVolumeObservation> observe_running_windows_volume_read_only() override {
    ++observations; auto observed=volume;
    if(drift && observations>1) observed.volume_name=L"\\\\?\\Volume{00000000-0000-0000-0000-000000000002}\\";
    return clonecore::Result<bootrepair::BootVolumeObservation>::success(std::move(observed));
  }
  clonecore::Result<bootrepair::RunningWinReStatus> inspect_running_status_read_only() override {
    ++status_calls;
    if(fail_status) return clonecore::Result<bootrepair::RunningWinReStatus>::failure(
        {.code=clonecore::ErrorCode::query_failed,.native_code=ERROR_ACCESS_DENIED});
    return clonecore::Result<bootrepair::RunningWinReStatus>::success(status);
  }
};
bootrepair::CloneSourceWinReSnapshotRequest snapshot_request() {
  auto disk=source();
  bootrepair::CloneSourceWinReSnapshotRequest r{
      .source={.source=diskmodel::make_stable_disk_identity(disk,true).value(),
          .enablement=bootrepair::WinReEnablement::enabled,.windows_partition_offset=1048576,
          .registered_partition_offset=68157440,
          .registered_path_kind=bootrepair::WinReRegisteredPathKind::recovery_windows_re},
      .reviewed_source=disk,.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}"};
  r.volumes={bootrepair::CloneWinReSnapshotVolume{
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000001}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7",
      L"{00000000-0000-0000-0000-000000000007}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1007,1048576,67108864},bootrepair::CloneWinReSnapshotVolume{
      L"\\\\?\\Volume{00000000-0000-0000-0000-000000000002}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8",
      L"{00000000-0000-0000-0000-000000000008}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1008,68157440,33554432}};
  return r;
}
void test_snapshot_plan_binds_fixed_paths_and_source_location() {
  const auto r=snapshot_request();
  const auto plan=bootrepair::build_clone_source_winre_snapshot_plan(r);
  check(plan.has_value(),"valid source snapshot placement must be derived");
  check(plan.value().paths[0]==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7\\Windows\\System32\\Recovery\\ReAgent.xml" &&
      plan.value().paths[1]==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8\\Recovery\\WindowsRE\\Winre.wim" &&
      plan.value().paths[2]==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8\\Recovery\\WindowsRE\\boot.sdi" &&
      plan.value().expected_location.mbr_signature==0x12345678U &&
      plan.value().expected_location.partition_offset==68157440 &&
      plan.value().expected_location.location_path==L"\\Recovery\\WindowsRE" &&
      plan.value().expected_location.location_guid==L"{00000000-0000-0000-0000-000000000000}",
      "snapshot paths and literal XML location must bind the independently reviewed source");
}
void test_snapshot_plan_gpt_high_offset_and_windows_fallback() {
  auto r=snapshot_request();
  r.reviewed_source.size_bytes=16ULL*1024U*1024U*1024U;
  r.reviewed_source.partition_style=diskmodel::PartitionStyle::gpt;
  r.reviewed_source.disk_identifier=L"{11223344-5566-7788-99AA-BBCCDDEEFF00}";
  for(auto& p:r.reviewed_source.partitions)p.style=diskmodel::PartitionStyle::gpt;
  r.reviewed_source.partitions[1].offset_bytes=4363124736ULL;
  r.source.source=diskmodel::make_stable_disk_identity(r.reviewed_source,true).value();
  r.source.registered_partition_offset=4363124736ULL;
  r.volumes[1].partition_offset=4363124736ULL;
  const auto gpt=bootrepair::build_clone_source_winre_snapshot_plan(r);
  check(gpt.has_value() && gpt.value().expected_location.mbr_signature==0U &&
      gpt.value().expected_location.partition_offset==4363124736ULL &&
      gpt.value().expected_location.location_guid==L"{11223344-5566-7788-99AA-BBCCDDEEFF00}",
      "GPT XML must use source disk GUID and full 64-bit offset");
  check(!gpt.value().recovery_xml_path,"Legacy request keeps its three inputs");
  r.recovery_xml=bootrepair::CloneWinReFileContent{1024,{std::byte{1}}};
  const auto dual=bootrepair::build_clone_source_winre_snapshot_plan(r);
  check(dual && dual.value().recovery_xml_path==
      r.volumes[1].snapshot_device_path+L"\\Recovery\\WindowsRE\\ReAgent.xml",
      "Extra XML is obtained only from the reviewed recovery snapshot root");
  r.recovery_xml->length=65537;
  check(!bootrepair::build_clone_source_winre_snapshot_plan(r),"Oversized recovery XML refuses");
  r=snapshot_request();r.source.registered_partition_offset=1048576;
  r.source.registered_path_kind=bootrepair::WinReRegisteredPathKind::windows_system32_recovery;
  r.volumes[1]=r.volumes[0];
  const auto fallback=bootrepair::build_clone_source_winre_snapshot_plan(r);
  check(fallback.has_value() && fallback.value().paths[1]==
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7\\Windows\\System32\\Recovery\\Winre.wim",
      "Windows fallback must stay inside the same exact snapshot generation");
  r.recovery_xml=bootrepair::CloneWinReFileContent{1024,{std::byte{1}}};
  check(!bootrepair::build_clone_source_winre_snapshot_plan(r),
      "A separate Recovery XML must not alias a Windows-only registration");
}
void test_snapshot_plan_rejects_foreign_and_ambiguous_inputs_before_guard() {
  for(unsigned mode=0;mode<25U;++mode) {
    auto r=snapshot_request();
    if(mode==0)r.source.enablement=bootrepair::WinReEnablement::unknown;
    if(mode==1)r.source.enablement=bootrepair::WinReEnablement::disabled;
    if(mode==2)r.source.registered_partition_offset.reset();
    if(mode==3)r.source.registered_path_kind=static_cast<bootrepair::WinReRegisteredPathKind>(255);
    if(mode==4)r.source.source.serial_suffix="foreign";
    if(mode==5)r.reviewed_source.disk_identifier=L"0x00000000";
    if(mode==6)r.reviewed_source.disk_identifier=L"arbitrary";
    if(mode==7)r.snapshot_set_id=L"not a GUID";
    if(mode==8)r.snapshot_set_id=L"{00000000-0000-0000-0000-000000000000}";
    if(mode==9)r.volumes[0].original_volume_name=L"C:\\";
    if(mode==10)r.volumes[0].original_volume_name+=L"child";
    if(mode==11)r.volumes[0].snapshot_device_path=L"C:";
    if(mode==12)r.volumes[0].snapshot_device_path+=L"\\..\\live";
    if(mode==13)r.volumes[1].snapshot_id=r.volumes[0].snapshot_id;
    if(mode==14)r.volumes[1].snapshot_device_path=r.volumes[0].snapshot_device_path;
    if(mode==15)r.volumes[1].original_volume_name=r.volumes[0].original_volume_name;
    if(mode==16)r.volumes[1].provider_id=L"{00000000-0000-0000-0000-000000000000}";
    if(mode==17)r.volumes[1].creation_timestamp=0;
    if(mode==18)r.volumes[1].creation_timestamp=-1;
    if(mode==19)r.volumes[1].partition_offset+=512;
    if(mode==20)r.volumes[1].length+=512;
    if(mode==21)r.source.windows_partition_offset+=512;
    if(mode==22)r.reviewed_source.is_system_disk=false;
    if(mode==23)r.volumes[1].snapshot_id=L"{bad}";
    if(mode==24)r.volumes[0].snapshot_device_path+=L"\\\\";
    unsigned guard_calls{};
    const auto context=bootrepair::open_clone_source_winre_snapshot(r,[&] {
      ++guard_calls;return clonecore::success_status();
    });
    check(!bootrepair::build_clone_source_winre_snapshot_plan(r) && !context && guard_calls==0,
        "invalid or foreign source/snapshot arguments must fail before guard or native file I/O");
  }
}
void test_source_snapshot_owner_guard_precedes_native_acquisition() {
  unsigned calls{};
  const auto result=bootrepair::open_clone_source_winre_snapshot(snapshot_request(),[&] {
    ++calls;return clonecore::Status::failure({.code=clonecore::ErrorCode::cancelled,.native_code=ERROR_CANCELLED});
  });
  check(!result && calls==1U && result.error().native_code==ERROR_CANCELLED,
      "active owning snapshot guard must run before any native acquisition");
}
void test_enabled_and_disabled_are_independent_of_location() {
  for(auto enablement:{bootrepair::WinReEnablement::enabled,bootrepair::WinReEnablement::disabled}) {
    Inventory inventory; Probe probe; probe.status.enablement=enablement;
    const auto result=bootrepair::inspect_clone_source_winre(source(),inventory,probe);
    check(result.has_value(),"a reidentified source with an explicit status should pass");
    check(result.value().enablement==enablement && result.value().windows_partition_offset==1048576 &&
        result.value().registered_partition_offset==65ULL*1024*1024 && inventory.calls==2 &&
        probe.observations==2 && probe.status_calls==1,"retain actual source status and exact partition offsets");
  }
  Inventory inventory; Probe probe; probe.status.enablement=bootrepair::WinReEnablement::disabled;
  probe.status.registered_location.reset();
  auto result=bootrepair::inspect_clone_source_winre(source(),inventory,probe);
  check(result && !result.value().registered_partition_offset && !result.value().registered_path_kind,
      "Disabled without a location is valid and must not invent one");
}
void test_wrong_running_volume_stops_before_child() {
  for(int mode=0;mode<4;++mode) {
    Inventory inventory; Probe probe;
    if(mode==0) probe.volume.location.disk_number=7;
    if(mode==1) probe.volume.location.extent_length-=512;
    if(mode==2) probe.volume.location.file_system=L"FAT32";
    if(mode==3) probe.volume.volume_name=L"C:\\";
    check(!bootrepair::inspect_clone_source_winre(source(),inventory,probe) && probe.status_calls==0,
        "a foreign, partial, unsupported or noncanonical running volume must stop before the child");
  }
}
void test_unknown_foreign_and_drift_fail_closed() {
  for(int mode=0;mode<12;++mode) {
    Inventory inventory; Probe probe;
    if(mode==0) probe.status.enablement=bootrepair::WinReEnablement::unknown;
    if(mode==1) probe.status.enablement=static_cast<bootrepair::WinReEnablement>(255);
    if(mode==2) probe.status.registered_location->disk_number=7;
    if(mode==3) probe.status.registered_location->partition_number=99;
    if(mode==4) probe.status.registered_location.reset();
    if(mode==5) inventory.drift=true;
    if(mode==6) inventory.identity_drift=true;
    if(mode==7) probe.drift=true;
    if(mode==8) probe.fail_status=true;
    if(mode==9) probe.status.registered_location->path_kind=static_cast<bootrepair::WinReRegisteredPathKind>(255);
    if(mode==10) inventory.system_flag_drift=true;
    if(mode==11) inventory.disk.is_system_disk=false;
    check(!bootrepair::inspect_clone_source_winre(source(),inventory,probe),
        "unknown state, bad registration, child failure or physical/layout/volume drift must be rejected");
  }
  Inventory inventory; Probe probe; auto reviewed=source(); reviewed.is_system_disk=false;
  check(!bootrepair::inspect_clone_source_winre(reviewed,inventory,probe) && inventory.calls==0 && probe.status_calls==0,
      "data-disk source must not inspect the running OS");
}
}
void test_snapshot_content_requires_all_three_complete_matches() {
  bootrepair::CloneSourceWinReSnapshotContent content;
  content.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}";
  content.files[0].length=1117U;content.files[0].sha256.fill(std::byte{0x11});
  content.files[1].length=510699265U;content.files[1].sha256.fill(std::byte{0x22});
  content.files[2].length=3170304U;content.files[2].sha256.fill(std::byte{0x33});
  std::array<bootrepair::WinReMetadataFile,3> target;
  target[0].identity.length=1117U;target[0].sha256.fill(std::byte{0x11});
  target[1].identity.length=510699265U;target[1].sha256.fill(std::byte{0x22});
  target[2].identity.length=3170304U;target[2].sha256.fill(std::byte{0x33});
  check(bootrepair::verify_clone_source_winre_snapshot_content(content,target).has_value(),
      "Exact XML/WIM/SDI lengths and full hashes must authorize content comparison");
  for(unsigned mode=0;mode<15U;++mode) {
    auto altered=content;auto copied=target;
    if(mode<3U)copied[mode].sha256[31]^=std::byte{1};
    if(mode>=3U && mode<6U)++copied[mode-3U].identity.length;
    if(mode>=6U && mode<9U)altered.files[mode-6U].sha256={};
    if(mode>=9U && mode<12U)altered.files[mode-9U].length=0;
    if(mode==12U)altered.snapshot_set_id=L"{00000000-0000-0000-0000-000000000000}";
    if(mode==13U)altered.snapshot_set_id=L"{fixture}";
    if(mode==14U)altered.files[0].length=copied[0].identity.length=65537U;
    check(!bootrepair::verify_clone_source_winre_snapshot_content(altered,copied),
        "Any missing, mismatched or out-of-bounds source/target content must refuse metadata preparation");
  }
}
int main() {
  try { test_snapshot_content_requires_all_three_complete_matches();
    test_snapshot_plan_binds_fixed_paths_and_source_location();
    test_snapshot_plan_gpt_high_offset_and_windows_fallback();
    test_snapshot_plan_rejects_foreign_and_ambiguous_inputs_before_guard();
    test_source_snapshot_owner_guard_precedes_native_acquisition();
    test_enabled_and_disabled_are_independent_of_location(); test_wrong_running_volume_stops_before_child();
    test_unknown_foreign_and_drift_fail_closed(); std::cout<<"Clone source WinRE: PASS\n"; return 0;
  } catch(const std::exception& error) { std::cerr<<"Clone source WinRE: FAIL: "<<error.what()<<'\n'; return 1; }
}
