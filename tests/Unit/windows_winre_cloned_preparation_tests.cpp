#include "ytec/bootrepair/winre_bcd_stage_windows.h"
#include "ytec/bootrepair/clone_winre_target.h"
#include <Windows.h>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec::bootrepair;
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
struct Guard final:IWinReRegistrationTargetGuard {
  unsigned calls{};
  ytec::clonecore::Status revalidate_target() override {
    ++calls;
    return ytec::clonecore::Status::failure({.code=ytec::clonecore::ErrorCode::identity_mismatch,
        .native_code=ERROR_DEVICE_NOT_CONNECTED,.operation=L"synthetic guard rejection"});
  }
};
WindowsClonedWinRePreparationRequest valid() {
  WindowsClonedWinRePreparationRequest r;
  r.transaction_id[0]=std::byte{1};
  r.target={.disk_number=3,.model=L"Synthetic target",.size_bytes=8ULL*1024*1024*1024,
      .logical_sector_size=512,.serial_suffix="00000001",.device_instance_id=L"SYNTHETIC\\TARGET"};
  r.directories[0]={L"\\\\?\\Volume{00000000-0000-0000-0000-000000000001}\\",
      {3,1048576,1024ULL*1024*1024,L"NTFS"},42,L"Boot"};
  r.directories[1]=r.directories[0];r.directories[1].relative_directory.clear();
  r.directories[2]=r.directories[1];
  r.logical={.windows_partition=BcdMbrPartitionReference{1234,1048576},
      .recovery_partition=BcdMbrPartitionReference{1234,1048576},
      .new_recovery_guid=L"{00000000-0000-0000-0000-000000000003}",
      .new_options_guid=L"{00000000-0000-0000-0000-000000000004}"};
  r.source={.source={.disk_number=0,.model=L"Synthetic source",.size_bytes=8ULL*1024*1024*1024,
      .logical_sector_size=512,.serial_suffix="00000002",.device_instance_id=L"SYNTHETIC\\SOURCE",.is_system_disk=true},
      .enablement=WinReEnablement::enabled,.windows_partition_offset=1048576,
      .registered_partition_offset=1048576,.registered_path_kind=WinReRegisteredPathKind::recovery_windows_re};
  return r;
}
void valid_policy_reaches_guard_before_native_io() {
  Guard guard;
  const auto result=prepare_windows_cloned_winre_metadata(valid(),guard);
  check(!result && guard.calls==1 && result.error().operation==L"synthetic guard rejection",
      "valid source policy must reach the independently rejecting guard before native I/O");
}
void invalid_policy_never_reaches_guard_or_native_io() {
  for(unsigned scenario=0;scenario<12;++scenario) {
    auto r=valid();Guard guard;
    if(scenario==0)r.source.enablement=WinReEnablement::unknown;
    if(scenario==1)r.source.enablement=WinReEnablement::disabled;
    if(scenario==2)r.source.source.is_system_disk=false;
    if(scenario==3)r.target.is_system_disk=true;
    if(scenario==4)r.source.windows_partition_offset+=512;
    if(scenario==5)r.source.registered_partition_offset.reset();
    if(scenario==6)r.source.registered_path_kind.reset();
    if(scenario==7)r.logical.recovery_directory=L"\\foreign";
    if(scenario==8)r.directories[0].location.file_system=L"FAT32";
    if(scenario==9)r.directories[2].relative_directory=L"nested";
    if(scenario==10)r.transaction_id={};
    if(scenario==11)r.source.source=r.target;
    check(!prepare_windows_cloned_winre_metadata(r,guard) && guard.calls==0,
        "unverified source policy/layout cannot authorize even target inspection");
  }
}
ClonedWinReTargetLayoutRequest layout_request() {
  using ytec::diskmodel::PartitionStyle;
  ClonedWinReTargetLayoutRequest r;
  r.source=valid().source;r.source.source.size_bytes=40ULL*1024*1024*1024;
  r.source.windows_partition_offset=1024ULL*1024*1024;
  r.source.registered_partition_offset=38ULL*1024*1024*1024;
  r.expected_target=valid().target;r.expected_target.size_bytes=48ULL*1024*1024*1024;
  r.observed_target={.disk_number=3,.device_instance_id=L"SYNTHETIC\\TARGET",
      .model=L"Synthetic target",.size_bytes=48ULL*1024*1024*1024,.sector_count=100663296,
      .logical_sector_size=512,.physical_sector_size=4096,.bus_type=L"SATA",.serial_suffix="00000001",
      .partition_style=PartitionStyle::mbr,.disk_identifier=L"0xA1B2C3D4",
      .offline=false,.read_only=false,.removable=false};
  r.observed_target.partitions={
      {1,1048576,512ULL*1024*1024,PartitionStyle::mbr,L"0x07",L"",L"System",true},
      {2,1073741824,36ULL*1024*1024*1024,PartitionStyle::mbr,L"0x07",L"",L"Windows",false},
      {3,40802189312,1024ULL*1024*1024,PartitionStyle::mbr,L"0x27",L"",L"Recovery",false}};
  for(unsigned i=0;i<3;++i) {
    const auto& p=r.observed_target.partitions[i];
    auto name=valid().directories[0].volume_name;
    name[name.size()-3]=static_cast<wchar_t>(L'1'+i);
    r.volume_roots.push_back({name,{3,p.offset_bytes,p.size_bytes,L"NTFS"},100U+i,L""});
  }
  r.system_partition_offset=1048576;r.transaction_id[0]=std::byte{9};
  r.new_recovery_guid=L"{00000000-0000-0000-0000-000000000010}";
  r.new_options_guid=L"{00000000-0000-0000-0000-000000000011}";
  return r;
}
void layout_bridge_derives_full_mbr_offsets() {
  const auto result=build_cloned_winre_target_request(layout_request());
  check(result.has_value(),"reviewed MBR target layout must produce native preparation inputs");
  const auto& r=result.value();
  check(r.logical.windows_partition==BcdPartitionReference{BcdMbrPartitionReference{0xA1B2C3D4,1073741824}} &&
      r.logical.recovery_partition==BcdPartitionReference{BcdMbrPartitionReference{0xA1B2C3D4,40802189312}},
      "target signature and full 64-bit recovery offset must be derived, not source/disk number");
  check(r.directories[0].relative_directory==L"Boot" && r.directories[1].relative_directory.empty() &&
      r.directories[2].relative_directory.empty() && r.directories[2].volume_serial_number==102 &&
      r.directories[2].location.starting_offset==40802189312 &&
      r.logical.firmware==BcdBootFirmware::bios && r.logical.recovery_directory==L"\\Recovery\\WindowsRE" &&
      r.logical.windows_native_volume.empty() && r.logical.recovery_native_volume.empty(),
      "fixed target parents must preserve exact roots; native paths remain native-held consumer duties");
}
void layout_bridge_derives_distinct_gpt_identifiers() {
  using ytec::diskmodel::PartitionStyle;
  auto r=layout_request();r.observed_target.partition_style=PartitionStyle::gpt;
  r.observed_target.disk_identifier=L"{11223344-5566-7788-99AA-BBCCDDEEFF00}";
  const std::array<std::wstring,3> types{L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"};
  for(unsigned i=0;i<3;++i) {
    auto& p=r.observed_target.partitions[i];p.style=PartitionStyle::gpt;p.type=types[i];p.bootable=false;
    p.identifier=L"{00000000-0000-0000-0000-000000000001}";p.identifier[36]=static_cast<wchar_t>(L'1'+i);
  }
  r.volume_roots[0].location.file_system=L"FAT32";
  const auto result=build_cloned_winre_target_request(r);
  check(result.has_value(),"GPT target mapping must retain the actual FAT32 ESP profile");
  const auto& planned=result.value();
  const BcdDeviceGuid disk{std::byte{0x44},std::byte{0x33},std::byte{0x22},std::byte{0x11},
      std::byte{0x66},std::byte{0x55},std::byte{0x88},std::byte{0x77},std::byte{0x99},std::byte{0xAA},
      std::byte{0xBB},std::byte{0xCC},std::byte{0xDD},std::byte{0xEE},std::byte{0xFF},std::byte{0}};
  BcdDeviceGuid windows{},recovery{};windows[15]=std::byte{2};recovery[15]=std::byte{3};
  check(planned.logical.windows_partition==BcdPartitionReference{BcdGptPartitionReference{disk,windows}} &&
      planned.logical.recovery_partition==BcdPartitionReference{BcdGptPartitionReference{disk,recovery}} &&
      planned.logical.firmware==BcdBootFirmware::uefi && planned.directories[0].relative_directory==L"EFI\\Microsoft\\Boot" &&
      planned.directories[0].location.file_system==L"FAT32",
      "GPT disk GUID, partition GUIDs and EFI parent must remain distinct without inventing NTFS");
}
void layout_bridge_maps_windows_fallback_once() {
  auto r=layout_request();r.source.registered_partition_offset=r.source.windows_partition_offset;
  r.source.registered_path_kind=WinReRegisteredPathKind::windows_system32_recovery;
  const auto result=build_cloned_winre_target_request(r);
  check(result.has_value() && result.value().directories[1].volume_name==result.value().directories[2].volume_name &&
      result.value().directories[2].location.starting_offset==1073741824 &&
      result.value().logical.recovery_directory==L"\\Windows\\System32\\Recovery",
      "Windows fallback must use the exact same Windows binding and explicit fixed directory");
}
void layout_bridge_refuses_ambiguous_or_foreign_inputs() {
  for(unsigned scenario=0;scenario<27;++scenario) {
    auto r=layout_request();
    if(scenario==0)r.observed_target.disk_number=4;
    if(scenario==1)r.observed_target.serial_suffix="FOREIGN";
    if(scenario==2)r.observed_target.is_system_disk=true;
    if(scenario==3)r.observed_target.offline.reset();
    if(scenario==4)r.observed_target.read_only=true;
    if(scenario==5)r.observed_target.removable=true;
    if(scenario==6)r.observed_target.partitions[2].offset_bytes=r.observed_target.partitions[1].offset_bytes+512;
    if(scenario==7)r.observed_target.partitions[2].number=2;
    if(scenario==8)r.observed_target.partitions[2].size_bytes=r.observed_target.size_bytes;
    if(scenario==9)r.source.enablement=WinReEnablement::unknown;
    if(scenario==10)r.source.enablement=WinReEnablement::disabled;
    if(scenario==11)r.source.registered_partition_offset=40802189824;
    if(scenario==12)r.volume_roots.push_back(r.volume_roots[2]);
    if(scenario==13)r.volume_roots[2].location.disk_number=0;
    if(scenario==14)r.volume_roots[2].location.extent_length-=512;
    if(scenario==15)r.volume_roots[2].volume_name=r.volume_roots[1].volume_name;
    if(scenario==16)r.volume_roots[2].relative_directory=L"Recovery";
    if(scenario==17)r.volume_roots[2].volume_serial_number=0;
    if(scenario==18)r.volume_roots[2].volume_name=L"R:\\";
    if(scenario==19)r.volume_roots[2].location.file_system=L"FAT32";
    if(scenario==20)r.observed_target.disk_identifier=L"0x00000000";
    if(scenario==21)r.observed_target.partitions[0].bootable=false;
    if(scenario==22)r.new_options_guid=r.new_recovery_guid;
    if(scenario==23)r.transaction_id={};
    if(scenario==24)r.source.registered_path_kind=WinReRegisteredPathKind::windows_system32_recovery;
    if(scenario==25)r.observed_target.partitions[1].offset_bytes+=1;
    if(scenario==26)r.observed_target.partitions[2].bootable=true;
    const auto result=build_cloned_winre_target_request(r);
    if(result)throw std::runtime_error("Unsafe WinRE target mapping accepted scenario "+std::to_string(scenario));
  }
}
void layout_bridge_native_entry_preserves_pre_io_guard() {
  auto r=layout_request();Guard guard;
  const auto prepared=prepare_windows_cloned_winre_target(r,guard);
  check(!prepared && guard.calls==1 && prepared.error().operation==L"synthetic guard rejection",
      "derived target request must enter native ownership boundary before any native I/O");
  r.volume_roots[2].volume_name=L"R:\\";Guard invalid_guard;
  check(!prepare_windows_cloned_winre_target(r,invalid_guard) && invalid_guard.calls==0,
      "invalid target mapping must not enter native ownership or I/O");
}
void native_selection_entry_requires_guard_before_inventory() {
  const auto r=layout_request();Guard guard;
  const auto result=prepare_windows_cloned_winre_target_from_selection(r.source,r.expected_target,
      r.observed_target,r.system_partition_offset,guard);
  check(!result && guard.calls==1 && result.error().operation==L"synthetic guard rejection",
      "native selection adapter must require ownership guard before inventory, root reads or IDs");
}
void native_selection_entry_rejects_invalid_policy_before_guard() {
  for(unsigned scenario=0;scenario<5;++scenario) {
    auto r=layout_request();Guard guard;
    if(scenario==0)r.source.enablement=WinReEnablement::disabled;
    if(scenario==1)r.source.registered_partition_offset.reset();
    if(scenario==2)r.expected_target.is_system_disk=true;
    if(scenario==3)r.observed_target.disk_number=4;
    if(scenario==4)r.system_partition_offset=0;
    check(!prepare_windows_cloned_winre_target_from_selection(r.source,r.expected_target,
        r.observed_target,r.system_partition_offset,guard) && guard.calls==0,
        "invalid selection policy must stop before native adapter ownership guard");
  }
}
void native_root_observation_accepts_only_equivalent_roots() {
  const auto root=layout_request().volume_roots[1].volume_name;
  check(validate_cloned_winre_root_observation(root,root).has_value() &&
      validate_cloned_winre_root_observation(root,root.substr(0,root.size()-1)).has_value(),
      "same native Volume GUID root must accept both legal trailing-separator forms");
  auto foreign=root;foreign[46]=L'f';
  for(const auto& observed:std::vector<std::wstring>{foreign,root+L"Windows",L"R:\\",root+L"..\\",root+L"\\"})
    check(!validate_cloned_winre_root_observation(root,observed),"root normalization cannot admit another volume, alias or child path");
}
}
int main() {
  try {layout_bridge_derives_full_mbr_offsets();layout_bridge_derives_distinct_gpt_identifiers();
    layout_bridge_maps_windows_fallback_once();layout_bridge_refuses_ambiguous_or_foreign_inputs();
    layout_bridge_native_entry_preserves_pre_io_guard();
    native_selection_entry_requires_guard_before_inventory();native_selection_entry_rejects_invalid_policy_before_guard();
    native_root_observation_accepts_only_equivalent_roots();
    valid_policy_reaches_guard_before_native_io();invalid_policy_never_reaches_guard_or_native_io();
    std::cout<<"WinRE cloned preparation policy: PASS\n";return 0;
  }catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
}
