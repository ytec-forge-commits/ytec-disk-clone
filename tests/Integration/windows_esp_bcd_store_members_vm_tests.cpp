#include "ytec/bootrepair/winre_metadata_windows.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"
#include "../../src/BootRepair/src/windows_metadata_primitives.h"

#include <Windows.h>
#include <winioctl.h>
#include <objbase.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace ytec;
using clonecore::UniqueHandle;

void check(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

class ExactTargetGuard final : public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::StableDiskIdentity expected;
  bool deny{};
  clonecore::Status revalidate_target() override {
    if (deny) return clonecore::Status::failure({
        .code = clonecore::ErrorCode::identity_mismatch,
        .operation = L"Injected synthetic target guard loss"});
    auto inventory = diskmodel::make_windows_disk_inventory_provider();
    auto found = diskmodel::reidentify_read_only_physical_disk(expected, *inventory);
    if (!found) return clonecore::Status::failure(found.error());
    const auto& disk = found.value().observed;
    check(disk.disk_number == expected.disk_number &&
          disk.size_bytes == 256ULL * 1024 * 1024 &&
          disk.model == L"VMware Virtual SATA Hard Drive" &&
          disk.partition_style == diskmodel::PartitionStyle::gpt &&
          !disk.is_system_disk && disk.offline == false &&
          disk.read_only == false && disk.removable == false,
          "Only the online fixed synthetic 256MiB GPT target is accepted");
    return clonecore::success_status();
  }
};

class ExactRecoveryTargetGuard final : public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::StableDiskIdentity expected;
  bool deny{};
  clonecore::Status revalidate_target() override {
    if(deny)return clonecore::Status::failure({
        .code=clonecore::ErrorCode::identity_mismatch,
        .operation=L"Injected Recovery target guard loss"});
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto found=diskmodel::reidentify_read_only_physical_disk(expected,*inventory);
    if(!found)return clonecore::Status::failure(found.error());
    const auto& disk=found.value().observed;
    check(disk.disk_number==expected.disk_number &&
        disk.size_bytes==48ULL*1024*1024*1024 &&
        disk.model==L"VMware Virtual SATA Hard Drive" &&
        disk.partition_style==diskmodel::PartitionStyle::gpt &&
        disk.partitions.size()==4U && !disk.is_system_disk &&
        disk.offline==false && disk.read_only==false &&
        disk.removable==false &&
        _wcsicmp(disk.disk_identifier.c_str(),
            L"{dd5aaeb0-0e56-4f7c-adfc-c7bb36527dc0}")==0,
        "Only the reviewed online R96 synthetic target is accepted");
    return clonecore::success_status();
  }
};

bootrepair::WindowsTargetRecoveryBcdScratchRequest
reviewed_recovery_scratch(std::wstring root,ExactRecoveryTargetGuard& guard) {
  if(root.ends_with(L"}"))root+=L"\\";
  check(root.size()==49U && root.starts_with(L"\\\\?\\Volume{") &&
      root.ends_with(L"}\\"),"Exact Recovery Volume GUID root required");
  auto device=root;device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open exact target Recovery volume");
  std::array<std::byte,1024> buffer{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr),
      "One Recovery physical extent required");
  auto extent=diskmodel::decode_single_physical_volume_extent(
      std::span(buffer).first(n));
  check(static_cast<bool>(extent),"Decode Recovery physical extent");
  DWORD legacy_serial{};wchar_t fs[32]{};
  check(GetVolumeInformationW(root.c_str(),nullptr,0,&legacy_serial,nullptr,nullptr,
      fs,32) && legacy_serial && std::wstring_view(fs)==L"NTFS",
      "Exact NTFS Recovery volume required");
  UniqueHandle root_directory(CreateFileW(root.c_str(),
      FILE_READ_ATTRIBUTES|FILE_TRAVERSE|SYNCHRONIZE,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  FILE_ID_INFO root_id{};
  check(root_directory && GetFileInformationByHandleEx(root_directory.get(),
      FileIdInfo,&root_id,sizeof(root_id)) && root_id.VolumeSerialNumber!=0U,
      "Held NTFS root full volume serial required");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto report=inventory->enumerate();check(static_cast<bool>(report),"Disk inventory");
  bootrepair::WindowsTargetRecoveryBcdScratchRequest request;
  bool matched=false;
  for(const auto& disk:report.value().disks){
    if(disk.disk_number!=extent.value().disk_number)continue;
    check(!matched && disk.partitions.size()==4U &&
        _wcsicmp(disk.partitions[1].identifier.c_str(),
            L"{f97c3608-dd2d-4bd7-a3f4-1349c96d1480}")==0 &&
        _wcsicmp(disk.partitions[2].identifier.c_str(),
            L"{1b3b2ae5-a192-4fdc-b556-5451173d7227}")==0 &&
        _wcsicmp(disk.partitions[3].identifier.c_str(),
            L"{406af4cb-1ada-462e-8dae-a515981e5d8e}")==0 &&
        disk.partitions[3].offset_bytes==extent.value().offset_bytes &&
        disk.partitions[3].size_bytes==extent.value().length_bytes,
        "Reviewed target Recovery partition required");
    auto stable=diskmodel::make_stable_disk_identity(disk,false);
    check(static_cast<bool>(stable),"Stable target identity");
    guard.expected=stable.take_value();
    const std::array<std::uint64_t,3> offsets{
        disk.partitions[2].offset_bytes,disk.partitions[1].offset_bytes,
        disk.partitions[3].offset_bytes};
    auto binding=bootrepair::build_esp_bcd_xml_target_binding(
        guard.expected,disk,offsets);
    check(static_cast<bool>(binding),"Target GPT three-role binding");
    request.reviewed_target=binding.take_value();
    matched=true;
  }
  check(matched && static_cast<bool>(guard.revalidate_target()),
      "Independently reidentified target required");
  request.recovery.target=guard.expected;
  request.recovery.directory={root,
      {extent.value().disk_number,extent.value().offset_bytes,
       extent.value().length_bytes,L"NTFS"},root_id.VolumeSerialNumber,
      L"EFI\\Microsoft\\Boot"};
  return request;
}

void target_recovery_scratch_readonly_trial(std::wstring root) {
  ExactRecoveryTargetGuard guard;
  auto request=reviewed_recovery_scratch(std::move(root),guard);
  auto held=bootrepair::open_windows_target_recovery_bcd_scratch_members(
      request,guard);
  if(!held)std::wcerr<<L"OPEN_PHASE="<<held.error().operation<<
      L" CODE="<<held.error().native_code<<L'\n';
  check(static_cast<bool>(held),"Native target Recovery BCD/LOG hold");
  const auto& members=held.value()->members();
  check(members[0] && members[0]->identity.length==20480U &&
      members[1] && members[1]->identity.length==32768U &&
      members[2] && members[2]->identity.length==0U &&
      members[3] && members[3]->identity.length==0U,
      "Exact R115 generated four-role member set");
  auto snapshot=held.value()->bcd_snapshot();
  check(snapshot && snapshot.value().size()==20480U,
      "Bounded held target Recovery BCD snapshot");
  guard.deny=true;
  check(!held.value()->revalidate(),"Guard loss invalidates Recovery hold");
  guard.deny=false;
  held.value().reset();
  auto wrong=request;
  wrong.recovery.directory.location.starting_offset+=512U;
  check(!bootrepair::open_windows_target_recovery_bcd_scratch_members(wrong,guard),
      "Foreign Recovery extent must refuse");
  wrong=request;
  ++wrong.recovery.directory.volume_serial_number;
  check(!bootrepair::open_windows_target_recovery_bcd_scratch_members(wrong,guard),
      "Foreign Recovery serial must refuse");
  std::cout<<"PASS_TARGET_RECOVERY_NTFS_BCD_LOG_HELD_AND_REFUSAL\n";
}

void target_recovery_work_copy_trial(
    std::wstring recovery_root,std::wstring esp_root) {
  ExactRecoveryTargetGuard guard;
  auto scratch=reviewed_recovery_scratch(std::move(recovery_root),guard);
  if(esp_root.ends_with(L"}"))esp_root+=L"\\";
  check(esp_root.size()==49U && esp_root.starts_with(L"\\\\?\\Volume{") &&
      esp_root.ends_with(L"}\\"),"Exact target ESP root required");
  auto device=esp_root;device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open exact target ESP volume");
  std::array<std::byte,1024> buffer{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr),
      "One ESP physical extent required");
  auto extent=diskmodel::decode_single_physical_volume_extent(
      std::span(buffer).first(n));
  check(static_cast<bool>(extent) &&
      extent.value().disk_number==guard.expected.disk_number &&
      extent.value().offset_bytes==
          scratch.reviewed_target.partitions[0].offset_bytes &&
      extent.value().length_bytes==
          scratch.reviewed_target.partitions[0].length_bytes,
      "ESP must match the reviewed target GPT role");
  DWORD serial{};wchar_t fs[32]{};
  check(GetVolumeInformationW(esp_root.c_str(),nullptr,0,&serial,nullptr,
      nullptr,fs,32) && serial && std::wstring_view(fs)==L"FAT32",
      "Exact FAT32 ESP required");
  bootrepair::WindowsTargetRecoveryBcdWorkCopyRequest request;
  GUID tx{};
  check(SUCCEEDED(CoCreateGuid(&tx)) && !IsEqualGUID(tx,GUID_NULL),
      "Fresh transaction ID required");
  std::memcpy(request.transaction_id.data(),&tx,sizeof(tx));
  request.scratch=std::move(scratch);
  request.target={guard.expected,
      {esp_root,{extent.value().disk_number,extent.value().offset_bytes,
       extent.value().length_bytes,L"FAT32"},serial,
       L"EFI\\Microsoft\\Boot"}};
  auto copy=bootrepair::prepare_windows_target_recovery_bcd_work_copy(
      request,guard);
  if(!copy)std::wcerr<<L"WORK_PHASE="<<copy.error().operation<<
      L" CODE="<<copy.error().native_code<<L'\n';
  check(static_cast<bool>(copy),"Target Recovery to ESP private work copy");
  auto source=bootrepair::open_windows_target_recovery_bcd_scratch_members(
      request.scratch,guard);
  check(static_cast<bool>(source),"Independent retained Recovery readback");
  for(std::size_t i=0;i<4U;++i){
    check(copy.value()->copied_members()[i] && source.value()->members()[i] &&
        copy.value()->copied_members()[i]->identity.length==
            source.value()->members()[i]->identity.length &&
        copy.value()->copied_members()[i]->sha256==
            source.value()->members()[i]->sha256,
        "Every private ESP role must match its Recovery source bytes");
  }
  auto bcd=copy.value()->bcd_snapshot();
  check(bcd && bcd.value().size()==20480U &&
      static_cast<bool>(copy.value()->revalidate()),
      "Copied private BCD must remain sealed under the target guard");
  std::wcout<<L"WORK_DIRECTORY="<<copy.value()->work_directory()<<L'\n';
  guard.deny=true;
  check(!copy.value()->revalidate(),"Guard loss invalidates private copy");
  guard.deny=false;
  copy.value().reset();
  source.value().reset();
  auto wrong=request;
  wrong.target.directory.location.starting_offset+=512U;
  check(!bootrepair::prepare_windows_target_recovery_bcd_work_copy(
      wrong,guard),"Foreign ESP extent must refuse before private creation");
  std::cout<<"PASS_TARGET_RECOVERY_TO_ESP_PRIVATE_WORK_COPY\n";
}

bootrepair::WindowsEspBcdStoreMembersRequest reviewed_target(
    ExactTargetGuard& guard, const wchar_t* reviewed_volume = nullptr) {
  check(std::filesystem::exists(L"C:\\Y-TEC-Test\\esp-bcd-hold-v1310-fixture.json"),
        "Owned isolated guest fixture required");
  wchar_t name[64]{};
  if (!reviewed_volume) {
    check(GetVolumeNameForVolumeMountPointW(L"T:\\", name, 64),
          "Reviewed T volume GUID required");
  }
  std::wstring volume_name(reviewed_volume ? reviewed_volume : name);
  if (reviewed_volume && volume_name.ends_with(L"}")) volume_name += L"\\";
  check(volume_name.size() == 49 &&
        volume_name.starts_with(L"\\\\?\\Volume{") && volume_name.ends_with(L"}\\"),
        "Exact Volume GUID root required");
  check(GetFileAttributesW((volume_name+L"ytec-esp-bcd-hold-v1310-owned.txt").c_str())
        != INVALID_FILE_ATTRIBUTES,"Owned target marker at exact volume required");
  auto device=volume_name;
  device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
  check(static_cast<bool>(volume), "Open reviewed synthetic volume");
  std::array<std::byte, 1024> buffer{};
  DWORD bytes{};
  check(DeviceIoControl(volume.get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr, 0, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr),
      "Query exact synthetic volume extent");
  auto extent = diskmodel::decode_single_physical_volume_extent(
      std::span(buffer).first(bytes));
  check(static_cast<bool>(extent), "One physical target extent required");
  auto inventory = diskmodel::make_windows_disk_inventory_provider();
  auto report = inventory->enumerate();
  check(static_cast<bool>(report), "Read-only target inventory");
  bool matched = false;
  for (const auto& disk : report.value().disks) {
    if (disk.disk_number != extent.value().disk_number) continue;
    check(!matched && disk.model == L"VMware Virtual SATA Hard Drive" &&
          disk.size_bytes == 256ULL * 1024 * 1024 &&
          disk.partition_style == diskmodel::PartitionStyle::gpt &&
          !disk.is_system_disk && disk.offline == false &&
          disk.read_only == false && disk.removable == false &&
          !disk.serial_suffix.empty(), "Exact VMware synthetic target required");
    auto stable = diskmodel::make_stable_disk_identity(disk, false);
    check(static_cast<bool>(stable), "Stable target identity required");
    guard.expected = stable.take_value();
    matched = true;
  }
  check(matched && static_cast<bool>(guard.revalidate_target()),
        "Target must remain independently reidentified");
  DWORD volume_serial{};
  const BOOL serial_ok = GetVolumeInformationW(volume_name.c_str(), nullptr, 0,
      &volume_serial, nullptr, nullptr, nullptr, 0);
  if (!serial_ok) std::wcerr << L"VOLUME_SERIAL_CODE=" << GetLastError() << L'\n';
  check(serial_ok && volume_serial != 0,
      "FAT32 volume serial required");
  bootrepair::WindowsEspBcdStoreMembersRequest request;
  request.target = guard.expected;
  request.directory = {volume_name,
      {extent.value().disk_number, extent.value().offset_bytes,
       extent.value().length_bytes, L"FAT32"},
      volume_serial, L"EFI\\Microsoft\\Boot"};
  return request;
}

void owned_bcdboot_scratch_trial(std::wstring root,bool edit_characterization=false) {
  check(std::filesystem::exists(L"C:\\Y-TEC-Test\\esp-bcdboot-scratch-v1310.json"),
        "Owned BCDBoot scratch fixture required");
  if(root.ends_with(L"}"))root+=L"\\";
  check(root.size()==49 && root.starts_with(L"\\\\?\\Volume{") &&
        root.ends_with(L"}\\"),"Exact scratch Volume GUID root required");
  auto device=root;device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open exact scratch volume");
  std::array<std::byte,1024> buffer{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr),
      "Read scratch physical extent");
  auto extent=diskmodel::decode_single_physical_volume_extent(std::span(buffer).first(n));
  check(static_cast<bool>(extent),"Single scratch extent required");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto report=inventory->enumerate();check(static_cast<bool>(report),"Scratch inventory required");
  ExactTargetGuard guard;bool matched=false;
  for(const auto& disk:report.value().disks)if(disk.disk_number==extent.value().disk_number){
    check(!matched && disk.size_bytes==256ULL*1024*1024 &&
        disk.partition_style==diskmodel::PartitionStyle::gpt &&
        disk.partitions.size()==2 &&
        _wcsicmp(disk.partitions[0].type.c_str(),
            L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}")==0 &&
        disk.partitions[0].offset_bytes==17408 &&
        disk.partitions[0].size_bytes==16759808 &&
        _wcsicmp(disk.partitions[1].type.c_str(),
            L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}")==0 &&
        disk.partitions[1].offset_bytes==extent.value().offset_bytes &&
        disk.partitions[1].size_bytes==extent.value().length_bytes &&
        !disk.is_system_disk && disk.offline==false &&
        disk.read_only==false && disk.removable==false,
        "Exact owned scratch GPT basic-data partition required");
    auto stable=diskmodel::make_stable_disk_identity(disk,false);
    check(static_cast<bool>(stable),"Stable scratch identity required");
    guard.expected=stable.take_value();matched=true;
  }
  check(matched && static_cast<bool>(guard.revalidate_target()),
      "Independently reidentified scratch disk required");
  DWORD serial{};wchar_t fs[32]{};
  check(GetVolumeInformationW(root.c_str(),nullptr,0,&serial,nullptr,nullptr,
      fs,32) && serial && std::wstring_view(fs)==L"FAT32",
      "Exact FAT32 scratch volume required");
  bootrepair::WindowsEspBcdStoreMembersRequest request;
  request.target=guard.expected;
  request.directory={root,{extent.value().disk_number,extent.value().offset_bytes,
      extent.value().length_bytes,L"FAT32"},serial,L"EFI\\Microsoft\\Boot"};
  check(!bootrepair::open_windows_esp_bcd_store_members(request,guard),
      "Basic-data scratch must not be treated as target ESP");
  auto held=bootrepair::open_windows_fat32_bcd_scratch_members(request,guard);
  check(static_cast<bool>(held),"Owned BCDBoot scratch BCD/LOG must be held");
  const auto& files=held.value()->members();
  check(files[0] && files[0]->identity.length==20480 &&
      files[1] && files[1]->identity.length==32768 &&
      files[2] && files[2]->identity.length==0 &&
      files[3] && files[3]->identity.length==0,
      "Exact BCDBoot scratch four-role lengths required");
  const auto bcd_path=root+L"EFI\\Microsoft\\Boot\\BCD";
  UniqueHandle independent(CreateFileW(bcd_path.c_str(),GENERIC_READ,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(static_cast<bool>(independent),"Independent scratch BCD read handle required");
  std::vector<std::byte> expected(20480U);DWORD read{};
  check(ReadFile(independent.get(),expected.data(),static_cast<DWORD>(expected.size()),
      &read,nullptr) && read==expected.size(),"Independent scratch BCD bytes required");
  for(unsigned i=0;i<32U;++i){
    const auto snapshot=held.value()->bcd_snapshot();
    check(snapshot&&snapshot.value()==expected,
        "Held scratch BCD snapshot must equal independent exact-path bytes");
  }
  check(static_cast<bool>(held.value()->revalidate()),
      "Held scratch BCD/LOG and physical partition must revalidate");
  guard.deny=true;
  check(!held.value()->revalidate(),"Scratch guard loss must refuse");
  check(!held.value()->bcd_snapshot(),"Scratch guard loss must refuse snapshot bytes");
  guard.deny=false;
  held.value().reset();
  auto wrong=request;wrong.directory.location.starting_offset+=512;
  check(!bootrepair::open_windows_fat32_bcd_scratch_members(wrong,guard),
      "Foreign scratch extent must refuse");
  wrong=request;++wrong.directory.volume_serial_number;
  check(!bootrepair::open_windows_fat32_bcd_scratch_members(wrong,guard),
      "Foreign scratch FAT32 serial must refuse");
  if(edit_characterization){
    auto source=bootrepair::open_windows_fat32_bcd_scratch_members(request,guard);
    check(static_cast<bool>(source),"Owned immutable scratch input required");
    const auto parent=root+L"EFI\\Microsoft\\Boot";
    const auto private_dir=parent+L"\\.ytec-held-bcdedit-v1310-r1";
    check(GetFileAttributesW(private_dir.c_str())==INVALID_FILE_ATTRIBUTES &&
        GetLastError()==ERROR_FILE_NOT_FOUND,"Fresh private BCDEdit stage required");
    check(CreateDirectoryW(private_dir.c_str(),nullptr)!=FALSE,
        "Create private BCDEdit stage without replacing prior evidence");
    for(const auto* name:{L"BCD",L"BCD.LOG",L"BCD.LOG1",L"BCD.LOG2"}){
      const auto from=parent+L"\\"+name,to=private_dir+L"\\"+name;
      check(CopyFileW(from.c_str(),to.c_str(),TRUE)!=FALSE,
          "Copy each held scratch role only to a new private name");
    }
    const auto stage=private_dir+L"\\BCD";
    UniqueHandle continuity(CreateFileW(stage.c_str(),FILE_READ_ATTRIBUTES|SYNCHRONIZE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(continuity),"Private BCD metadata continuity hold required");
    BY_HANDLE_FILE_INFORMATION before{};
    check(GetFileInformationByHandle(continuity.get(),&before)!=FALSE,
        "Read private BCD identity before BCDEdit");
    UniqueHandle prior_bytes(CreateFileW(stage.c_str(),GENERIC_READ,FILE_SHARE_READ|
        FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(prior_bytes),"Independent private BCD before image required");
    auto prior_hash=bootrepair::detail::metadata_file_sha256(prior_bytes.get(),
        (static_cast<std::uint64_t>(before.nFileSizeHigh)<<32U)|before.nFileSizeLow);
    check(static_cast<bool>(prior_hash),"Private BCD before hash required");
    prior_bytes.reset();
    wchar_t system[MAX_PATH]{};
    const UINT system_size=GetSystemDirectoryW(system,MAX_PATH);
    check(system_size>0U&&system_size<MAX_PATH,"Guest System32 required");
    const std::wstring system_dir(system,system_size),exe=system_dir+L"\\bcdedit.exe";
    auto trust=bootrepair::make_windows_authenticode_verifier();
    check(trust && static_cast<bool>(trust->verify_microsoft_signed(exe)),
        "Current System32 BCDEdit must be Microsoft signed");
    auto runner=bootrepair::make_windows_servicing_process_runner();
    check(static_cast<bool>(runner) && static_cast<bool>(source.value()->revalidate()) &&
        static_cast<bool>(guard.revalidate_target()),"Guarded pre-child stage required");
    const auto child=runner->run(exe,{L"/store",stage,L"/set",L"{bootmgr}",
        L"timeout",L"17"},system_dir);
    check(child && child.value().exit_code==0U,
        "Held private FAT32 BCD must accept signed fixed BCDEdit command");
    BY_HANDLE_FILE_INFORMATION after{};
    check(GetFileInformationByHandle(continuity.get(),&after)!=FALSE &&
        before.dwVolumeSerialNumber==after.dwVolumeSerialNumber &&
        before.nFileIndexHigh==after.nFileIndexHigh &&
        before.nFileIndexLow==after.nFileIndexLow,
        "Signed BCDEdit must preserve the continuously held private BCD object");
    UniqueHandle final_bytes(CreateFileW(stage.c_str(),GENERIC_READ,FILE_SHARE_READ|
        FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(final_bytes),"Independent private BCD after image required");
    auto final_hash=bootrepair::detail::metadata_file_sha256(final_bytes.get(),
        (static_cast<std::uint64_t>(after.nFileSizeHigh)<<32U)|after.nFileSizeLow);
    check(final_hash && final_hash.value()!=prior_hash.value() &&
        static_cast<bool>(source.value()->revalidate()) &&
        static_cast<bool>(guard.revalidate_target()),
        "Private BCD must change while the held scratch original stays immutable");
    std::cout<<"PASS_HELD_PRIVATE_FAT32_BCDEDIT\n";
    return;
  }
  std::cout<<"PASS_OWNED_BCDBOOT_SCRATCH_FOUR_ROLE_HOLD\n";
}

void private_fat32_no_replace_rename(
    const bootrepair::WindowsEspBcdStoreMembersRequest& request,
    ExactTargetGuard& guard) {
  const std::wstring parent_path=request.directory.volume_name+
      L"EFI\\Microsoft\\Boot\\.ytec-fat32-rename-v1310";
  check(GetFileAttributesW(parent_path.c_str())==INVALID_FILE_ATTRIBUTES &&
      GetLastError()==ERROR_FILE_NOT_FOUND,
      "Fresh private FAT32 directory required");
  check(static_cast<bool>(guard.revalidate_target()),"Guard before private directory creation");
  check(CreateDirectoryW(parent_path.c_str(),nullptr)!=FALSE,
      "Create only the private synthetic directory");
  const auto source_path=parent_path+L"\\source.bin";
  const auto occupied_path=parent_path+L"\\occupied.bin";
  const auto moved_path=parent_path+L"\\moved.bin";
  const std::array<std::byte,8> source_bytes{
      std::byte{0x10},std::byte{0x21},std::byte{0x32},std::byte{0x43},
      std::byte{0x54},std::byte{0x65},std::byte{0x76},std::byte{0x87}};
  const std::array<std::byte,8> occupied_bytes{
      std::byte{0x91},std::byte{0x82},std::byte{0x73},std::byte{0x64},
      std::byte{0x55},std::byte{0x46},std::byte{0x37},std::byte{0x28}};
  auto create_exact=[&](const std::wstring& path,const std::array<std::byte,8>& bytes,
                        DWORD access) {
    UniqueHandle file(CreateFileW(path.c_str(),access,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(file),"Create only one new private synthetic file");
    DWORD written{};
    check(WriteFile(file.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)!=FALSE &&
        written==bytes.size() && FlushFileBuffers(file.get())!=FALSE,
        "Write and flush private synthetic bytes");
    return file;
  };
  auto source=create_exact(source_path,source_bytes,
      GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE);
  auto occupied=create_exact(occupied_path,occupied_bytes,GENERIC_READ|GENERIC_WRITE);
  occupied.reset();
  UniqueHandle parent(CreateFileW(parent_path.c_str(),
      FILE_READ_ATTRIBUTES|FILE_TRAVERSE|FILE_ADD_FILE|SYNCHRONIZE,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(static_cast<bool>(parent),"Hold the private destination directory");
  auto path_of=[&](HANDLE file){
    std::array<wchar_t,512> buffer{};
    const DWORD length=GetFinalPathNameByHandleW(file,buffer.data(),
        static_cast<DWORD>(buffer.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_GUID);
    check(length>0 && length<buffer.size(),"Read held FAT32 file path");
    return std::wstring(buffer.data(),length);
  };
  auto read_exact=[&](const std::wstring& path){
    UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(file),"Open exact private readback object");
    std::array<std::byte,8> bytes{};DWORD n{};
    check(ReadFile(file.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr)!=FALSE &&
        n==bytes.size(),"Read exact private bytes");
    return bytes;
  };
  check(static_cast<bool>(guard.revalidate_target()),"Guard before collision attempt");
  const auto collision=bootrepair::detail::metadata_rename_no_replace(
      source.get(),parent.get(),L"occupied.bin");
  check(!collision,"An existing FAT32 name must not be replaced");
  check(_wcsicmp(path_of(source.get()).c_str(),source_path.c_str())==0 &&
      read_exact(source_path)==source_bytes &&
      read_exact(occupied_path)==occupied_bytes,
      "Collision must leave both private objects unchanged");
  check(static_cast<bool>(guard.revalidate_target()),"Guard before successful rename");
  const auto moved=bootrepair::detail::metadata_rename_no_replace(
      source.get(),parent.get(),L"moved.bin");
  check(static_cast<bool>(moved),"Held FAT32 no-replace rename must succeed");
  check(_wcsicmp(path_of(source.get()).c_str(),moved_path.c_str())==0 &&
      GetFileAttributesW(source_path.c_str())==INVALID_FILE_ATTRIBUTES &&
      GetLastError()==ERROR_FILE_NOT_FOUND &&
      read_exact(moved_path)==source_bytes &&
      read_exact(occupied_path)==occupied_bytes,
      "Held handle and independent readback must identify the moved object");
  check(static_cast<bool>(guard.revalidate_target()),"Guard after private rename");
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  try {
    if(argc==4 && std::wstring_view(argv[1])==L"--target-recovery-work-copy"){
      target_recovery_work_copy_trial(argv[2],argv[3]);return 0;
    }
    if(argc==3 && std::wstring_view(argv[1])==L"--target-recovery-readonly"){
      target_recovery_scratch_readonly_trial(argv[2]);return 0;
    }
    if(argc==3 && std::wstring_view(argv[1])==L"--scratch-owned") {
      owned_bcdboot_scratch_trial(argv[2]);return 0;
    }
    if(argc==3 && std::wstring_view(argv[1])==L"--scratch-owned-edit-characterization") {
      owned_bcdboot_scratch_trial(argv[2],true);return 0;
    }
    ExactTargetGuard guard;
    const bool rename_trial = argc == 3 &&
        std::wstring_view(argv[1]) == L"--private-rename-trial";
    const auto request = reviewed_target(guard, rename_trial ? argv[2] : nullptr);
    if (rename_trial) {
      private_fat32_no_replace_rename(request,guard);
      std::cout << "PASS_PRIVATE_FAT32_NO_REPLACE_RENAME\n";
      return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--expect-non-esp-refusal") {
      check(!bootrepair::open_windows_esp_bcd_store_members(request, guard),
          "A FAT32 GPT basic-data partition must not pass as an ESP");
      std::cout << "PASS_NON_ESP_GPT_FAT32_REFUSAL\n";
      return 0;
    }
    check(argc == 1, "Only the reviewed native fixture mode is allowed");
    auto held = bootrepair::open_windows_esp_bcd_store_members(request, guard);
    if (!held) {
      std::wcerr << L"OPEN_PHASE=" << held.error().operation
                 << L" CODE=" << held.error().native_code << L'\n';
    }
    check(static_cast<bool>(held), "Native FAT32 BCD/LOG set must open");
    const auto& files = held.value()->members();
    check(files[0] && files[0]->identity.length == 8192 &&
          files[1] && files[1]->identity.length == 0 &&
          files[2] && files[2]->identity.length == 4096 && !files[3],
          "Exact present/empty/absent synthetic member set");
    check(static_cast<bool>(held.value()->revalidate()),
          "Held FAT32 members and absence must remain stable");
    guard.deny = true;
    check(!held.value()->revalidate(), "Guard loss must invalidate the hold");
    guard.deny = false;
    held.value().reset();

    auto wrong = request;
    wrong.directory.location.starting_offset += 512;
    check(!bootrepair::open_windows_esp_bcd_store_members(wrong, guard),
          "Wrong GPT extent must refuse");
    wrong = request;
    ++wrong.directory.volume_serial_number;
    check(!bootrepair::open_windows_esp_bcd_store_members(wrong, guard),
          "Wrong FAT32 serial must refuse");
    wrong = request;
    wrong.directory.relative_directory = L"EFI\\Foreign\\Boot";
    check(!bootrepair::open_windows_esp_bcd_store_members(wrong, guard),
          "Foreign BCD directory must refuse");
    std::cout << "PASS_FAT32_BCD_LOG_HELD_AND_BINDING_REFUSAL\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL_FAT32_BCD_LOG " << error.what() << '\n';
    return 1;
  }
}
