#include "ytec/bootrepair/winre_metadata_windows.h"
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
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace ytec;
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
bool same(std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&
    _wcsnicmp(a.data(),b.data(),a.size())==0;}
std::array<std::byte,16> guid_bytes(const std::wstring& text){
  GUID guid{};
  check(text.size()==38 && SUCCEEDED(CLSIDFromString(text.c_str(),&guid)) &&
      !IsEqualGUID(guid,GUID_NULL),"Nonzero reviewed GPT GUID required");
  std::array<std::byte,16> bytes{};std::memcpy(bytes.data(),&guid,bytes.size());return bytes;
}
class Guard final:public bootrepair::IWinReRegistrationTargetGuard {
 public:
  clonecore::StableDiskIdentity expected;
  clonecore::Status revalidate_target() override {
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto found=diskmodel::reidentify_read_only_physical_disk(expected,*inventory);
    if(!found)return clonecore::Status::failure(found.error());
    const auto& disk=found.value().observed;
    check(disk.disk_number==expected.disk_number && disk.size_bytes==512ULL*1024*1024 &&
        disk.model==L"VMware Virtual SATA Hard Drive" &&
        disk.partition_style==diskmodel::PartitionStyle::gpt &&
        !disk.is_system_disk && disk.offline==false && disk.read_only==false &&
        disk.removable==false &&
        disk.partitions.size()==4,"Exact synthetic GPT target required");
    return clonecore::success_status();
  }
};
bootrepair::WinReMetadataFile synthetic_file(unsigned id,unsigned serial,std::uint64_t length){
  bootrepair::WinReMetadataFile file;
  file.identity.volume_serial_number=serial;
  file.identity.file_id[0]=std::byte{static_cast<std::uint8_t>(id)};
  file.identity.length=length;
  file.sha256[0]=std::byte{static_cast<std::uint8_t>(id)};
  return file;
}
using JournalState=bootrepair::EspBcdXmlRecordState;
JournalState state_for(std::wstring_view name){
  if(name==L"prepared")return JournalState::prepared;
  if(name==L"committed")return JournalState::committed;
  if(name==L"rolled-back")return JournalState::rolled_back;
  throw std::runtime_error("Expected a known journal state");
}
std::string hex(std::span<const std::byte> bytes){
  constexpr char digits[]="0123456789abcdef";
  std::string result;
  for(auto byte:bytes){
    const auto value=std::to_integer<unsigned>(byte);
    result+=digits[value>>4U];result+=digits[value&15U];
  }
  return result;
}
std::vector<std::byte> decode(std::wstring_view text,std::size_t width){
  check(text.size()==2U*width,"Exact external witness size required");
  constexpr std::wstring_view digits=L"0123456789abcdef";
  std::vector<std::byte> bytes(width);
  for(std::size_t i=0;i<width;++i){
    auto high=digits.find(text[2U*i]),low=digits.find(text[2U*i+1U]);
    check(high<16U && low<16U,"Invalid external witness digit");
    bytes[i]=static_cast<std::byte>(16U*high+low);
  }
  return bytes;
}
void trial(std::wstring root,std::span<wchar_t*> args){
  check(GetFileAttributesW(L"C:\\Y-TEC-Test\\esp-journal-gpt-v1310-fixture.json")!=
      INVALID_FILE_ATTRIBUTES,"Owned isolated guest fixture required");
  if(root.ends_with(L"}"))root+=L"\\";
  check(root.size()==49 && root.starts_with(L"\\\\?\\Volume{") && root.ends_with(L"}\\"),
      "Exact reviewed Volume GUID required");
  check(GetFileAttributesW((root+L"ytec-esp-journal-gpt-v1310-owned.txt").c_str())!=
      INVALID_FILE_ATTRIBUTES,"Owned synthetic marker required");
  wchar_t fs[32]{};DWORD serial{};
  check(GetVolumeInformationW(root.c_str(),nullptr,0,&serial,nullptr,nullptr,fs,32) &&
      serial!=0 && std::wstring_view(fs)==L"FAT32",
      "Synthetic FAT32 type and serial required");
  auto device=root;device.pop_back();
  clonecore::UniqueHandle volume(CreateFileW(device.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
  check(static_cast<bool>(volume),"Open exact target volume for extent");
  std::array<std::byte,1024> buffer{};DWORD n{};
  check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr),
      "Read exact synthetic ESP extent");
  auto extent=diskmodel::decode_single_physical_volume_extent(std::span(buffer).first(n));
  check(static_cast<bool>(extent),"One physical ESP extent required");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto listed=inventory->enumerate();check(static_cast<bool>(listed),"Read native disk inventory");
  Guard guard;const diskmodel::DiskInfo* target=nullptr;
  for(const auto& disk:listed.value().disks)if(disk.disk_number==extent.value().disk_number){
    check(!target,"Unique disk number required");target=&disk;
  }
  if(!target)throw std::runtime_error("Inventory target required");
  check(target->size_bytes==512ULL*1024*1024 &&
      target->model==L"VMware Virtual SATA Hard Drive" &&
      !target->is_system_disk && target->offline==false &&
      target->read_only==false && target->removable==false &&
      target->partitions.size()==4,
      "Only reviewed four-partition 512MiB synthetic disk is accepted");
  auto identity=diskmodel::make_stable_disk_identity(*target,false);
  check(static_cast<bool>(identity),"Stable synthetic target identity required");
  guard.expected=identity.take_value();
  check(static_cast<bool>(guard.revalidate_target()),"Reidentify exact target");
  constexpr std::array<std::wstring_view,3> types{
      L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
      L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}"};
  bootrepair::EspBcdXmlPreparation plan;
  plan.transaction_id[0]=std::byte{0x91};
  plan.target.disk_size_bytes=target->size_bytes;
  plan.target.disk_guid=guid_bytes(target->disk_identifier);
  auto digest=bootrepair::reviewed_target_identity_sha256(guard.expected);
  check(static_cast<bool>(digest),"Reviewed target digest required");
  plan.target.stable_identity_sha256=digest.value();
  auto partitions=target->partitions;
  std::sort(partitions.begin(),partitions.end(),[](const auto& left,const auto& right){
    return left.offset_bytes<right.offset_bytes;
  });
  check(same(partitions[0].type,L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}") &&
      partitions[0].size_bytes==16759808ULL &&
      partitions[0].offset_bytes==17408ULL,
      "Observed synthetic Microsoft reserved partition required");
  for(std::size_t i=0;i<3;++i){
    const auto& part=partitions[i+1U];
    check(same(part.type,types[i]),"Exact ordered ESP/Windows/recovery GPT roles required");
    plan.target.partitions[i]={guid_bytes(part.identifier),part.offset_bytes,part.size_bytes};
  }
  check(extent.value().offset_bytes==plan.target.partitions[0].offset_bytes &&
      extent.value().length_bytes==plan.target.partitions[0].length_bytes,
      "ESP extent must be the first reviewed GPT role");
  plan.prior_bcd[0]=synthetic_file(1,serial,8192);
  plan.staged_bcd[0]=synthetic_file(2,serial,8192);
  plan.prior_xml=synthetic_file(3,72,4096);
  plan.staged_xml=synthetic_file(4,72,4096);
  check(static_cast<bool>(bootrepair::validate_esp_bcd_xml_preparation(plan)),
      "Bounded record-only synthetic plan required");
  bootrepair::WinReMetadataDirectoryBinding directory{
      root,{target->disk_number,extent.value().offset_bytes,
          extent.value().length_bytes,L"FAT32"},serial,L"EFI\\Microsoft\\Boot"};
  const std::wstring_view mode=args[1];
  if(mode==L"--inspect-reviewed-journal"){
    // The previous process supplied both values. Never derive either from the ESP.
    const auto head=decode(args[4],bootrepair::kEspBcdDualXmlRecordBytes);
    const auto id_bytes=decode(args[5],16U);
    std::array<std::byte,16> id{};
    std::copy(id_bytes.begin(),id_bytes.end(),id.begin());
    const auto pin=bootrepair::parse_esp_bcd_xml_record(head);
    check(pin && pin.value().state==JournalState::prepared,"Original prepared witness required");
    const auto& expected=pin.value().preparation;
    const auto inspect=[&](const auto& reviewed,const auto& file_id,const auto& disk){
      return bootrepair::inspect_windows_esp_bcd_xml_journal(reviewed,file_id,disk,directory,guard);
    };
    const auto result=inspect(expected,id,guard.expected);
    check(result && result.value()==state_for(args[3]),"Independently inspect exact journal after exit");
    auto foreign_id=id;foreign_id[0]^=std::byte{1};
    check(!inspect(expected,foreign_id,guard.expected),"Foreign file ID refused");
    auto foreign_plan=expected;
    foreign_plan.recovery_xml.value().staged.sha256[0]^=std::byte{1};
    check(!inspect(foreign_plan,id,guard.expected),"Other Recovery XML refused under same transaction");
    foreign_plan=expected;foreign_plan.transaction_id[1]^=std::byte{1};
    check(!inspect(foreign_plan,id,guard.expected),"Old operation refused");
    auto foreign_disk=guard.expected;foreign_disk.serial_suffix+="X";
    check(!inspect(expected,id,foreign_disk),"Replaced physical target refused");
    std::cout<<"PASS_READ_ONLY_JOURNAL_AFTER_EXIT\n";
    return;
  }
  if(mode==L"--create-reviewed-journal"){
    const auto state=state_for(args[3]);
    plan.transaction_id[0]=static_cast<std::byte>(0xa0U+static_cast<unsigned>(state));
    plan.prior_bcd[1]=synthetic_file(5,serial,0);
    plan.staged_bcd[3]=synthetic_file(6,serial,1024);
    plan.recovery_xml=bootrepair::EspRecoveryXmlReplacement{
        synthetic_file(7,73,512),synthetic_file(8,73,1024)};
    auto writer=bootrepair::open_windows_esp_bcd_xml_record_store(plan,guard.expected,directory,guard);
    check(writer && writer.value()->create_prepared(plan),"Create one fresh reviewed v2 journal");
    const auto tx=hex(plan.transaction_id);
    const auto path=root+L"EFI\\Microsoft\\Boot\\.ytec-esp-"+std::wstring(tx.begin(),tx.end())+
        L"-bcd-xml.journal";
    clonecore::UniqueHandle reader(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    check(reader && GetFileInformationByHandle(reader.get(),&info) &&
        info.dwVolumeSerialNumber==serial,"Pin the file created by the still-held writer");
    const std::uint64_t index=(static_cast<std::uint64_t>(info.nFileIndexHigh)<<32U)|info.nFileIndexLow;
    check(index!=0U,"Nonzero FAT journal identity required");
    std::array<std::byte,16> id{};std::memcpy(id.data(),&index,sizeof(index));
    check(!bootrepair::inspect_windows_esp_bcd_xml_journal(plan,id,guard.expected,directory,guard),
        "Independent inspection must refuse while the writer still owns the journal");
    if(state!=JournalState::prepared)
      check(static_cast<bool>(writer.value()->set_terminal(plan,state)),"Append exact reviewed terminal");
    const auto head=bootrepair::serialize_esp_bcd_xml_record({plan,JournalState::prepared,false});
    check(static_cast<bool>(head),"Encode independent original plan");
    std::cout<<"WITNESS "<<hex(head.value())<<" "<<hex(id)<<"\n";
    return;
  }
  auto store=bootrepair::open_windows_esp_bcd_xml_record_store(
      plan,guard.expected,directory,guard);
  check(static_cast<bool>(store),"Fresh native FAT32 record store required");
  auto empty=store.value()->read();
  check(empty && !empty.value(),"Fresh journal name must be absent");
  check(static_cast<bool>(store.value()->create_prepared(plan)),
      "CREATE_NEW and independently read durable prepared record");
  auto prepared=store.value()->read();
  check(prepared && prepared.value() && prepared.value()->durability_verified &&
      prepared.value()->state==bootrepair::EspBcdXmlRecordState::prepared,
      "Prepared record must be durable and independently readable");
  check(!store.value()->create_prepared(plan),"A second CREATE_NEW must refuse");
  check(static_cast<bool>(store.value()->set_terminal(
      plan,bootrepair::EspBcdXmlRecordState::rolled_back)),
      "Append terminal record only once");
  auto terminal=store.value()->read();
  check(terminal && terminal.value() && terminal.value()->durability_verified &&
      terminal.value()->state==bootrepair::EspBcdXmlRecordState::rolled_back,
      "Exact terminal record must survive independent readback");
  store.value().reset();
  check(!bootrepair::open_windows_esp_bcd_xml_record_store(
      plan,guard.expected,directory,guard),
      "A fresh context must refuse a pre-existing record");
  std::cout<<"PASS_FAT32_JOURNAL_CREATE_READBACK_TERMINAL\n";
}
} // namespace

int wmain(int argc,wchar_t** argv){
  try {
    check(argc>=3,"Synthetic guest trial arguments required");
    const std::wstring_view mode=argv[1];
    check((argc==3 && mode==L"--fresh-journal-trial") ||
        (argc==4 && mode==L"--create-reviewed-journal") ||
        (argc==6 && mode==L"--inspect-reviewed-journal"),
        "Only a reviewed synthetic guest trial is allowed");
    trial(argv[2],std::span(argv,static_cast<std::size_t>(argc)));return 0;
  }catch(const std::exception& e){std::cerr<<"FAIL_FAT32_JOURNAL "<<e.what()<<'\n';return 1;}
}
