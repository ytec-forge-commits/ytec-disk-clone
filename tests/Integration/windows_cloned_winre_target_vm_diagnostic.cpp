#include "ytec/bootrepair/clone_winre_target.h"
#include "ytec/bootrepair/clone_boot_finalization.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"
#include "ytec/bootrepair/registry_hive.h"

#include <Windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace ytec;
void require(bool condition,const char* message) {if(!condition)throw std::runtime_error(message);}
void error(const clonecore::Error& e) {
  std::cout<<"NATIVE_ERROR code="<<static_cast<unsigned>(e.code)<<" native="<<e.native_code<<'\n';
  const auto size=WideCharToMultiByte(CP_UTF8,0,e.operation.data(),static_cast<int>(e.operation.size()),nullptr,0,nullptr,nullptr);
  if(size>0) {
    std::string text(static_cast<std::size_t>(size),'\0');
    WideCharToMultiByte(CP_UTF8,0,e.operation.data(),static_cast<int>(e.operation.size()),text.data(),size,nullptr,nullptr);
    std::cout<<text<<'\n';
  }
}
std::vector<std::byte> bytes(const std::wstring& path,std::uint64_t maximum) {
  clonecore::UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  require(static_cast<bool>(file),"bounded live metadata read");LARGE_INTEGER size{};
  require(GetFileSizeEx(file.get(),&size) && size.QuadPart>0 && static_cast<std::uint64_t>(size.QuadPart)<=maximum,
      "bounded live metadata size");
  std::vector<std::byte> value(static_cast<std::size_t>(size.QuadPart));DWORD read{};
  require(ReadFile(file.get(),value.data(),static_cast<DWORD>(value.size()),&read,nullptr) && read==value.size(),"exact metadata bytes");
  return value;
}
struct Guard final:bootrepair::IWinReRegistrationTargetGuard {
  clonecore::StableDiskIdentity expected;
  diskmodel::DiskInfo reviewed;
  diskmodel::IDiskInventoryProvider& inventory;
  Guard(clonecore::StableDiskIdentity id,diskmodel::DiskInfo disk,diskmodel::IDiskInventoryProvider& provider)
      :expected(std::move(id)),reviewed(std::move(disk)),inventory(provider) {}
  clonecore::Status revalidate_target() override {
    const auto actual=diskmodel::reidentify_read_only_physical_disk(expected,inventory);
    if(!actual)return clonecore::Status::failure(actual.error());
    const auto& d=actual.value().observed;
    bool same=d.disk_number==reviewed.disk_number && !d.is_system_disk && d.offline==false && d.read_only==false &&
        d.removable==false && d.disk_identifier==reviewed.disk_identifier && d.partition_style==reviewed.partition_style &&
        d.partitions.size()==reviewed.partitions.size();
    for(std::size_t i=0;same&&i<d.partitions.size();++i) {
      const auto& p=d.partitions[i];const auto& q=reviewed.partitions[i];
      same=p.number==q.number && p.offset_bytes==q.offset_bytes && p.size_bytes==q.size_bytes && p.style==q.style &&
          p.identifier==q.identifier && p.type==q.type && p.name==q.name && p.bootable==q.bootable;
    }
    if(!same)return clonecore::Status::failure({.code=clonecore::ErrorCode::identity_mismatch,.native_code=ERROR_DEVICE_NOT_CONNECTED,
        .operation=L"Owned VM target layout guard"});
    return clonecore::success_status();
  }
};
}
// Opt-in existing VM14 synthetic target only. No host CTest. May create owned
// stages on that target. An explicit isolated-only mode also exercises the
// real metadata finalizer/publication; neither mode accepts arbitrary paths.
int wmain(int argc,wchar_t** argv) {
  try {
    std::vector<wchar_t> module(32768U);const auto n=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
    require(n>0 && n<module.size(),"module path");
    const std::filesystem::path executable(module.data());const auto root=executable.parent_path();
    const std::wstring prefix=L"WinRE-Target-";const auto leaf=root.filename().wstring();
    require(executable.filename()==L"probe.exe" && root.parent_path()==L"R:\\Y-TEC-Test" && leaf.starts_with(prefix) &&
        leaf.size()==prefix.size()+32 && leaf.substr(prefix.size()).find_first_not_of(L"0123456789abcdef")==std::wstring::npos,
        "exact isolated target diagnostic path required");
    const bool publish=argc==2 && std::wstring_view(argv[1])==L"--publish-owned-metadata";
    const bool observe_bcd=argc==2 && std::wstring_view(argv[1])==L"--observe-bcd-only";
    require(argc==1 || publish || observe_bcd,"only explicitly owned diagnostic modes are allowed");
    std::ifstream marker(L"C:\\Y-TEC-Test\\System-Corpus-v247\\owned-source.txt",std::ios::binary);
    require(std::string(std::istreambuf_iterator<char>(marker),{})=="Y-TEC VM14 owned synthetic system clone source v247",
        "owned synthetic source marker required");
    auto inventory=diskmodel::make_windows_disk_inventory_provider();auto disks=inventory->enumerate();
    require(disks && disks.value().issues.empty(),"clean native inventory");
    const auto targets=[](const auto& d){return d.serial_suffix=="beac29d2";};
    const auto sources=[](const auto& d){return d.is_system_disk && d.size_bytes==40ULL*1024*1024*1024 && d.model==L"VMware Virtual SATA Hard Drive";};
    require(std::count_if(disks.value().disks.begin(),disks.value().disks.end(),targets)==1 &&
        std::count_if(disks.value().disks.begin(),disks.value().disks.end(),sources)==1,"unique owned source/target");
    const auto target=*std::find_if(disks.value().disks.begin(),disks.value().disks.end(),targets);
    require(target.size_bytes==51539607552ULL && !target.is_system_disk && target.offline==true &&
        target.partition_style==diskmodel::PartitionStyle::mbr && target.partitions.size()==3,"exact offline owned clone target");
    const auto source=bootrepair::inspect_clone_source_winre_with_windows_apis(
        *std::find_if(disks.value().disks.begin(),disks.value().disks.end(),sources));
    require(source && source.value().enablement==bootrepair::WinReEnablement::enabled,"actual source Enabled preflight");
    const auto identity=diskmodel::make_stable_disk_identity(target,false);require(identity.has_value(),"stable target identity");
    const clonecore::TargetConfirmation confirmation{true,L"OK"};
    const auto online=diskmodel::set_verified_physical_target_offline_with_windows_apis(identity.value(),confirmation,false);
    if(!online)error(online.error());require(online.has_value(),"bring only owned target online");
    int result=1;
    try {
      auto observed=diskmodel::reidentify_read_only_physical_disk(identity.value(),*inventory);
      require(observed.has_value(),"online target reidentification");Guard guard(identity.value(),observed.value().observed,*inventory);
      std::wstring bcd,xml;bool recovery{};
      for(unsigned attempt=0;attempt<120;++attempt) {
        require(guard.revalidate_target().has_value(),"unchanged target before volume publication retry");
        const auto volumes=bootrepair::enumerate_windows_boot_volumes_read_only();require(volumes.has_value(),"volume observations");
        bcd.clear();xml.clear();recovery=false;
        for(const auto& v:volumes.value())if(v.location.disk_number==target.disk_number) {
          if(v.location.starting_offset==1048576) {require(bcd.empty(),"unique system volume");bcd=v.volume_name+L"Boot\\BCD";}
          if(v.location.starting_offset==source.value().windows_partition_offset) {require(xml.empty(),"unique Windows volume");xml=v.volume_name+L"Windows\\System32\\Recovery\\ReAgent.xml";}
          if(source.value().registered_partition_offset && v.location.starting_offset==*source.value().registered_partition_offset)recovery=true;
        }
        if(!bcd.empty()&&!xml.empty()&&recovery)break;
        Sleep(250);
      }
      require(!bcd.empty()&&!xml.empty()&&recovery,"all3 owned target volumes published");
      const auto bcd_before=bytes(bcd,16ULL*1024*1024),xml_before=bytes(xml,65536);
      const auto marker_bytes=bytes(xml.substr(0,49)+L"Y-TEC-Test\\System-Corpus-v247\\owned-source.txt",256);
      const std::string owned_marker(reinterpret_cast<const char*>(marker_bytes.data()),marker_bytes.size());
      require(owned_marker=="Y-TEC VM14 owned synthetic system clone source v247","owned copied synthetic target corpus marker required");
      if(observe_bcd) {
        const auto copy=root/L"observed-bcd.bin";
        require(!std::filesystem::exists(copy),"fresh bounded BCD observation required");
        std::ofstream output(copy,std::ios::binary);
        output.write(reinterpret_cast<const char*>(bcd_before.data()),static_cast<std::streamsize>(bcd_before.size()));
        output.flush();require(output.good(),"bounded BCD observation write");output.close();
        const auto objects=bootrepair::read_bcd_objects_from_hive(copy.wstring());
        require(objects.has_value(),"independent bounded observed BCD object parsing required");
        for(const auto& object:objects.value()) {
          std::wcout<<L"BCD_OBJECT "<<object.guid<<L" type="<<std::hex<<object.type<<std::dec<<L'\n';
          for(const auto id:{L"11000001",L"21000001",L"12000002",L"22000002",L"23000003",L"26000022"}) {
            const auto element=bootrepair::read_bcd_element_from_hive(copy.wstring(),object.guid,id);
            if(!element)continue;
            std::wcout<<L"BCD_ELEMENT "<<object.guid<<L' '<<id<<L" reg="<<element.value().registry_type<<L" bytes=";
            constexpr wchar_t hex[]=L"0123456789abcdef";
            for(const auto b:element.value().bytes){const auto byte_value=std::to_integer<unsigned>(b);std::wcout<<hex[byte_value>>4U]<<hex[byte_value&15U];}
            std::wcout<<L'\n';
          }
        }
        require(guard.revalidate_target().has_value() && bytes(bcd,16ULL*1024*1024)==bcd_before &&
            bytes(xml,65536)==xml_before,"read-only target metadata observation must preserve the pair");
        std::cout<<"TARGET_BCD_OBSERVATION_PASS bytes="<<bcd_before.size()<<" objects="<<objects.value().size()<<'\n';
      }else if(publish) {
        auto finalizer=bootrepair::make_windows_clone_winre_metadata_finalizer(*inventory);
        const auto completed=finalizer->execute(source.value(),identity.value(),observed.value().observed,1048576);
        if(!completed)error(completed.error());
        require(completed && completed.value().outcome==bootrepair::WinReMetadataOutcome::committed &&
            completed.value().prepared_record_verified && completed.value().replacement_pair_verified &&
            completed.value().terminal_record_verified,"actual metadata finalizer must prove durable commit");
        require(bytes(bcd,16ULL*1024*1024)!=bcd_before && bytes(xml,65536)!=xml_before,"owned target live metadata pair updated");
        std::cout<<"TARGET_METADATA_PASS committed_pair_and_terminal_verified=1 live_pair_changed=1\n";
      }else {
      auto prepared=bootrepair::prepare_windows_cloned_winre_target_from_selection(source.value(),identity.value(),
          observed.value().observed,1048576,guard);
      if(!prepared)error(prepared.error());
      require(prepared.has_value(),"native target selection preparation");
      require(bytes(bcd,16ULL*1024*1024)==bcd_before && bytes(xml,65536)==xml_before,"live target BCD/XML unchanged during preparation");
      require(prepared.value().transaction->observe().has_value(),"prepared native context remains bound");
      std::cout<<"TARGET_SELECTION_PASS native_inventory_roots_serials_fresh_ids_held_stages=1 live_pair_unchanged=1\n";
      }
      result=0;
    }catch(const std::exception& e){std::cerr<<"PREPARATION_FAIL "<<e.what()<<'\n';}
    const auto offline=diskmodel::set_verified_physical_target_offline_with_windows_apis(identity.value(),confirmation,true);
    if(!offline)error(offline.error());require(offline.has_value(),"return exact target offline");
    return result;
  }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
