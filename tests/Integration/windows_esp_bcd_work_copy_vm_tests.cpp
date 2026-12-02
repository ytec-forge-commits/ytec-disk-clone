#include "ytec/bootrepair/winre_metadata_windows.h"
#include "ytec/bootrepair/bcdboot.h"
#include "../../src/BootRepair/src/windows_metadata_primitives.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"

#include <Windows.h>
#include <winioctl.h>
#include <objbase.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace ytec;
using clonecore::UniqueHandle;
void check(bool valid,const char* message){if(!valid)throw std::runtime_error(message);}
bool same(std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&
    _wcsnicmp(a.data(),b.data(),a.size())==0;}
std::wstring root_of(std::wstring root);
bootrepair::BcdDeviceGuid gpt_bytes(const std::wstring& text){
  GUID parsed{};
  check(text.size()==38U&&SUCCEEDED(CLSIDFromString(text.c_str(),&parsed))&&
      !IsEqualGUID(parsed,GUID_NULL),"Canonical GPT GUID required");
  bootrepair::BcdDeviceGuid bytes{};
  static_assert(sizeof(parsed)==sizeof(bytes));
  std::memcpy(bytes.data(),&parsed,sizeof(parsed));
  return bytes;
}
std::wstring native_volume(std::wstring root){
  root=root_of(std::move(root));
  const auto name=root.substr(4U,root.size()-5U);
  std::array<wchar_t,512> buffer{};
  const auto count=QueryDosDeviceW(name.c_str(),buffer.data(),
      static_cast<DWORD>(buffer.size()));
  check(count>0U&&count<buffer.size(),"Exact native volume name required");
  const std::wstring result(buffer.data());
  check(result.starts_with(L"\\Device\\HarddiskVolume")&&
      result.size()>22U,"Canonical native volume required");
  return result;
}
std::wstring root_of(std::wstring root){
  if(root.ends_with(L"}"))root+=L"\\";
  check(root.size()==49U&&root.starts_with(L"\\\\?\\Volume{")&&
      root.ends_with(L"}\\"),"Exact Volume GUID root required");
  return root;
}
class Guard final:public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::StableDiskIdentity expected;
  std::uint64_t size{};
  std::size_t partitions{};
  bool deny{};
  clonecore::Status revalidate_target() override {
    if(deny)return clonecore::Status::failure({.code=clonecore::ErrorCode::identity_mismatch,
        .native_code=ERROR_DEVICE_NOT_CONNECTED,.operation=L"Synthetic guard loss"});
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto found=diskmodel::reidentify_read_only_physical_disk(expected,*inventory);
    if(!found)return clonecore::Status::failure(found.error());
    const auto& disk=found.value().observed;
    check(disk.disk_number==expected.disk_number&&disk.size_bytes==size&&
        disk.model==L"VMware Virtual SATA Hard Drive"&&
        disk.partition_style==diskmodel::PartitionStyle::gpt&&
        disk.partitions.size()==partitions&&!disk.is_system_disk&&
        disk.offline==false&&disk.read_only==false&&disk.removable==false,
        "Exact online synthetic GPT disk required");
    return clonecore::success_status();
  }
};
bootrepair::WindowsEspBcdStoreMembersRequest reviewed(
    std::wstring root,Guard& guard,std::uint64_t size,std::size_t partition_count,
    std::wstring_view required_type,std::wstring_view marker,
    std::wstring_view required_label=L"YTEC-BCDST"){
  root=root_of(std::move(root));
  if(!marker.empty())check(std::filesystem::exists(root+std::wstring(marker)),
      "Owned marker required");
  auto device=root;device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open exact synthetic volume");
  std::array<std::byte,1024> buffer{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr),
      "Query exact synthetic volume extent");
  auto extent=diskmodel::decode_single_physical_volume_extent(std::span(buffer).first(n));
  check(static_cast<bool>(extent),"Single synthetic extent required");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto report=inventory->enumerate();check(static_cast<bool>(report),"Disk inventory required");
  bool matched=false;
  for(const auto& disk:report.value().disks)if(disk.disk_number==extent.value().disk_number){
    check(!matched&&disk.size_bytes==size&&disk.partitions.size()==partition_count&&
        disk.partition_style==diskmodel::PartitionStyle::gpt&&
        !disk.is_system_disk&&disk.offline==false&&disk.read_only==false&&
        disk.removable==false,"Exact synthetic disk required");
    std::size_t role_matches{};
    for(const auto& part:disk.partitions)if(
        part.offset_bytes==extent.value().offset_bytes&&
        part.size_bytes==extent.value().length_bytes&&
        same(part.type,required_type))++role_matches;
    check(role_matches==1U,"Exact GPT partition role required");
    auto stable=diskmodel::make_stable_disk_identity(disk,false);
    check(static_cast<bool>(stable),"Stable disk identity required");
    guard.expected=stable.take_value();guard.size=size;
    guard.partitions=partition_count;matched=true;
  }
  check(matched&&static_cast<bool>(guard.revalidate_target()),
      "Independent disk reidentification required");
  DWORD serial{};wchar_t fs[32]{},label[64]{};
  check(GetVolumeInformationW(root.c_str(),label,64,&serial,nullptr,nullptr,
      fs,32)&&serial&&same(fs,L"FAT32"),"Exact FAT32 volume required");
  if(!required_label.empty())check(same(label,required_label),
      "Reviewed synthetic volume label required");
  return {guard.expected,{root,{extent.value().disk_number,
      extent.value().offset_bytes,extent.value().length_bytes,L"FAT32"},
      serial,L"EFI\\Microsoft\\Boot"}};
}
bootrepair::WinReMetadataDirectoryBinding ntfs_root(std::wstring root,
    const Guard& guard,std::uint64_t offset,std::uint64_t length){
  root=root_of(std::move(root));
  DWORD serial{};wchar_t fs[32]{};
  check(GetVolumeInformationW(root.c_str(),nullptr,0U,&serial,nullptr,nullptr,
      fs,32U)&&serial&&same(fs,L"NTFS"),"Exact synthetic NTFS root required");
  UniqueHandle directory(CreateFileW(root.c_str(),FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(static_cast<bool>(directory),"Open exact synthetic NTFS root");
  FILE_ID_INFO id{};
  check(GetFileInformationByHandleEx(directory.get(),FileIdInfo,&id,sizeof(id))&&
      id.VolumeSerialNumber!=0U,"Full NTFS volume identity required");
  return {root,{guard.expected.disk_number,offset,length,L"NTFS"},
      id.VolumeSerialNumber,L""};
}
bootrepair::WinReMetadataFile review_recovery_file(
    const std::wstring& path,std::uint64_t limit){
  UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
  check(static_cast<bool>(file),"Existing target recovery input required");
  auto identity=bootrepair::detail::metadata_file_identity(file.get());
  check(identity&&identity.value().length>0U&&identity.value().length<=limit,
      "Bounded target recovery input required");
  auto hash=bootrepair::detail::metadata_file_sha256(
      file.get(),identity.value().length);
  check(static_cast<bool>(hash),"Hash exact target recovery input");
  return {identity.take_value(),hash.take_value()};
}
class SyntheticSourceFiles final:public bootrepair::ICloneSourceWinReSnapshot {
 public:
  SyntheticSourceFiles(std::array<bootrepair::WinReMetadataFile,3> files,
      std::vector<std::byte> xml):files_(std::move(files)),xml_(std::move(xml)){}
  const std::array<bootrepair::WinReMetadataFile,3>& files() const noexcept override{
    return files_;}
  std::span<const std::byte> xml_snapshot() const noexcept override{return xml_;}
  clonecore::Status revalidate() override{return clonecore::success_status();}
 private:
  std::array<bootrepair::WinReMetadataFile,3> files_;
  std::vector<std::byte> xml_;
};
void trial(std::wstring scratch_root,std::wstring target_root,bool private_edit,
    std::wstring windows_root={},std::wstring recovery_root={}){
  const bool target_roles=!windows_root.empty() || !recovery_root.empty();
  check(!target_roles || (!windows_root.empty() && !recovery_root.empty()),
      "Both target role roots must be supplied together");
  check(std::filesystem::exists(L"C:\\Y-TEC-Test\\esp-bcdboot-scratch-v1310.json")&&
      std::filesystem::exists(L"C:\\Y-TEC-Test\\esp-journal-gpt-inspect-v1310.json"),
      "Prior synthetic fixtures required");
  Guard scratch_guard,target_guard;
  auto scratch=reviewed(std::move(scratch_root),scratch_guard,256ULL*1024*1024,2U,
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",L"");
  auto target=reviewed(std::move(target_root),target_guard,512ULL*1024*1024,4U,
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"ytec-esp-journal-gpt-v1310-owned.txt",L"");
  check(scratch.target.disk_number!=target.target.disk_number&&
      !same(scratch.directory.volume_name,target.directory.volume_name),
      "Separate synthetic physical disks required");
  auto prior=bootrepair::open_windows_esp_bcd_store_members(target,target_guard);
  check(static_cast<bool>(prior),"Existing target live BCD hold required");
  auto source=bootrepair::open_windows_fat32_bcd_scratch_members(scratch,scratch_guard);
  check(static_cast<bool>(source),"Owned scratch four-role hold required");
  bootrepair::WindowsEspBcdWorkCopyRequest request;
  request.transaction_id[0]=target_roles?std::byte{0xa1}:
      (private_edit?std::byte{0x9f}:std::byte{0x9d});
  request.scratch=scratch;request.target=target;
  auto wrong=request;wrong.target=wrong.scratch;
  check(!bootrepair::prepare_windows_esp_bcd_work_copy(wrong,scratch_guard,
      scratch_guard),"Same physical disk must refuse before any private write");
  auto work=bootrepair::prepare_windows_esp_bcd_work_copy(request,scratch_guard,
      target_guard);
  check(static_cast<bool>(work),"Four roles must copy directly to target ESP work");
  const auto& owned=work.value()->reviewed_request();
  check(owned.transaction_id==request.transaction_id &&
      owned.scratch.target.disk_number==scratch.target.disk_number &&
      owned.target.target.disk_number==target.target.disk_number &&
      same(owned.scratch.directory.volume_name,scratch.directory.volume_name) &&
      same(owned.target.directory.volume_name,target.directory.volume_name),
      "Private edit handoff must retain its exact scratch and target request");
  auto snapshot=work.value()->bcd_snapshot();
  check(snapshot&&snapshot.value().size()==
      work.value()->copied_members()[0]->identity.length,
      "Held private BCD snapshot must match its reviewed length");
  for(std::size_t repeat=0;repeat<32U;++repeat){
    auto again=work.value()->bcd_snapshot();
    check(again&&again.value()==snapshot.value(),
        "Repeated held BCD hashing must preserve identical bytes");
  }
  const auto& copied=work.value()->copied_members();
  const auto& originals=source.value()->members();
  const std::array<std::wstring_view,4> names{L"BCD",L"BCD.LOG",L"BCD.LOG1",L"BCD.LOG2"};
  for(std::size_t i=0;i<4U;++i){
    check(originals[i]&&copied[i]&&
        copied[i]->identity.length==originals[i]->identity.length&&
        copied[i]->sha256==originals[i]->sha256,
        "Each copied role must match its held scratch source");
    const auto path=work.value()->work_directory()+L"\\"+std::wstring(names[i]);
    UniqueHandle independent(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(independent),"Independent target work lookup required");
    auto digest=bootrepair::detail::metadata_file_sha256(independent.get(),
        copied[i]->identity.length);
    check(digest&&digest.value()==originals[i]->sha256,
        "Independent target work bytes must match scratch");
    if(i==0U){
      std::vector<std::byte> reread(snapshot.value().size());
      LARGE_INTEGER zero{};
      check(SetFilePointerEx(independent.get(),zero,nullptr,FILE_BEGIN),
          "Independent BCD readback must begin at byte zero");
      DWORD n{};
      check(ReadFile(independent.get(),reread.data(),
          static_cast<DWORD>(reread.size()),&n,nullptr)&&n==reread.size()&&
          reread==snapshot.value(),
          "Held private BCD snapshot must equal independent namespace readback");
    }
  }
  check(static_cast<bool>(work.value()->revalidate())&&
      static_cast<bool>(prior.value()->revalidate())&&
      static_cast<bool>(source.value()->revalidate()),
      "Work, target live and scratch holds must remain valid");
  check(!bootrepair::prepare_windows_esp_bcd_work_copy(request,scratch_guard,
      target_guard),"Existing private directory must never be adopted or overwritten");
  check(static_cast<bool>(work.value()->revalidate()),
      "Collision refusal must preserve the held work copy");
  auto denied=request;denied.transaction_id[0]=target_roles?
      std::byte{0xa2}:(private_edit?std::byte{0xa0}:std::byte{0x9e});
  target_guard.deny=true;
  check(!bootrepair::prepare_windows_esp_bcd_work_copy(denied,scratch_guard,
      target_guard),"Target guard loss must refuse before creating work");
  target_guard.deny=false;
  auto denied_path=work.value()->work_directory();
  const auto tx_position=denied_path.find(target_roles?L".ytec-esp-a1":
      (private_edit?L".ytec-esp-9f":L".ytec-esp-9d"));
  check(tx_position!=std::wstring::npos,"Owned transaction path required");
  denied_path.replace(tx_position+10U,2U,target_roles?L"a2":
      (private_edit?L"a0":L"9e"));
  check(!std::filesystem::exists(denied_path),
      "Denied target must leave no new work directory");
  target_guard.deny=true;
  check(!work.value()->revalidate(),"Target guard loss must refuse work");
  check(!work.value()->bcd_snapshot(),"Target guard loss must refuse BCD snapshot");
  target_guard.deny=false;
  scratch_guard.deny=true;
  check(!work.value()->revalidate(),"Scratch guard loss must refuse work");
  check(!work.value()->bcd_snapshot(),"Scratch guard loss must refuse BCD snapshot");
  scratch_guard.deny=false;
  auto edit=bootrepair::begin_windows_esp_bcd_private_edit(
      work.take_value(),target_guard);
  check(static_cast<bool>(edit) && static_cast<bool>(edit.value()->revalidate()),
      "Owned four-role copy must transfer to a fresh private edit directory");
  for(std::size_t i=0;i<4U;++i){
    check(edit.value()->original_members()[i] && originals[i] &&
        edit.value()->original_members()[i]->sha256==originals[i]->sha256,
        "Every private edit preimage must equal the held scratch member");
  }
  if(target_roles){
    const auto windows=ntfs_root(std::move(windows_root),target_guard,
        285212672ULL,134217728ULL);
    const auto recovery=ntfs_root(std::move(recovery_root),target_guard,
        419430400ULL,67108864ULL);
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto observed=diskmodel::reidentify_read_only_physical_disk(
        target_guard.expected,*inventory);
    check(static_cast<bool>(observed),"Reviewed target GPT required");
    auto binding=bootrepair::build_esp_bcd_xml_target_binding(
        target_guard.expected,observed.value().observed,
        {16777216ULL,285212672ULL,419430400ULL});
    check(static_cast<bool>(binding),"Reviewed target ESP/Windows/Recovery roles required");
    auto foreign=binding.value();foreign.partitions[2].partition_guid[0]^=std::byte{1};
    check(!edit.value()->bind_target_roles({windows,recovery},foreign),
        "A changed recovery GUID must refuse before roles are bound");
    check(static_cast<bool>(edit.value()->revalidate()),
        "Rejected foreign binding must preserve the private edit preimage");
    auto roles=edit.value()->bind_target_roles({windows,recovery},binding.value());
    if(!roles)std::wcerr<<L"TARGET_ROLE_BIND_ERROR native="<<roles.error().native_code
        <<L" operation="<<roles.error().operation<<L"\n";
    check(roles && roles.value().target.disk_guid==binding.value().disk_guid &&
        roles.value().native_volumes[0]!=roles.value().native_volumes[1] &&
        roles.value().native_volumes[1]!=roles.value().native_volumes[2],
        "Held ESP/Windows/Recovery volumes must bind one GPT target");
    check(!edit.value()->bind_target_roles({windows,recovery},binding.value()),
        "Already bound target roles must not rebind");
  }
  target_guard.deny=true;
  check(!edit.value()->revalidate(),"Lost target guard must invalidate private edit ownership");
  target_guard.deny=false;
  check(static_cast<bool>(edit.value()->revalidate()),
      "Private edit preimage must remain valid after guard restoration");
  std::cout<<(target_roles?"PASS_OWNED_FAT32_ESP_TARGET_ROLES\n":
      private_edit?"PASS_OWNED_FAT32_ESP_PRIVATE_EDIT_PREIMAGE\n":
      "PASS_DIRECT_FAT32_SCRATCH_TO_ESP_WORK_COPY\n");
}
void trial_product_target_roles(std::wstring scratch_root,std::wstring target_root,
    std::wstring windows_root,std::wstring recovery_root,bool publish){
  Guard scratch_guard,target_guard;
  auto scratch=reviewed(std::move(scratch_root),scratch_guard,256ULL*1024*1024,
      2U,L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",L"",L"YTEC-BC31");
  auto target=reviewed(std::move(target_root),target_guard,
      48ULL*1024*1024*1024,4U,
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",L"",L"");
  check(scratch.target.disk_number!=target.target.disk_number,
      "Scratch and product target must be separate synthetic disks");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto observed=diskmodel::reidentify_read_only_physical_disk(
      target_guard.expected,*inventory);
  check(observed&&same(observed.value().observed.disk_identifier,
      L"{9ec81513-de11-4bc4-a88c-5daf3468a941}"),
      "Exact copied product GPT target required");
  auto prior=bootrepair::open_windows_esp_bcd_store_members(target,target_guard);
  check(static_cast<bool>(prior),"Existing copied target live BCD hold required");
  auto source=bootrepair::open_windows_fat32_bcd_scratch_members(
      scratch,scratch_guard);
  check(static_cast<bool>(source),"Fresh scratch four-role hold required");
  bootrepair::WindowsEspBcdWorkCopyRequest request;
  request.transaction_id[0]=publish?std::byte{0xbd}:std::byte{0xbc};
  request.scratch=scratch;request.target=target;
  auto work=bootrepair::prepare_windows_esp_bcd_work_copy(
      request,scratch_guard,target_guard);
  check(static_cast<bool>(work),"Copied product target must receive private work");
  auto snapshot=work.value()->bcd_snapshot();
  check(snapshot&&snapshot.value().size()==20480U,
      "Held R31 BCD must match observed fresh-scratch length");
  auto edit=bootrepair::begin_windows_esp_bcd_private_edit(
      work.take_value(),target_guard);
  check(edit&&edit.value()->revalidate(),
      "Copied product target must retain a private four-role edit preimage");
  const auto windows=ntfs_root(std::move(windows_root),target_guard,
      525336576ULL,38549848064ULL);
  const auto recovery=ntfs_root(std::move(recovery_root),target_guard,
      39180042240ULL,1073741824ULL);
  auto binding=bootrepair::build_esp_bcd_xml_target_binding(
      target_guard.expected,observed.value().observed,
      {39075184640ULL,525336576ULL,39180042240ULL});
  check(static_cast<bool>(binding),"Exact ESP/Windows/Recovery GPT roles required");
  auto wrong=binding.value();wrong.partitions[0]=wrong.partitions[2];
  check(!edit.value()->bind_target_roles({windows,recovery},wrong),
      "Recovery partition may not masquerade as the target ESP");
  check(edit.value()->revalidate()&&prior.value()->revalidate(),
      "Rejected ESP substitution must preserve private and live holds");
  auto roles=edit.value()->bind_target_roles({windows,recovery},binding.value());
  if(!roles)std::wcerr<<L"PRODUCT_TARGET_ROLE_BIND_ERROR native="
      <<roles.error().native_code<<L" operation="<<roles.error().operation<<L'\n';
  check(roles&&roles.value().target.disk_guid==binding.value().disk_guid&&
      roles.value().native_volumes[0]!=roles.value().native_volumes[1]&&
      roles.value().native_volumes[0]!=roles.value().native_volumes[2]&&
      roles.value().native_volumes[1]!=roles.value().native_volumes[2],
      "Private edit must bind the actual copied product target volumes");
  auto observed_scratch=diskmodel::reidentify_read_only_physical_disk(
      scratch_guard.expected,*inventory);
  check(static_cast<bool>(observed_scratch),
      "Same retained synthetic scratch disk must reidentify");
  const auto& scratch_disk=observed_scratch.value().observed;
  const diskmodel::PartitionInfo* scratch_partition=nullptr;
  for(const auto& part:scratch_disk.partitions){
    if(part.offset_bytes==scratch.directory.location.starting_offset&&
        part.size_bytes==scratch.directory.location.extent_length&&
        same(part.type,L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}")){
      check(!scratch_partition,"One scratch basic partition required");
      scratch_partition=&part;
    }
  }
  if(!scratch_partition)
    throw std::runtime_error("Held scratch FAT32 GPT partition required");
  const bootrepair::UefiWindowsRebindRequest rebind{
      {gpt_bytes(scratch_disk.disk_identifier),
          gpt_bytes(scratch_partition->identifier)},
      {roles.value().target.disk_guid,
          roles.value().target.partitions[1].partition_guid},
      {roles.value().target.disk_guid,
          roles.value().target.partitions[0].partition_guid},
      roles.value().native_volumes[1],roles.value().native_volumes[0]};
  auto plan=bootrepair::build_uefi_windows_rebind_plan(snapshot.value(),rebind);
  check(plan&&plan.value().command_tails.size()==7U&&
      !plan.value().windows_loader_guid.empty()&&
      plan.value().resume_loader_guid.has_value(),
      "Held R31 BCD must plan one physically bound target rebind");
  check(edit.value()->revalidate()&&prior.value()->revalidate(),
      "Actual target role binding must leave live BCD unchanged");
  auto run=bootrepair::prepare_windows_esp_bcd_run_copy(
      edit.take_value(),target_guard);
  check(run&&run.value()->revalidate()&&
      run.value()->target_roles().target.disk_guid==binding.value().disk_guid&&
      run.value()->bcd_snapshot()&&
      run.value()->bcd_snapshot().value()==snapshot.value(),
      "Owned product target must retain a separate private run preimage");
  for(std::size_t i=0;i<4U;++i){
    check(run.value()->copied_members()[i]&&
        run.value()->copied_members()[i]->sha256==
            source.value()->members()[i]->sha256,
        "Private run four-role preimage must match held scratch");
  }
  bootrepair::WindowsEspBcdExecutionRequest execution{
      rebind,L"{6ca01351-5d34-4dd0-8f65-72a3b38c2071}",
      L"{6ca01352-5d34-4dd0-8f65-72a3b38c2071}",
      L"\\Recovery\\WindowsRE"};
  auto trust=bootrepair::make_windows_authenticode_verifier();
  auto runner=bootrepair::make_windows_process_runner(120000U);
  auto prepared=bootrepair::prepare_windows_esp_bcd_edited_store(
      run.take_value(),execution,target_guard,*trust,*runner);
  if(!prepared)std::wcerr<<L"PRODUCT_BCD_EDIT_ERROR native="<<
      prepared.error().native_code<<L" operation="<<
      prepared.error().operation<<L'\n';
  check(prepared&&prepared.value()->revalidate()&&
      prepared.value()->target_roles().target.disk_guid==binding.value().disk_guid&&
      prepared.value()->members()[0]&&prepared.value()->members()[1]&&
      prepared.value()->bcd_snapshot()&&
      prepared.value()->winre_plan().binding.firmware==
          bootrepair::BcdBootFirmware::uefi,
      "Signed private BCD/WinRE edit must seal the actual target graph");
  bootrepair::WindowsWinReRecoveryInputsRequest recovery_request;
  recovery_request.target=target_guard.expected;
  recovery_request.publication_handoff=true;
  recovery_request.directories={windows,recovery};
  recovery_request.directories[0].relative_directory=
      L"Windows\\System32\\Recovery";
  recovery_request.directories[1].relative_directory=
      L"Recovery\\WindowsRE";
  const std::array<std::wstring,3> paths{
      windows.volume_name+L"Windows\\System32\\Recovery\\ReAgent.xml",
      recovery.volume_name+L"Recovery\\WindowsRE\\Winre.wim",
      recovery.volume_name+L"Recovery\\WindowsRE\\boot.sdi"};
  const std::array<std::uint64_t,3> limits{
      64ULL*1024ULL,32ULL*1024ULL*1024ULL*1024ULL,64ULL*1024ULL*1024ULL};
  for(std::size_t i=0;i<paths.size();++i)
    recovery_request.reviewed[i]=review_recovery_file(paths[i],limits[i]);
  auto target_inputs=bootrepair::open_windows_winre_recovery_inputs(
      recovery_request,target_guard);
  check(target_inputs&&target_inputs.value()->revalidate(),
      "Copied target XML/WIM/SDI must have exact native holds");
  bootrepair::CloneSourceWinReSnapshotContent source_content;
  source_content.snapshot_set_id=L"{da5c0011-1111-4111-8111-111111111111}";
  for(std::size_t i=0;i<source_content.files.size();++i)
    source_content.files[i]={recovery_request.reviewed[i].identity.length,
        recovery_request.reviewed[i].sha256};
  const auto xml=target_inputs.value()->xml_snapshot();
  SyntheticSourceFiles synthetic_source(recovery_request.reviewed,
      std::vector<std::byte>(xml.begin(),xml.end()));
  bool source_active=true;
  const bootrepair::CloneSourceSnapshotGuard source_guard=[&source_active] {
    return source_active?clonecore::success_status():clonecore::Status::failure(
        {.code=clonecore::ErrorCode::identity_mismatch,
         .native_code=ERROR_DEVICE_NOT_CONNECTED,
         .operation=L"Synthetic source set expired"});};
  check(!bootrepair::prepare_windows_esp_bcd_xml_from_owned_snapshot(
      *prepared.value(),synthetic_source,source_content,
      L"{da5c0012-1111-4111-8111-111111111111}",source_guard,
      *target_inputs.value(),target_guard),
      "Different source VSS epoch must refuse before XML preparation");
  auto coherent=bootrepair::prepare_windows_esp_bcd_xml_from_owned_snapshot(
      *prepared.value(),synthetic_source,source_content,
      source_content.snapshot_set_id,source_guard,*target_inputs.value(),target_guard);
  if(!coherent)std::wcerr<<L"PRODUCT_XML_PAIR_ERROR native="
      <<coherent.error().native_code<<L" operation="
      <<coherent.error().operation<<L'\n';
  auto final_bcd=prepared.value()->bcd_snapshot();
  check(coherent&&final_bcd&&
      bootrepair::validate_prepared_uefi_bcd_xml_target_binding(
          final_bcd.value(),coherent.value(),prepared.value()->winre_plan(),
          prepared.value()->target_roles().target),
      "Owned target XML and edited BCD must form one coherent target graph");
  auto staged=bootrepair::prepare_windows_esp_bcd_xml_staged_pair(
      prepared.take_value(),target_inputs.take_value(),synthetic_source,
      source_content,source_content.snapshot_set_id,source_guard,target_guard);
  if(!staged)std::wcerr<<L"PRODUCT_FIVE_STAGE_ERROR native="
      <<staged.error().native_code<<L" operation="
      <<staged.error().operation<<L'\n';
  check(staged&&staged.value()->revalidate()&&
      staged.value()->preparation().staged_bcd[0]&&
      staged.value()->preparation().staged_bcd[1]&&
      staged.value()->preparation().staged_bcd[2]&&
      staged.value()->preparation().staged_bcd[3]&&
      staged.value()->preparation().staged_xml.identity.length>0U&&
      prior.value()->revalidate(),
      "Five private target stages must be held without changing live names");
  prior.value().reset();
  auto publication=bootrepair::open_windows_esp_bcd_xml_owned_publication(
      staged.take_value(),target_guard);
  if(!publication)std::wcerr<<L"PRODUCT_PUBLICATION_HANDOFF_ERROR native="
      <<publication.error().native_code<<L" operation="
      <<publication.error().operation<<L'\n';
  if(publication){auto ready=publication.value()->revalidate();
    if(!ready)std::wcerr<<L"PRODUCT_PUBLICATION_READY_ERROR native="
        <<ready.error().native_code<<L" operation="
        <<ready.error().operation<<L'\n';}
  check(publication&&publication.value()->revalidate(),
      "Five roles must cross to source-bound publication handles");
  source_active=false;
  check(!publication.value()->revalidate(),
      "Expired source set must refuse after publication handoff");
  source_active=true;
  target_guard.deny=true;
  check(!publication.value()->revalidate(),
      "Lost target guard must refuse after publication handoff");
  target_guard.deny=false;
  check(static_cast<bool>(publication.value()->revalidate()),
      "Restored owners must preserve the ready five-role session");
  if(publish){
    auto report=publication.value()->publish();
    if(!report)std::wcerr<<L"PRODUCT_PUBLICATION_ERROR native="
        <<report.error().native_code<<L" operation="
        <<report.error().operation<<L'\n';
    if(report){
      const auto& value=report.value();
      std::wcerr<<L"PRODUCT_PUBLICATION_REPORT outcome="
          <<static_cast<unsigned>(value.outcome)
          <<L" prepared="<<value.prepared_record_verified
          <<L" replacement="<<value.replacement_set_verified
          <<L" original="<<value.original_set_verified
          <<L" terminal="<<value.terminal_record_verified
          <<L" revalidations="<<value.target_revalidations<<L'\n';
      if(value.primary_failure)std::wcerr<<L"PRODUCT_PUBLICATION_PRIMARY native="
          <<value.primary_failure->native_code<<L" operation="
          <<value.primary_failure->operation<<L'\n';
      if(value.recovery_failure)std::wcerr<<L"PRODUCT_PUBLICATION_RECOVERY native="
          <<value.recovery_failure->native_code<<L" operation="
          <<value.recovery_failure->operation<<L'\n';
    }
    check(report && report.value().outcome==bootrepair::EspBcdXmlOutcome::committed &&
        report.value().replacement_set_verified &&
        report.value().terminal_record_verified,
        "Owned five-role publication must commit with durable journal");
    check(!publication.value()->publish(),
        "Owned publication cannot be repeated");
    check(static_cast<bool>(publication.value()->revalidate()),
        "Committed five-role publication must retain exact target ownership");
    std::cout<<"PASS_OWNED_PRODUCT_GPT_FIVE_ROLE_COMMIT\n";
    return;
  }
  std::cout<<"PASS_OWNED_PRODUCT_GPT_PUBLICATION_READY\n";
}
void trial_product_template_seed(std::wstring esp_root,
    std::wstring windows_root,std::wstring recovery_root){
  Guard guard;
  auto esp=reviewed(std::move(esp_root),guard,48ULL*1024*1024*1024,4U,
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",L"",L"");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto found=diskmodel::reidentify_read_only_physical_disk(guard.expected,*inventory);
  check(found&&same(found.value().observed.disk_identifier,
      L"{d55483cd-8882-41a6-9365-b8797f033145}"),
      "Exact R69 copied target GPT required");
  auto windows=ntfs_root(std::move(windows_root),guard,
      525336576ULL,38549848064ULL);
  auto recovery=ntfs_root(std::move(recovery_root),guard,
      39180042240ULL,1073741824ULL);
  auto binding=bootrepair::build_esp_bcd_xml_target_binding(
      guard.expected,found.value().observed,
      {39075184640ULL,525336576ULL,39180042240ULL});
  check(static_cast<bool>(binding),"Reviewed three-role GPT binding required");
  bootrepair::WindowsEspBcdTemplateSeedRequest seed;
  seed.transaction_id[0]=std::byte{0xc2};
  seed.target=esp;seed.windows_root=windows;
  seed.reviewed_target=binding.value();
  auto prior=bootrepair::open_windows_esp_bcd_store_members(esp,guard);
  check(static_cast<bool>(prior),"Prior live BCD/LOG hold required");
  const auto prior_members=prior.value()->members();
  auto private_seed=bootrepair::prepare_windows_esp_bcd_template_seed(seed,guard);
  if(!private_seed)std::wcerr<<L"TARGET_TEMPLATE_SEED_ERROR native="<<
      private_seed.error().native_code<<L" operation="<<
      private_seed.error().operation<<L'\n';
  check(static_cast<bool>(private_seed),"Native target-only BCD seed required");
  auto snapshot=private_seed.value()->template_snapshot();
  check(snapshot&&snapshot.value().size()>=4096U,
      "Held target Windows BCD-Template bytes required");
  const auto template_file=windows.volume_name+
      L"Windows\\System32\\Config\\BCD-Template";
  const auto seed_file=private_seed.value()->seed_directory()+L"\\BCD";
  const auto read_bounded=[](const std::wstring& path){
    const auto length=std::filesystem::file_size(path);
    check(length>=4096U&&length<=16ULL*1024ULL*1024ULL,
        "Bounded private BCD input required");
    std::ifstream stream(std::filesystem::path(path),std::ios::binary);
    check(static_cast<bool>(stream),"Open private BCD input");
    std::vector<std::byte> bytes(static_cast<std::size_t>(length));
    stream.read(reinterpret_cast<char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    check(stream.gcount()==static_cast<std::streamsize>(bytes.size()),
        "Read exact private BCD bytes");
    return bytes;
  };
  check(snapshot.value()==read_bounded(template_file)&&
      snapshot.value()==read_bounded(seed_file)&&
      windows.volume_serial_number!=esp.directory.volume_serial_number,
      "Private seed bytes must equal held target template on a distinct ESP volume");
  bool same_prior=true;
  const auto& retained=private_seed.value()->prior_live_members();
  for(std::size_t i=0;i<retained.size();++i){
    if(retained[i].has_value()!=prior_members[i].has_value()){
      same_prior=false;break;
    }
    if(retained[i]&&
        (retained[i]->identity.volume_serial_number!=
            prior_members[i]->identity.volume_serial_number||
         retained[i]->identity.file_id!=prior_members[i]->identity.file_id||
         retained[i]->identity.length!=prior_members[i]->identity.length||
         retained[i]->identity.last_write_time!=
            prior_members[i]->identity.last_write_time||
         retained[i]->sha256!=prior_members[i]->sha256)){
      same_prior=false;break;
    }
  }
  check(static_cast<bool>(private_seed.value()->revalidate())&&
      static_cast<bool>(prior.value()->revalidate())&&same_prior,
      "Private seed and prior live BCD must remain separate and unchanged");
  check(!bootrepair::prepare_windows_esp_bcd_template_seed(seed,guard),
      "Existing private seed directory must refuse a second owner");
  guard.deny=true;
  check(!private_seed.value()->revalidate()&&
      !private_seed.value()->template_snapshot(),
      "Lost target guard must invalidate the private seed");
  std::cout<<"PASS_TARGET_ONLY_NATIVE_TEMPLATE_SEED\n";
}
void trial_product_template_bound(std::wstring esp_root,
    std::wstring windows_root,std::wstring recovery_root,bool with_winre,
    bool with_pair=false){
  Guard guard;
  auto esp=reviewed(std::move(esp_root),guard,48ULL*1024*1024*1024,4U,
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",L"",L"");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto found=diskmodel::reidentify_read_only_physical_disk(guard.expected,*inventory);
  check(found&&same(found.value().observed.disk_identifier,
      L"{d55483cd-8882-41a6-9365-b8797f033145}"),
      "Exact R69 copied target GPT required");
  auto windows=ntfs_root(std::move(windows_root),guard,
      525336576ULL,38549848064ULL);
  auto recovery=ntfs_root(std::move(recovery_root),guard,
      39180042240ULL,1073741824ULL);
  auto binding=bootrepair::build_esp_bcd_xml_target_binding(
      guard.expected,found.value().observed,
      {39075184640ULL,525336576ULL,39180042240ULL});
  check(static_cast<bool>(binding),"Reviewed target GPT roles required");
  bootrepair::WindowsEspBcdTemplateSeedRequest seed;
  seed.transaction_id[0]=with_pair?std::byte{0xc6}:
      with_winre?std::byte{0xc5}:std::byte{0xc4};
  seed.target=esp;seed.windows_root=windows;seed.reviewed_target=binding.value();
  auto original=bootrepair::open_windows_esp_bcd_store_members(esp,guard);
  check(static_cast<bool>(original),"Existing live BCD/LOG hold required");
  auto private_seed=bootrepair::prepare_windows_esp_bcd_template_seed(seed,guard);
  if(!private_seed)std::wcerr<<L"BOUND_SEED_ERROR native="<<
      private_seed.error().native_code<<L" operation="<<
      private_seed.error().operation<<L'\n';
  check(static_cast<bool>(private_seed),"Fresh target-only template seed required");
  bootrepair::UefiPrivateTemplateRequest request{
      {binding.value().disk_guid,binding.value().partitions[1].partition_guid},
      {binding.value().disk_guid,binding.value().partitions[0].partition_guid},
      native_volume(windows.volume_name),native_volume(esp.directory.volume_name),
      with_pair?L"{b4603a60-6232-4d91-83cd-51e4c93ad505}":
      with_winre?L"{b4603a60-6232-4d91-83cd-51e4c93ad502}":
          L"{b4603a60-6232-4d91-83cd-51e4c93ad501}"};
  auto bound=bootrepair::prepare_windows_esp_bcd_template_bound_store(
      private_seed.take_value(),request,guard);
  if(!bound)std::wcerr<<L"BOUND_STORE_ERROR native="<<
      bound.error().native_code<<L" operation="<<
      bound.error().operation<<L'\n';
  check(static_cast<bool>(bound),"Signed target-only BCDEdit owner required");
  auto snapshot=bound.value()->bcd_snapshot();
  check(snapshot&&bound.value()->plan().windows_loader_guid==
      request.new_windows_loader_guid,
      "Sealed private BCD must retain the new Windows loader");
  check(std::all_of(bound.value()->members().begin(),
      bound.value()->members().end(),[](const auto& member){return member.has_value();})&&
      static_cast<bool>(bound.value()->revalidate())&&
      static_cast<bool>(original.value()->revalidate()),
      "Four held BCD/LOG roles and prior live set must remain valid");
  if(with_winre){
    bootrepair::WindowsEspBcdTemplateWinReRequest winre;
    winre.recovery_root=recovery;
    winre.new_recovery_guid=L"{b4603a60-6232-4d91-83cd-51e4c93ad503}";
    winre.new_options_guid=L"{b4603a60-6232-4d91-83cd-51e4c93ad504}";
    auto edited=bootrepair::prepare_windows_esp_bcd_template_winre_store(
        bound.take_value(),winre,guard);
    if(!edited)std::wcerr<<L"TEMPLATE_WINRE_ERROR native="<<
        edited.error().native_code<<L" operation="<<
        edited.error().operation<<L'\n';
    check(static_cast<bool>(edited),"Target-only WinRE BCD owner required");
    auto final=edited.value()->bcd_snapshot();
    check(final&&edited.value()->winre_plan().binding.windows_loader_guid==
        request.new_windows_loader_guid&&
        edited.value()->target_roles().target.disk_guid==binding.value().disk_guid&&
        static_cast<bool>(edited.value()->revalidate())&&
        static_cast<bool>(original.value()->revalidate()),
        "Sealed WinRE BCD, target GPT and prior live BCD must agree");
    if(with_pair){
      bootrepair::WindowsWinReRecoveryInputsRequest input;
      input.target=guard.expected;
      input.publication_handoff=true;
      input.directories={windows,recovery};
      input.directories[0].relative_directory=L"Windows\\System32\\Recovery";
      input.directories[1].relative_directory=L"Recovery\\WindowsRE";
      const std::array<std::wstring,3> paths{
          windows.volume_name+L"Windows\\System32\\Recovery\\ReAgent.xml",
          recovery.volume_name+L"Recovery\\WindowsRE\\Winre.wim",
          recovery.volume_name+L"Recovery\\WindowsRE\\boot.sdi"};
      const std::array<std::uint64_t,3> limits{
          64ULL*1024ULL,32ULL*1024ULL*1024ULL*1024ULL,
          64ULL*1024ULL*1024ULL};
      for(std::size_t i=0;i<paths.size();++i)
        input.reviewed[i]=review_recovery_file(paths[i],limits[i]);
      auto target_inputs=bootrepair::open_windows_winre_recovery_inputs(input,guard);
      check(static_cast<bool>(target_inputs),"Target XML/WIM/SDI hold required");
      bootrepair::CloneSourceWinReSnapshotContent source_content;
      source_content.snapshot_set_id=
          L"{da5c0011-1111-4111-8111-111111111111}";
      for(std::size_t i=0;i<source_content.files.size();++i)
        source_content.files[i]={input.reviewed[i].identity.length,
            input.reviewed[i].sha256};
      const auto xml=target_inputs.value()->xml_snapshot();
      SyntheticSourceFiles synthetic_source(input.reviewed,
          std::vector<std::byte>(xml.begin(),xml.end()));
      bool active=true;
      const bootrepair::CloneSourceSnapshotGuard source_guard=[&active]{
        return active?clonecore::success_status():clonecore::Status::failure(
            {.code=clonecore::ErrorCode::identity_mismatch,
             .native_code=ERROR_DEVICE_NOT_CONNECTED,
             .operation=L"Synthetic source set expired"});};
      check(!bootrepair::prepare_windows_esp_bcd_xml_from_owned_snapshot(
          *edited.value(),synthetic_source,source_content,
          L"{da5c0012-1111-4111-8111-111111111111}",source_guard,
          *target_inputs.value(),guard),
          "Foreign source VSS generation must refuse before stage");
      auto staged=bootrepair::prepare_windows_esp_bcd_xml_staged_pair(
          edited.take_value(),target_inputs.take_value(),synthetic_source,
          source_content,source_content.snapshot_set_id,source_guard,guard);
      if(!staged)std::wcerr<<L"TEMPLATE_FIVE_STAGE_ERROR native="<<
          staged.error().native_code<<L" operation="<<
          staged.error().operation<<L'\n';
      check(staged&&staged.value()->revalidate()&&
          static_cast<bool>(original.value()->revalidate()),
          "Private target BCD/LOG/XML five-role stage required");
      active=false;
      check(!staged.value()->revalidate(),
          "Expired synthetic source set must refuse the five-role stage");
      std::cout<<"PASS_TARGET_ONLY_NATIVE_TEMPLATE_FIVE_ROLE_STAGE\n";
      return;
    }
    guard.deny=true;
    check(!edited.value()->revalidate()&&!edited.value()->bcd_snapshot(),
        "Lost target guard must invalidate private WinRE BCD");
    std::cout<<"PASS_TARGET_ONLY_NATIVE_TEMPLATE_WINRE_FOUR_ROLES\n";
    return;
  }
  guard.deny=true;
  check(!bound.value()->revalidate()&&!bound.value()->bcd_snapshot(),
      "Lost target guard must invalidate sealed private BCD");
  std::cout<<"PASS_TARGET_ONLY_NATIVE_TEMPLATE_BOUND_FOUR_ROLES\n";
}
void trial_bcdedit_share(std::wstring target_root){
  Guard guard;
  auto target=reviewed(std::move(target_root),guard,
      48ULL*1024*1024*1024,4U,
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",L"",L"");
  const auto base=target.directory.volume_name+L"EFI\\Microsoft\\Boot\\";
  const auto original=base+L".ytec-esp-b4"+std::wstring(30U,L'0')+L"-BCD.run";
  const auto probe=base+L".ytec-esp-b6"+std::wstring(30U,L'0')+L"-BCD.probe";
  check(std::filesystem::is_directory(original)&&
      !std::filesystem::exists(probe),"Exact original and fresh probe required");
  check(CreateDirectoryW(probe.c_str(),nullptr),
      "Create separate FAT32 BCDEdit probe directory");
  const std::array<std::wstring_view,4> names{
      L"BCD",L"BCD.LOG",L"BCD.LOG1",L"BCD.LOG2"};
  std::array<UniqueHandle,4> held;
  std::array<BY_HANDLE_FILE_INFORMATION,4> before{};
  const auto same_fat32_object=[](const BY_HANDLE_FILE_INFORMATION& a,
      const BY_HANDLE_FILE_INFORMATION& b){
    return a.dwVolumeSerialNumber!=0U&&
        (a.nFileIndexHigh!=0U||a.nFileIndexLow!=0U)&&
        a.dwVolumeSerialNumber==b.dwVolumeSerialNumber&&
        a.nFileIndexHigh==b.nFileIndexHigh&&
        a.nFileIndexLow==b.nFileIndexLow;
  };
  for(std::size_t i=0;i<names.size();++i){
    check(static_cast<bool>(guard.revalidate_target()),
        "Copied target guard before private file copy");
    const auto from=original+L"\\"+std::wstring(names[i]);
    const auto to=probe+L"\\"+std::wstring(names[i]);
    check(CopyFileW(from.c_str(),to.c_str(),TRUE),
        "Copy exact private BCD role without replacement");
    held[i]=UniqueHandle(CreateFileW(to.c_str(),
        FILE_READ_ATTRIBUTES|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(held[i])&&
        GetFileInformationByHandle(held[i].get(),&before[i])&&
        before[i].dwVolumeSerialNumber!=0U&&
        (before[i].nFileIndexHigh!=0U||before[i].nFileIndexLow!=0U),
        "Retain FAT32 file identity across child");
  }
  std::vector<wchar_t> system(32768U);
  const UINT size=GetSystemDirectoryW(system.data(),
      static_cast<UINT>(system.size()));
  check(size>0U&&size<system.size(),"Current guest System32 required");
  const std::wstring directory(system.data(),size);
  const auto executable=directory+L"\\bcdedit.exe";
  auto trust=bootrepair::make_windows_authenticode_verifier();
  check(static_cast<bool>(trust->verify_microsoft_signed(executable)),
      "Signed System32 BCDEdit required");
  auto runner=bootrepair::make_windows_process_runner(120000U);
  check(static_cast<bool>(guard.revalidate_target()),
      "Target guard before signed child");
  auto child=runner->run(executable,
      {L"/store",probe+L"\\BCD",L"/set",L"{bootmgr}",L"timeout",L"19"},
      directory);
  if(!child)std::wcerr<<L"HELD_BCDEDIT_RUN_ERROR native="<<
      child.error().native_code<<L" operation="<<child.error().operation<<L'\n';
  check(child&&child.value().exit_code==0U,
      "Signed BCDEdit must update the private FAT32 store under holds");
  check(static_cast<bool>(guard.revalidate_target()),
      "Target guard after signed child");
  for(std::size_t i=0;i<names.size();++i){
    BY_HANDLE_FILE_INFORMATION after{};
    check(GetFileInformationByHandle(held[i].get(),&after)&&
        same_fat32_object(before[i],after),
        "Held FAT32 identity must survive BCDEdit");
    const auto path=probe+L"\\"+std::wstring(names[i]);
    UniqueHandle lookup(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION named{};
    check(static_cast<bool>(lookup)&&
        GetFileInformationByHandle(lookup.get(),&named)&&
        same_fat32_object(after,named),
        "Private FAT32 name must still resolve to held file");
  }
  std::cout<<"PASS_FAT32_BCDEDIT_HELD_IDENTITIES\n";
}
}  // namespace

int wmain(int argc,wchar_t** argv){
  try {
    if(argc==5&&std::wstring_view(argv[1])==L"--owned-product-template-pair"){
      trial_product_template_bound(argv[2],argv[3],argv[4],true,true);return 0;
    }
    if(argc==5&&std::wstring_view(argv[1])==L"--owned-product-template-winre"){
      trial_product_template_bound(argv[2],argv[3],argv[4],true);return 0;
    }
    if(argc==5&&std::wstring_view(argv[1])==L"--owned-product-template-bound"){
      trial_product_template_bound(argv[2],argv[3],argv[4],false);return 0;
    }
    if(argc==5&&std::wstring_view(argv[1])==L"--owned-product-template-seed"){
      trial_product_template_seed(argv[2],argv[3],argv[4]);return 0;
    }
    if(argc==3&&std::wstring_view(argv[1])==L"--owned-bcdedit-share-probe"){
      trial_bcdedit_share(argv[2]);return 0;
    }
    if(argc==6&&(std::wstring_view(argv[1])==L"--owned-product-target-roles" ||
        std::wstring_view(argv[1])==L"--owned-product-target-publish")){
      trial_product_target_roles(argv[2],argv[3],argv[4],argv[5],
          std::wstring_view(argv[1])==L"--owned-product-target-publish");return 0;
    }
    const bool target_roles=argc==6&&
        std::wstring_view(argv[1])==L"--owned-two-disk-target-roles";
    const bool private_edit=argc==4&&
        std::wstring_view(argv[1])==L"--owned-two-disk-private-edit";
    check(target_roles || (argc==4&&(private_edit||
        std::wstring_view(argv[1])==L"--owned-two-disk-work-copy")),
        "Only exact synthetic two-disk trial is allowed");
    trial(argv[2],argv[3],private_edit||target_roles,
        target_roles?argv[4]:L"",target_roles?argv[5]:L"");return 0;
  }catch(const std::exception& error){
    std::cerr<<"FAIL_ESP_WORK_COPY "<<error.what()<<'\n';return 1;
  }
}
