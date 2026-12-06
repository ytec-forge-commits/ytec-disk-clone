#include "ytec/bootrepair/winre_metadata_windows.h"
#include "../../src/BootRepair/src/windows_metadata_primitives.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"

#include <Windows.h>
#include <objbase.h>
#include <winioctl.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace ytec;
using clonecore::UniqueHandle;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
bool same(std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&
    _wcsnicmp(a.data(),b.data(),a.size())==0;}
std::array<std::byte,16> guid_bytes(const std::wstring& text){
  GUID guid{};check(text.size()==38 && SUCCEEDED(CLSIDFromString(text.c_str(),&guid)) &&
      !IsEqualGUID(guid,GUID_NULL),"Reviewed nonzero GUID required");
  std::array<std::byte,16> bytes{};std::memcpy(bytes.data(),&guid,bytes.size());return bytes;
}
std::wstring volume_root(std::wstring value){
  if(value.ends_with(L"}"))value+=L"\\";
  check(value.size()==49U && value.starts_with(L"\\\\?\\Volume{") && value.ends_with(L"}\\"),
      "Exact Volume GUID root required");return value;
}
diskmodel::PhysicalVolumeExtent extent_of(const std::wstring& root){
  auto device=root;device.pop_back();
  UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open synthetic volume by exact GUID");
  std::array<std::byte,1024> bytes{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr),
      "Read synthetic physical volume extent");
  auto extent=diskmodel::decode_single_physical_volume_extent(std::span(bytes).first(n));
  check(static_cast<bool>(extent),"Exactly one synthetic physical extent required");
  return extent.take_value();
}
class Guard final:public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::StableDiskIdentity expected;
  bool reject_once{};
  clonecore::Status revalidate_target() override {
    if(reject_once){
      reject_once=false;
      return clonecore::Status::failure({clonecore::ErrorCode::identity_mismatch,ERROR_DEVICE_NOT_CONNECTED});
    }
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto found=diskmodel::reidentify_read_only_physical_disk(expected,*inventory);
    if(!found)return clonecore::Status::failure(found.error());
    const auto& disk=found.value().observed;
    check(disk.disk_number==expected.disk_number && disk.size_bytes==512ULL*1024*1024 &&
        disk.model==L"VMware Virtual SATA Hard Drive" &&
        disk.partition_style==diskmodel::PartitionStyle::gpt &&
        !disk.is_system_disk && disk.offline==false && disk.read_only==false &&
        disk.removable==false && disk.partitions.size()==4,
        "Exact synthetic non-system GPT target required");
    return clonecore::success_status();
  }
};
bootrepair::WinReMetadataFile inspect_file(const std::wstring& path,bool fat32){
  UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(static_cast<bool>(file),"Open exact synthetic file for reviewed plan");
  bootrepair::BcdStoreFileIdentity identity;
  if(fat32){
    BY_HANDLE_FILE_INFORMATION legacy{};FILE_BASIC_INFO basic{};
    check(GetFileInformationByHandle(file.get(),&legacy) &&
        GetFileInformationByHandleEx(file.get(),FileBasicInfo,&basic,sizeof(basic)) &&
        legacy.nNumberOfLinks==1 &&
        (legacy.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))==0,
        "Plain FAT32 synthetic file required");
    const auto index=(static_cast<std::uint64_t>(legacy.nFileIndexHigh)<<32U)|legacy.nFileIndexLow;
    identity.volume_serial_number=legacy.dwVolumeSerialNumber;
    identity.length=(static_cast<std::uint64_t>(legacy.nFileSizeHigh)<<32U)|legacy.nFileSizeLow;
    identity.last_write_time=static_cast<std::uint64_t>(basic.LastWriteTime.QuadPart);
    identity.change_time=static_cast<std::uint64_t>(basic.ChangeTime.QuadPart);
    std::memcpy(identity.file_id.data(),&index,sizeof(index));
  }else{
    auto observed=bootrepair::detail::metadata_file_identity(file.get());
    check(static_cast<bool>(observed),"NTFS XML identity required");
    identity=observed.take_value();
  }
  auto hash=bootrepair::detail::metadata_file_sha256(file.get(),identity.length);
  check(static_cast<bool>(hash),"Hash exact synthetic reviewed file");
  return {identity,hash.take_value()};
}
void create_file(const std::wstring& path,std::size_t size,std::byte fill){
  UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,
      FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr));
  check(static_cast<bool>(file),"CREATE_NEW synthetic file required");
  if(size){std::vector<std::byte> bytes(size,fill);DWORD written{};
    check(WriteFile(file.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) &&
        written==bytes.size(),"Write exact synthetic file bytes");}
  check(FlushFileBuffers(file.get())!=FALSE,"Flush exact synthetic file");
}
class FailAfterXmlMove final:public bootrepair::IEspBcdXmlSession {
 public:
  explicit FailAfterXmlMove(bootrepair::IEspBcdXmlSession& inner):inner_(inner){}
  clonecore::Result<bootrepair::EspBcdXmlSnapshot> observe() override {
    return inner_.observe();
  }
  clonecore::Status move_no_replace(bootrepair::EspBcdXmlRole role,
      bootrepair::EspBcdXmlPosition from,bootrepair::EspBcdXmlPosition to,
      const bootrepair::WinReMetadataFile& expected) override {
    auto moved=inner_.move_no_replace(role,from,to,expected);
    if(!moved)return moved;
    if(!injected_ && role==bootrepair::EspBcdXmlRole::xml &&
        from==bootrepair::EspBcdXmlPosition::staged &&
        to==bootrepair::EspBcdXmlPosition::live){
      injected_=true;
      return clonecore::Status::failure({.code=clonecore::ErrorCode::io_failed,
          .native_code=ERROR_WRITE_FAULT,.operation=L"Synthetic failure after XML move"});
    }
    return moved;
  }
  clonecore::Status flush_owned() override {return inner_.flush_owned();}
  bool injected() const noexcept {return injected_;}
 private:
  bootrepair::IEspBcdXmlSession& inner_;
  bool injected_{};
};
void trial(std::wstring esp_root,std::wstring xml_root,bool existing_only,
    bool inspect_only,bool rollback_trial,bool foreign_trial,bool r53_trial){
  check(GetFileAttributesW(L"C:\\Y-TEC-Test\\esp-journal-gpt-v1310-fixture.json")!=
      INVALID_FILE_ATTRIBUTES,"Prior owned synthetic GPT fixture required");
  esp_root=volume_root(std::move(esp_root));xml_root=volume_root(std::move(xml_root));
  check(!same(esp_root,xml_root),"Separate ESP and recovery volumes required");
  check(GetFileAttributesW((esp_root+L"ytec-esp-journal-gpt-v1310-owned.txt").c_str())!=
      INVALID_FILE_ATTRIBUTES,"Owned synthetic marker required");
  wchar_t fs[32]{};DWORD esp_serial{},xml_serial{};
  check(GetVolumeInformationW(esp_root.c_str(),nullptr,0,&esp_serial,nullptr,nullptr,fs,32) &&
      esp_serial && same(fs,L"FAT32"),"Exact FAT32 ESP required");
  check(GetVolumeInformationW(xml_root.c_str(),nullptr,0,&xml_serial,nullptr,nullptr,fs,32) &&
      xml_serial && same(fs,L"NTFS"),"Exact NTFS recovery volume required");
  const auto esp_extent=extent_of(esp_root),xml_extent=extent_of(xml_root);
  check(esp_extent.disk_number==xml_extent.disk_number,"Both volumes on same synthetic target");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto listed=inventory->enumerate();check(static_cast<bool>(listed),"Native disk inventory required");
  const diskmodel::DiskInfo* target=nullptr;
  for(const auto& disk:listed.value().disks)if(disk.disk_number==esp_extent.disk_number){
    check(!target,"Unique target disk number required");target=&disk;}
  if(!target)throw std::runtime_error("Exact synthetic target inventory required");
  check(target->size_bytes==512ULL*1024*1024 &&
      target->model==L"VMware Virtual SATA Hard Drive" &&
      target->partition_style==diskmodel::PartitionStyle::gpt &&
      !target->is_system_disk && target->offline==false &&
      target->read_only==false && target->removable==false &&
      target->partitions.size()==4,"Exact synthetic GPT inventory required");
  auto identity=diskmodel::make_stable_disk_identity(*target,false);
  check(static_cast<bool>(identity),"Stable synthetic disk identity required");
  Guard guard;guard.expected=identity.take_value();
  auto partitions=target->partitions;
  std::sort(partitions.begin(),partitions.end(),[](const auto& a,const auto& b){
    return a.offset_bytes<b.offset_bytes;});
  constexpr std::array<std::wstring_view,4> types{
      L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}",
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
      L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"};
  for(std::size_t i=0;i<4;++i)check(same(partitions[i].type,types[i]),
      "Exact synthetic GPT partition roles required");
  check(partitions[0].offset_bytes==17408 && partitions[0].size_bytes==16759808 &&
      partitions[1].offset_bytes==esp_extent.offset_bytes &&
      partitions[1].size_bytes==esp_extent.length_bytes &&
      partitions[3].offset_bytes==xml_extent.offset_bytes &&
      partitions[3].size_bytes==xml_extent.length_bytes,
      "Prior observed synthetic partition ranges required");
  check(static_cast<bool>(guard.revalidate_target()),"Reidentify synthetic target");
  const auto esp_parent=esp_root+L"EFI\\Microsoft\\Boot\\";
  const auto xml_parent=xml_root+L"Recovery\\WindowsRE\\";
  check(GetFileAttributesW(esp_parent.c_str())!=INVALID_FILE_ATTRIBUTES,
      "Prior ESP boot parent required");
  const auto xml_directory=xml_parent.substr(0U,xml_parent.size()-1U);
  auto xml_attributes=GetFileAttributesW(xml_directory.c_str());
  if(xml_attributes==INVALID_FILE_ATTRIBUTES && !existing_only &&
      !rollback_trial && !foreign_trial){
    check(GetLastError()==ERROR_FILE_NOT_FOUND,
        "Unknown synthetic XML parent state refused");
    check(CreateDirectoryW(xml_directory.c_str(),nullptr)!=FALSE,
        "Create only synthetic XML parent by exact Volume GUID path");
    xml_attributes=GetFileAttributesW(xml_directory.c_str());
  }
  check(xml_attributes!=INVALID_FILE_ATTRIBUTES &&
      (xml_attributes&FILE_ATTRIBUTE_DIRECTORY)!=0U &&
      (xml_attributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U,
      "Verify exact new synthetic XML parent");
  if(!existing_only && !rollback_trial && !foreign_trial){
    WIN32_FIND_DATAW entry{};
    const auto pattern=xml_parent+L"*";
    const auto listing=FindFirstFileW(pattern.c_str(),&entry);
    if(listing!=INVALID_HANDLE_VALUE){
      bool found=false;
      do {if(std::wstring_view(entry.cFileName)!=L"." &&
          std::wstring_view(entry.cFileName)!=L"..")found=true;}
      while(FindNextFileW(listing,&entry));
      const auto end_code=GetLastError();FindClose(listing);
      check(!found && end_code==ERROR_NO_MORE_FILES,
          "Previously created synthetic XML parent must be empty");
    }else check(GetLastError()==ERROR_FILE_NOT_FOUND,
        "Unknown synthetic XML parent enumeration refused");
  }
  const std::wstring_view tx=r53_trial?
      L"95000000000000000000000000000000":foreign_trial?
      L"94000000000000000000000000000000":
      rollback_trial?L"93000000000000000000000000000000":
          L"92000000000000000000000000000000";
  const auto private_name=[&](std::wstring_view live,std::wstring_view suffix){
    return L".ytec-esp-"+std::wstring(tx)+L"-"+std::wstring(live)+std::wstring(suffix);};
  const std::array<std::wstring,4> bcd_names{L"BCD",L"BCD.LOG",L"BCD.LOG1",L"BCD.LOG2"};
  if(!existing_only && !rollback_trial && !foreign_trial){
    create_file(esp_parent+L"BCD",8192,std::byte{0x31});
    create_file(esp_parent+private_name(L"BCD",L".new"),8192,std::byte{0x32});
    create_file(esp_parent+L"BCD.LOG",64,std::byte{0x41});
    create_file(esp_parent+private_name(L"BCD.LOG",L".new"),64,std::byte{0x42});
    create_file(esp_parent+private_name(L"BCD.LOG1",L".new"),0,std::byte{});
    create_file(xml_parent+L"ReAgent.xml",256,std::byte{0x51});
    create_file(xml_parent+private_name(L"ReAgent.xml",L".new"),256,std::byte{0x52});
  }
  if(rollback_trial && !existing_only){
    create_file(esp_parent+private_name(L"BCD",L".new"),8192,std::byte{0x62});
    create_file(esp_parent+private_name(L"BCD.LOG",L".new"),64,std::byte{0x63});
    create_file(esp_parent+private_name(L"BCD.LOG2",L".new"),0,std::byte{});
    create_file(xml_parent+private_name(L"ReAgent.xml",L".new"),256,std::byte{0x64});
  }
  if(foreign_trial && !existing_only){
    create_file(esp_parent+private_name(L"BCD",L".new"),8192,std::byte{0x72});
    create_file(xml_parent+private_name(L"ReAgent.xml",L".new"),256,std::byte{0x73});
    create_file(esp_parent+private_name(L"BCD",L".old"),32,std::byte{0x74});
  }
  bootrepair::EspBcdXmlPreparation plan;
  plan.transaction_id[0]=r53_trial?std::byte{0x95}:
      foreign_trial?std::byte{0x94}:
      rollback_trial?std::byte{0x93}:std::byte{0x92};
  plan.target.disk_size_bytes=target->size_bytes;
  plan.target.disk_guid=guid_bytes(target->disk_identifier);
  auto digest=bootrepair::reviewed_target_identity_sha256(guard.expected);
  check(static_cast<bool>(digest),"Reviewed target digest required");
  plan.target.stable_identity_sha256=digest.value();
  for(std::size_t i=0;i<3;++i){const auto& part=partitions[i+1U];
    plan.target.partitions[i]={guid_bytes(part.identifier),part.offset_bytes,part.size_bytes};}
  plan.prior_bcd[0]=inspect_file(esp_parent+bcd_names[0],true);
  plan.staged_bcd[0]=inspect_file(esp_parent+private_name(bcd_names[0],L".new"),true);
  plan.prior_bcd[1]=inspect_file(esp_parent+bcd_names[1],true);
  if(!foreign_trial)plan.staged_bcd[1]=inspect_file(
      esp_parent+private_name(bcd_names[1],L".new"),true);
  if(rollback_trial || foreign_trial){
    plan.prior_bcd[2]=inspect_file(esp_parent+bcd_names[2],true);
    if(rollback_trial)plan.staged_bcd[3]=inspect_file(
        esp_parent+private_name(bcd_names[3],L".new"),true);
  }else plan.staged_bcd[2]=inspect_file(
      esp_parent+private_name(bcd_names[2],L".new"),true);
  plan.prior_xml=inspect_file(xml_parent+L"ReAgent.xml",false);
  plan.staged_xml=inspect_file(xml_parent+private_name(L"ReAgent.xml",L".new"),false);
  check(static_cast<bool>(bootrepair::validate_esp_bcd_xml_preparation(plan)),
      "Review complete synthetic five-role preparation");
  std::array<bootrepair::WinReMetadataDirectoryBinding,2> bindings{
      bootrepair::WinReMetadataDirectoryBinding{esp_root,
          {target->disk_number,esp_extent.offset_bytes,esp_extent.length_bytes,L"FAT32"},
          esp_serial,L"EFI\\Microsoft\\Boot"},
      bootrepair::WinReMetadataDirectoryBinding{xml_root,
          {target->disk_number,xml_extent.offset_bytes,xml_extent.length_bytes,L"NTFS"},
          plan.prior_xml.identity.volume_serial_number,L"Recovery\\WindowsRE"}};
  auto session=bootrepair::open_windows_esp_bcd_xml_session(plan,guard.expected,bindings,guard);
  if(foreign_trial){
    check(!session && session.error().code==clonecore::ErrorCode::verification_failed &&
        session.error().native_code==ERROR_FILE_EXISTS,
        "Foreign occupied backup must refuse before journal or live rename");
    check(GetFileAttributesW((esp_parent+private_name(L"BCD",L".old")).c_str())!=
        INVALID_FILE_ATTRIBUTES,"Foreign backup remains untouched");
    std::cout<<"PASS_NATIVE_FOREIGN_BACKUP_REFUSAL\n";return;
  }
  if(!session)throw std::runtime_error("Held native session refused: code="+
      std::to_string(static_cast<unsigned>(session.error().code))+" native="+
      std::to_string(session.error().native_code));
  auto initial=session.value()->observe();
  check(initial && initial.value()[0][0] && initial.value()[0][1] &&
      initial.value()[1][0] && initial.value()[1][1] &&
      initial.value()[2][0].has_value()==rollback_trial &&
      initial.value()[2][1].has_value()!=rollback_trial &&
      !initial.value()[3][0] && initial.value()[3][1].has_value()==rollback_trial &&
      initial.value()[4][0] && initial.value()[4][1],
      "Exact present and absent roles required");
  if(inspect_only){
    std::cout<<(rollback_trial?"PASS_EXISTING_ROLLBACK_SESSION_READBACK\n":
        "PASS_EXISTING_FIVE_ROLE_SESSION_INSPECT\n");
    return;
  }
  if(rollback_trial){
    auto record=bootrepair::open_windows_esp_bcd_xml_record_store(
        plan,guard.expected,bindings[0],guard);
    check(static_cast<bool>(record),"Fresh rollback journal store required");
    FailAfterXmlMove injected(*session.value());
    auto report=bootrepair::publish_esp_bcd_xml_set(plan,injected,*record.value(),guard);
    check(injected.injected() && report &&
        report.value().outcome==bootrepair::EspBcdXmlOutcome::rolled_back &&
        report.value().primary_failure && report.value().original_set_verified &&
        report.value().terminal_record_verified,
        "Ambiguous failure after XML move must restore old five-role set");
    auto restored=session.value()->observe();
    check(restored && restored.value()[0][0] && restored.value()[0][1] &&
        restored.value()[1][0] && restored.value()[1][1] &&
        restored.value()[2][0] && !restored.value()[2][1] &&
        !restored.value()[3][0] && restored.value()[3][1] &&
        restored.value()[4][0] && restored.value()[4][1],
        "Rollback restores exact old live and new staged roles");
    for(const auto& row:restored.value())check(!row[2],"No backup name remains after rollback");
    const auto check_hash=[](const bootrepair::WinReMetadataFile& expected,
        const bootrepair::WinReMetadataFile& current){
      return expected.identity.length==current.identity.length &&
          expected.sha256==current.sha256;};
    check(check_hash(*plan.prior_bcd[0],inspect_file(esp_parent+L"BCD",true)) &&
        check_hash(*plan.prior_bcd[1],inspect_file(esp_parent+L"BCD.LOG",true)) &&
        check_hash(*plan.prior_bcd[2],inspect_file(esp_parent+L"BCD.LOG1",true)) &&
        check_hash(plan.prior_xml,inspect_file(xml_parent+L"ReAgent.xml",false)),
        "Independent readback of all restored old live bytes");
    auto terminal=record.value()->read();
    check(terminal && terminal.value() && terminal.value()->durability_verified &&
        terminal.value()->state==bootrepair::EspBcdXmlRecordState::rolled_back,
        "Rolled-back terminal survives independent journal readback");
    std::cout<<"PASS_NATIVE_FIVE_ROLE_ROLLBACK_AFTER_XML\n";
    return;
  }
  guard.reject_once=true;
  check(!session.value()->observe() && !session.value()->observe(),
      "A transient ownership loss permanently revokes this native session");
  session.value().reset();
  session=bootrepair::open_windows_esp_bcd_xml_session(plan,guard.expected,bindings,guard);
  check(static_cast<bool>(session),"Fresh pre-publication target session required");
  check(!session.value()->move_no_replace(bootrepair::EspBcdXmlRole::bcd,
      bootrepair::EspBcdXmlPosition::live,bootrepair::EspBcdXmlPosition::staged,
      *plan.prior_bcd[0]),"Occupied stage must refuse without replacing BCD");
  check(static_cast<bool>(session.value()->move_no_replace(bootrepair::EspBcdXmlRole::bcd,
      bootrepair::EspBcdXmlPosition::live,bootrepair::EspBcdXmlPosition::backup,
      *plan.prior_bcd[0])),"Held FAT32 BCD moves to fresh backup");
  auto moved=session.value()->observe();
  check(moved && !moved.value()[0][0] && moved.value()[0][2],
      "FAT32 renamed handle remains owned at backup name");
  check(static_cast<bool>(session.value()->move_no_replace(bootrepair::EspBcdXmlRole::bcd,
      bootrepair::EspBcdXmlPosition::backup,bootrepair::EspBcdXmlPosition::live,
      *plan.prior_bcd[0])),"Held FAT32 BCD returns to live name");
  check(static_cast<bool>(session.value()->flush_owned()),"Flush and reread all owned files");
  auto record=bootrepair::open_windows_esp_bcd_xml_record_store(
      plan,guard.expected,bindings[0],guard);
  check(static_cast<bool>(record),"Fresh fixed-plan ESP record store required");
  guard.reject_once=true;
  check(!record.value()->read() && !record.value()->read(),
      "A transient ownership loss permanently revokes this native record store");
  record.value().reset();
  record=bootrepair::open_windows_esp_bcd_xml_record_store(plan,guard.expected,bindings[0],guard);
  check(static_cast<bool>(record),"Fresh record store required before publication");
  auto report=bootrepair::publish_esp_bcd_xml_set(plan,*session.value(),*record.value(),guard);
  check(report && report.value().outcome==bootrepair::EspBcdXmlOutcome::committed &&
      report.value().terminal_record_verified && report.value().replacement_set_verified,
      "Five-role native publication must commit with durable terminal");
  auto final=session.value()->observe();
  check(final && final.value()[0][0] && final.value()[0][2] &&
      final.value()[1][0] && final.value()[1][2] &&
      final.value()[2][0] && !final.value()[2][2] &&
      !final.value()[3][0] && !final.value()[3][2] &&
      final.value()[4][0] && final.value()[4][2],
      "New and retained old roles must occupy exact names");
  check(!bootrepair::open_windows_esp_bcd_xml_record_store(
      plan,guard.expected,bindings[0],guard),
      "A new context must refuse existing journal ownership");
  std::cout<<"PASS_NATIVE_FIVE_ROLE_FAT32_NTFS_COMMIT\n";
}
} // namespace

int wmain(int argc,wchar_t** argv){
  try{
    check(argc==4 && (std::wstring_view(argv[1])==L"--fresh-session-trial" ||
        std::wstring_view(argv[1])==L"--existing-session-inspect" ||
        std::wstring_view(argv[1])==L"--existing-rollback-readback" ||
        std::wstring_view(argv[1])==L"--existing-session-publish" ||
        std::wstring_view(argv[1])==L"--fresh-rollback-trial" ||
        std::wstring_view(argv[1])==L"--foreign-backup-reject" ||
        std::wstring_view(argv[1])==L"--fresh-rollback-r53"),
        "Only reviewed isolated synthetic guest trial is allowed");
    const auto mode=std::wstring_view(argv[1]);
    trial(argv[2],argv[3],mode!=L"--fresh-session-trial" &&
        mode!=L"--fresh-rollback-trial" && mode!=L"--fresh-rollback-r53" &&
        mode!=L"--foreign-backup-reject",
        mode==L"--existing-session-inspect" || mode==L"--existing-rollback-readback",
        mode==L"--fresh-rollback-trial" || mode==L"--fresh-rollback-r53" ||
        mode==L"--existing-rollback-readback",
        mode==L"--foreign-backup-reject",mode==L"--fresh-rollback-r53");return 0;
  }catch(const std::exception& error){
    std::cerr<<"FAIL_NATIVE_FIVE_ROLE "<<error.what()<<'\n';return 1;}
}
