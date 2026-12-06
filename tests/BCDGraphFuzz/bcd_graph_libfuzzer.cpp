#include "ytec/bootrepair/winre_bcd.h"
#include <Windows.h>
#include <objbase.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
using namespace ytec::bootrepair;
void require(bool value) { if (!value) std::abort(); }
BcdDeviceGuid guid(const wchar_t* text) {
  GUID value{}; require(SUCCEEDED(CLSIDFromString(text, &value)));
  BcdDeviceGuid out{}; std::memcpy(out.data(), &value, out.size()); return out;
}
bool strict_seeds() {
  static const bool enabled=[] {
    char* text=nullptr; std::size_t size{};
    const auto status=_dupenv_s(&text,&size,"YTEC_BCD_GRAPH_FUZZ_REQUIRE_VALID_SEED");
    const bool result=status==0 && text && size>1U && text[0]=='1'; std::free(text); return result;
  }(); return enabled;
}
void change_partition(BcdPartitionReference& part) {
  if (auto* m=std::get_if<BcdMbrPartitionReference>(&part)) m->signature^=1U;
  else std::get<BcdGptPartitionReference>(part).partition_guid[0]^=std::byte{1};
}
WinReBcdBinding binding(unsigned profile) {
  WinReBcdBinding b{
    .windows_loader_guid=L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",
    .recovery_loader_guid=L"{8c984e33-4795-44cd-80ed-48b4424a416b}",
    .ramdisk_options_guid=L"{86a0755e-0be1-499f-b611-6423d55dec31}",
    .windows_partition=BcdMbrPartitionReference{4118548138U,525336576U},
    .recovery_partition=BcdMbrPartitionReference{4118548138U,39180042240ULL},
    .firmware=(profile&2U)?BcdBootFirmware::uefi:BcdBootFirmware::bios};
  if (profile&1U) {
    const BcdGptPartitionReference g{guid(L"{29f4c088-ac07-499f-a23d-4d18ebeb79aa}"),
      guid(L"{a299c487-c598-4e8a-9234-1fe73b077473}")};
    b.windows_partition=g; b.recovery_partition=g;
    b.recovery_loader_guid=L"{f14365ac-1234-4567-89ab-000000000001}";
    b.ramdisk_options_guid=L"{f14365ac-1234-4567-89ab-000000000002}";
  }
  if(profile==4U) {
    // Retained synthetic VM14 BCDBoot output before recovery objects exist.
    b.windows_loader_guid=L"{7eeed094-cebd-11f1-84fe-e386a71d0d0b}";
    b.windows_partition=BcdMbrPartitionReference{844991432U,525336576U};
    b.recovery_partition=BcdMbrPartitionReference{844991432U,39180042240ULL};
  }
  if(profile==5U) {
    // Read-only retained output of actual main product clone v978/v979.
    b.windows_loader_guid=L"{60c55774-cec1-11f1-84ff-accef29c2466}";
    b.recovery_loader_guid=L"{e0f8b37d-e65c-4a99-99e8-0e353764e8fa}";
    b.ramdisk_options_guid=L"{913ec4e9-2248-4818-a6e8-6c4a9068076a}";
    b.windows_partition=BcdMbrPartitionReference{3715828788U,525336576U};
    b.recovery_partition=BcdMbrPartitionReference{3715828788U,39180042240ULL};
  }
  if(profile==6U) {
    // Retained synthetic source snapshot v1037: padded recovery systemroot.
    b.windows_loader_guid=L"{22f4b328-c72e-11f1-af80-e4ac4e4911eb}";
    b.recovery_loader_guid=L"{22f4b329-c72e-11f1-af80-e4ac4e4911eb}";
    b.ramdisk_options_guid=L"{22f4b32a-c72e-11f1-af80-e4ac4e4911eb}";
    b.windows_partition=BcdMbrPartitionReference{3310945359U,525336576U};
    b.recovery_partition=BcdMbrPartitionReference{3310945359U,39180042240ULL};
    b.firmware=BcdBootFirmware::bios;
  }
  return b;
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size) {
  // Prefix: profile, argument mutations, 14 reserved bytes; remainder is the
  // actual untrusted REGF snapshot. Never call any pathname-based API here.
  if(size<16U || size>16U*1024U*1024U+16U) {
    if(strict_seeds() && size!=0U) std::abort(); return 0;
  }
  const unsigned profile=data[0]&7U, flags=data[1];
  if(profile==7U){
    // Disk, Windows, workspace GUIDs precede the two immutable hive images.
    constexpr std::size_t header=64U;
    if(size<header){if(strict_seeds())std::abort();return 0;}
    std::uint32_t first_length{};
    std::memcpy(&first_length,data+4,sizeof(first_length));
    if(first_length>size-header){if(strict_seeds())std::abort();return 0;}
    BcdGptPartitionReference windows{},workspace{};
    std::memcpy(windows.disk_guid.data(),data+16,16);
    std::memcpy(windows.partition_guid.data(),data+32,16);
    workspace.disk_guid=windows.disk_guid;
    std::memcpy(workspace.partition_guid.data(),data+48,16);
    const auto payload=std::as_bytes(std::span(data+header,size-header));
    const auto before=payload.first(first_length),after=payload.subspan(first_length);
    const auto checked=validate_uefi_private_boot_path_normalization(before,after,windows,workspace);
    if(strict_seeds())require(checked.has_value());
    if(checked){
      require(!validate_uefi_private_boot_path_normalization(after,before,windows,workspace));
      require(!validate_uefi_private_boot_path_normalization(before,after,windows,windows));
    }
    return 0;
  }
  auto b=binding(profile);
  WinReBcdStageRequest request{.windows_partition=b.windows_partition,
    .recovery_partition=b.recovery_partition,.firmware=b.firmware,
    .new_recovery_guid=L"{f14365ac-1234-4567-89ab-000000000011}",
    .new_options_guid=L"{f14365ac-1234-4567-89ab-000000000012}",
    .windows_native_volume=L"\\Device\\HarddiskVolume42",
    .recovery_native_volume=(profile&1U)&&profile!=5U?L"\\Device\\HarddiskVolume42":L"\\Device\\HarddiskVolume43"};
  if(flags&1U) b.firmware=request.firmware=(profile&2U)?BcdBootFirmware::bios:BcdBootFirmware::uefi;
  if(flags&2U) {change_partition(b.windows_partition);request.windows_partition=b.windows_partition;}
  if(flags&4U) {change_partition(b.recovery_partition);request.recovery_partition=b.recovery_partition;}
  if(flags&8U) request.new_recovery_guid=b.windows_loader_guid;
  if(flags&16U) request.new_options_guid=request.new_recovery_guid;
  if(flags&32U) b.recovery_directory=request.recovery_directory=L"\\Recovery\\..\\Windows";
  if(flags&64U) request.windows_native_volume=L"\\Device\\HarddiskVolume0";
  if(flags&128U) b.firmware=request.firmware=static_cast<BcdBootFirmware>(255U);
  if(request.firmware==BcdBootFirmware::uefi &&
      std::holds_alternative<BcdGptPartitionReference>(request.windows_partition)) {
    auto system=std::get<BcdGptPartitionReference>(request.windows_partition);
    system.partition_guid[0]^=std::byte{1};
    request.system_partition=system;
    request.system_native_volume=L"\\Device\\HarddiskVolume44";
  }
  const auto snapshot=std::as_bytes(std::span(data+16U,size-16U));
  const auto graph=validate_winre_bcd_bindings(snapshot,b);
  const WinReBcdSourceRequest source_request{b.recovery_loader_guid,b.windows_partition,b.recovery_partition,
      b.firmware,b.recovery_directory};
  const auto source=inspect_enabled_source_winre_bcd(snapshot,source_request);
  const auto plan=build_winre_bcd_stage_plan(snapshot,request);
  WinReBcdStagePlan complete{.binding=b,
    .resume_loader_guid=L"{5b6722ee-cc5e-11f1-84e5-b39661c86d8b}"};
  if(profile==4U)complete.resume_loader_guid=L"{7eeed093-cebd-11f1-84fe-e386a71d0d0b}";
  if(profile==5U)complete.resume_loader_guid=L"{60c55773-cec1-11f1-84ff-accef29c2466}";
  const auto prepared=validate_prepared_winre_bcd_stage(snapshot,complete);
  if(strict_seeds()) {
    if(profile==6U)require(source.has_value() && !graph && !prepared);
    else if(profile==4U)require(plan.has_value() && !graph && !prepared && !source);
    else if(profile==2U)require(graph.has_value() && source.has_value() && !plan);
    else {
      require(graph.has_value());
      require(source.has_value());
      require(plan.has_value());
      if(profile==3U)require(!prepared);
      else if(profile&1U)require(prepared.has_value());
    }
  }
  if(source) {
    require(source.value().windows_partition==b.windows_partition&&source.value().recovery_partition==b.recovery_partition);
    require(source.value().recovery_loader_guid==b.recovery_loader_guid);
    require(source.value().firmware==b.firmware&&source.value().recovery_directory==b.recovery_directory);
    auto wrong=source_request;change_partition(wrong.windows_partition);
    require(!inspect_enabled_source_winre_bcd(snapshot,wrong));
    wrong=source_request;change_partition(wrong.recovery_partition);
    require(!inspect_enabled_source_winre_bcd(snapshot,wrong));
    wrong=source_request;wrong.recovery_loader_guid=L"{eeeeeeee-1111-2222-3333-444444444444}";
    require(!inspect_enabled_source_winre_bcd(snapshot,wrong));
  }
  if(prepared) require(graph.has_value());
  if(graph) {
    auto wrong=b; change_partition(wrong.windows_partition);
    require(!validate_winre_bcd_bindings(snapshot,wrong));
    wrong=b; change_partition(wrong.recovery_partition);
    require(!validate_winre_bcd_bindings(snapshot,wrong));
    wrong=b; wrong.ramdisk_options_guid=L"{eeeeeeee-1111-2222-3333-444444444444}";
    require(!validate_winre_bcd_bindings(snapshot,wrong));
  }
  if(prepared) {
    auto wrong=complete; wrong.resume_loader_guid.reset();
    require(!validate_prepared_winre_bcd_stage(snapshot,wrong));
  }
  if(plan) {
    const auto command_count=plan.value().command_tails.size();
    const std::size_t uefi_commands=plan.value().binding.firmware==BcdBootFirmware::uefi?3U:0U;
    if(plan.value().resume_loader_guid && command_count==19U+uefi_commands) {
      require(plan.value().command_tails[16]==std::vector<std::wstring>{L"/set",*plan.value().resume_loader_guid,
          L"filedevice",L"partition="+request.windows_native_volume});
    }else require(command_count==(plan.value().resume_loader_guid?18U:16U)+uefi_commands);
    require(plan.value().binding.recovery_loader_guid==request.new_recovery_guid);
    require(plan.value().binding.ramdisk_options_guid==request.new_options_guid);
    auto collision=request; collision.new_options_guid=collision.new_recovery_guid;
    require(!build_winre_bcd_stage_plan(snapshot,collision));
    std::size_t total{};
    for(const auto& command:plan.value().command_tails) {
      require(!command.empty() && (command[0]==L"/set" || command[0]==L"/create" ||
          command[0]==L"/displayorder" || command[0]==L"/default"));
      for(const auto& argument:command) {total+=argument.size();require(argument.find(L'\0')==std::wstring::npos);}
    }
    require(total<32768U);
  }
  return 0;
}
