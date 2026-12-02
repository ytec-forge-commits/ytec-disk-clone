// Isolated VM-only diagnosis of the real target-only boot finalizer.
// Never host CTest. This is not acceptance of the preceding failed clone.
#include "ytec/bootrepair/clone_boot_finalization.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/diskmodel/physical_disk.h"
#include "ytec/uisupport/error_presentation.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <winioctl.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace {
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
void print_error(const ytec::clonecore::Error& error){
  const auto text=ytec::uisupport::format_error_details_for_copy(ytec::uisupport::make_error_presentation(error));
  const int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);
  std::string output(static_cast<std::size_t>(std::max(0,n)),'\0');
  if(n>0){WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),output.data(),n,nullptr,nullptr);}
  std::cout<<output<<'\n';
}
int characterize_owned_hive(){
  const std::filesystem::path root=L"R:\\Y-TEC-Test\\BCD-Hive-Characterization-v264";
  check(!std::filesystem::exists(root) && std::filesystem::create_directory(root),"fresh owned hive characterization directory");
  const auto file=root/L"BCD";
  check(std::filesystem::copy_file(L"C:\\Windows\\System32\\Config\\BCD-Template",file),"copy only guest OS hive template into owned synthetic test area");
  auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto before=fs->observe_regular_file_identity(file.wstring());
  check(before && before.value(),"owned copied hive identity before verification");
  const auto verified=fs->verify_bcd_store_read_only(file.wstring());
  std::cout<<"HIVE_VERIFY_SUCCESS="<<verified.has_value()<<'\n';
  if(!verified){print_error(verified.error());}
  const auto after=fs->observe_regular_file_identity(file.wstring());
  check(after && after.value(),"owned copied hive identity after verification");
  std::cout<<"SAME_FILE_ID="<<(before.value()->file_id==after.value()->file_id)
      <<" SAME_VOLUME="<<(before.value()->volume_serial_number==after.value()->volume_serial_number)
      <<" LENGTH_BEFORE="<<before.value()->length<<" LENGTH_AFTER="<<after.value()->length
      <<" WRITE_BEFORE="<<before.value()->last_write_time<<" WRITE_AFTER="<<after.value()->last_write_time
      <<" CHANGE_BEFORE="<<before.value()->change_time<<" CHANGE_AFTER="<<after.value()->change_time<<'\n';
  // Retain both the exact test copy and any registry-created sidecars as evidence.
  return verified && ytec::bootrepair::equivalent_bcd_store_file_identity(*before.value(),*after.value())?0:1;
}
int retain_exact_prior_backup(const ytec::diskmodel::DiskInfo& target,const bool flush=false,const bool root_backup=false){
  std::cout<<"RETAIN_PHASE=volume_observation\n";
  auto volumes=ytec::bootrepair::enumerate_windows_boot_volumes_read_only();if(!volumes){print_error(volumes.error());}check(volumes.has_value(),"exact native target volume observations");
  auto api=ytec::bootrepair::make_windows_system_volume_mount_api();
  std::optional<ytec::bootrepair::TemporarySystemVolumeMount> temporary_mount;
  std::filesystem::path root;
  std::vector<const ytec::diskmodel::PartitionInfo*> active;
  for(const auto& partition:target.partitions){if(partition.bootable){active.push_back(&partition);}}
  std::cout<<"RETAIN_EXPECTED_DISK="<<target.disk_number<<" RETAIN_ACTIVE_COUNT="<<active.size()<<'\n';
  check(active.size()==1U && active.front()->offset_bytes==1048576ULL && active.front()->size_bytes==524288000ULL,"exact owned active system partition range");
  std::vector<const ytec::bootrepair::BootVolumeObservation*> matches;
  for(const auto& volume:volumes.value()){
    if(volume.location.disk_number==target.disk_number && volume.location.starting_offset==active.front()->offset_bytes &&
        volume.location.extent_length==active.front()->size_bytes){matches.push_back(&volume);}
  }
  // The observed failure was zero published target volumes immediately after
  // online. Retry only absence, with stable identity and unchanged layout
  // checked before every bounded retry; ambiguity is never retried.
  const auto expected=ytec::diskmodel::make_stable_disk_identity(target,false);check(expected.has_value(),"stable retention target identity");
  auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();
  for(unsigned int attempt=0U;matches.empty() && attempt<20U;++attempt){
    const auto current=ytec::diskmodel::reidentify_physical_target(expected.value(),{.first_step_acknowledged=true,.typed_token=L"OK"},*inventory);
    check(current && current.value().target.disk_number==target.disk_number && current.value().target.partitions.size()==target.partitions.size(),"same online target before volume publication retry");
    for(std::size_t i=0U;i<target.partitions.size();++i){
      const auto& before=target.partitions[i];const auto& after=current.value().target.partitions[i];
      check(before.offset_bytes==after.offset_bytes && before.size_bytes==after.size_bytes && before.type==after.type &&
          before.style==after.style && before.bootable==after.bootable,"unchanged target geometry before volume publication retry");
    }
    Sleep(100U);volumes=ytec::bootrepair::enumerate_windows_boot_volumes_read_only();check(volumes.has_value(),"native target volume retry observation");
    matches.clear();
    for(const auto& candidate:volumes.value()){
      if(candidate.location.disk_number==target.disk_number && candidate.location.starting_offset==active.front()->offset_bytes &&
          candidate.location.extent_length==active.front()->size_bytes){matches.push_back(&candidate);}
    }
  }
  std::cout<<"RETAIN_VOLUME_MATCH_COUNT="<<matches.size()<<'\n';
  check(matches.size()==1U && matches.front()->location.file_system==L"NTFS","exact target active NTFS volume");
  const auto& volume=*matches.front();
  std::cout<<"RETAIN_EXISTING_MOUNT_COUNT="<<volume.mount_points.size()<<'\n';
  if(!volume.mount_points.empty()){
    check(volume.mount_points.size()==1U && volume.mount_points.front().size()==3U &&
        volume.mount_points.front()[1]==L':' && volume.mount_points.front()[2]==L'\\',"only one existing drive-letter root accepted");
    const auto inspected=api->inspect(volume.mount_points.front(),volume.volume_name,volume.location);
    if(!inspected){print_error(inspected.error());}check(inspected.has_value(),"existing root independently bound to the same target volume and partition");
    root=volume.mount_points.front();
  }else{
  const DWORD mask=GetLogicalDrives();check(mask!=0U,"native occupied drive letters");std::wstring occupied;
  for(unsigned int i=0;i<26U;++i){if((mask&(1UL<<i))!=0U){occupied.push_back(static_cast<wchar_t>(L'A'+i));}}
  const auto plan=ytec::bootrepair::plan_temporary_system_volume_mount(target,ytec::bootrepair::BcdBootFirmware::bios,volumes.value(),occupied);
  std::cout<<"RETAIN_PHASE=mount_plan\n";if(!plan){print_error(plan.error());}
  check(plan.has_value(),"exact target active NTFS partition mount plan");
  auto mounted=ytec::bootrepair::TemporarySystemVolumeMount::acquire(plan.value(),*api);if(!mounted){print_error(mounted.error());}check(mounted.has_value(),"verified temporary target system mount");
  temporary_mount.emplace(mounted.take_value());root=temporary_mount->root();
  }
  ytec::clonecore::UniqueHandle flush_volume;
  if(flush){
    const auto device=L"\\\\.\\"+root.wstring().substr(0U,2U);
    flush_volume.reset(CreateFileW(device.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(static_cast<bool>(flush_volume),"exact target filesystem flush handle");
    std::vector<std::byte> response(sizeof(VOLUME_DISK_EXTENTS)+sizeof(DISK_EXTENT)*4U);DWORD bytes{};
    check(DeviceIoControl(flush_volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0U,response.data(),static_cast<DWORD>(response.size()),&bytes,nullptr)!=FALSE && bytes>=sizeof(VOLUME_DISK_EXTENTS),"independent actual flush-root extent");
    const auto* extents=reinterpret_cast<const VOLUME_DISK_EXTENTS*>(response.data());
    check(extents->NumberOfDiskExtents==1U && extents->Extents[0].DiskNumber==target.disk_number &&
        extents->Extents[0].StartingOffset.QuadPart==static_cast<LONGLONG>(volume.location.starting_offset) &&
        extents->Extents[0].ExtentLength.QuadPart==static_cast<LONGLONG>(volume.location.extent_length),"flush handle must be the exact target partition, never a source volume");
  }
  std::cout<<"RETAIN_PHASE=backup_observation\n";
  auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto source=root/(root_backup?L"BCD.ytec-rebuild-backup":L"Boot/BCD.ytec-rebuild-backup");
  const auto directory=root_backup?L"Y-TEC-Diagnostic-Root-Backup-v306":(flush?L"Y-TEC-Diagnostic-Backup-v300":L"Y-TEC-Diagnostic-Backup-v284");
  const auto destination_parent=root/directory;
  const auto destination=destination_parent/L"BCD.ytec-rebuild-backup";
  const auto before=fs->observe_regular_file_identity(source.wstring());
  if(!before){print_error(before.error());}
  const auto named_before=fs->observe_regular_file_identity(volume.volume_name+(root_backup?L"BCD.ytec-rebuild-backup":L"Boot\\BCD.ytec-rebuild-backup"));
  check(before && before.value() && named_before && named_before.value() &&
      ytec::bootrepair::equivalent_bcd_store_file_identity(*before.value(),*named_before.value()),"drive-root and GUID source identities must agree before any retention rename");
  check(before && before.value() && before.value()->length<=1024U*1024U,"bounded ordinary owned prior BCD backup");
  const auto read_bytes=[](const std::filesystem::path& path,std::uint64_t length){
    std::ifstream stream(path,std::ios::binary);check(stream.is_open(),"open only owned diagnostic BCD bytes");
    std::vector<char> bytes(static_cast<std::size_t>(length));stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    check(stream.gcount()==static_cast<std::streamsize>(bytes.size()),"complete retained BCD bytes");return bytes;
  };
  const auto bytes=read_bytes(source,before.value()->length);
  std::cout<<"RETAIN_PHASE=fresh_retention_directory\n";
  check(std::filesystem::create_directory(destination_parent),"fresh same-target diagnostic backup directory");
  const auto moved=fs->move_file_no_replace(source.wstring(),destination.wstring(),*before.value());
  std::cout<<"RETAIN_PHASE=rename_readback\n";
  if(!moved){print_error(moved.error());check(false,"exact prior backup retention rename");}
  const auto after=fs->observe_regular_file_identity(destination.wstring());
  check(after && after.value() && after.value()->file_id==before.value()->file_id &&
      after.value()->volume_serial_number==before.value()->volume_serial_number && after.value()->length==before.value()->length &&
      read_bytes(destination,after.value()->length)==bytes && !std::filesystem::exists(source),"same file object and complete bytes retained outside serviced Boot directory");
  const auto named_after=fs->observe_regular_file_identity(volume.volume_name+directory+L"\\BCD.ytec-rebuild-backup");
  check(named_after && named_after.value() && ytec::bootrepair::equivalent_bcd_store_file_identity(*after.value(),*named_after.value()),"retention readback must agree through the actual GUID namespace before offline");
  if(flush){check(FlushFileBuffers(flush_volume.get())!=FALSE,"flush exact target filesystem metadata before offline");flush_volume.reset();std::cout<<"TARGET_FILESYSTEM_FLUSHED\n";}
  if(temporary_mount){const auto released=temporary_mount->release();check(released.has_value(),"explicit diagnostic target mount release");}
  std::cout<<"PRIOR_BACKUP_RETAINED_SAME_OBJECT_AND_BYTES; no full clone acceptance\n";return 0;
}
int flush_exact_target_system_volume(const ytec::diskmodel::DiskInfo& target){
  const auto volumes=ytec::bootrepair::enumerate_windows_boot_volumes_read_only();check(volumes.has_value(),"exact target flush volume observations");
  std::size_t matched{};
  for(const auto& volume:volumes.value()){
    if(volume.location.disk_number!=target.disk_number || volume.location.starting_offset!=1048576ULL || volume.location.extent_length!=524288000ULL){continue;}
    ++matched;auto name=volume.volume_name;check(!name.empty() && name.back()==L'\\',"canonical volume root");name.pop_back();
    ytec::clonecore::UniqueHandle handle(CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(static_cast<bool>(handle),"open exact target system volume for flush");
    std::vector<std::byte> response(sizeof(VOLUME_DISK_EXTENTS)+sizeof(DISK_EXTENT)*4U);DWORD bytes{};
    check(DeviceIoControl(handle.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0U,response.data(),static_cast<DWORD>(response.size()),&bytes,nullptr)!=FALSE && bytes>=sizeof(VOLUME_DISK_EXTENTS),"independent flush volume binding");
    const auto* extents=reinterpret_cast<const VOLUME_DISK_EXTENTS*>(response.data());
    check(extents->NumberOfDiskExtents==1U && extents->Extents[0].DiskNumber==target.disk_number && extents->Extents[0].StartingOffset.QuadPart==1048576LL && extents->Extents[0].ExtentLength.QuadPart==524288000LL,"only exact target active partition may be flushed");
    auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
    const auto before=fs->observe_regular_file_identity(volume.volume_name+L"BCD.ytec-rebuild-backup");check(before.has_value(),"backup observation immediately before diagnostic flush");
    std::cout<<"BACKUP_PRESENT_BEFORE_OFFLINE="<<before.value().has_value()<<'\n';
    check(FlushFileBuffers(handle.get())!=FALSE,"diagnostic exact target filesystem flush");
    std::cout<<"EXACT_TARGET_SYSTEM_FILESYSTEM_FLUSHED\n";
  }
  check(matched==1U,"unique target flush system volume");return 0;
}
int inspect_owned_target_bcd_files(const ytec::diskmodel::DiskInfo& target){
  const auto volumes=ytec::bootrepair::enumerate_windows_boot_volumes_read_only();check(volumes.has_value(),"read-only target volume inspection");
  auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  for(const auto& volume:volumes.value()){
    if(volume.location.disk_number!=target.disk_number){continue;}
    std::cout<<"TARGET_BCD_PARTITION_OFFSET="<<volume.location.starting_offset<<" MOUNTS="<<volume.mount_points.size()<<'\n';
    for(const auto& point:volume.mount_points){
      if(point.size()!=3U || point[1]!=L':' || point[2]!=L'\\'){continue;}
      std::vector<wchar_t> forward(32768U,L'\0');
      const bool queried=GetVolumeNameForVolumeMountPointW(point.c_str(),forward.data(),static_cast<DWORD>(forward.size()))!=FALSE;
      std::cout<<"ROOT_FORWARD_QUERY="<<queried<<" ROOT_FORWARD_MATCH="<<(queried && CompareStringOrdinal(forward.data(),-1,volume.volume_name.c_str(),-1,TRUE)==CSTR_EQUAL)<<'\n';
      const auto device=L"\\\\.\\"+point.substr(0U,2U);
      HANDLE handle=CreateFileW(device.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr);
      check(handle!=INVALID_HANDLE_VALUE,"read-only actual drive-root device");
      std::vector<std::byte> response(sizeof(VOLUME_DISK_EXTENTS)+sizeof(DISK_EXTENT)*4U);DWORD bytes{};
      const BOOL got=DeviceIoControl(handle,IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0U,response.data(),static_cast<DWORD>(response.size()),&bytes,nullptr);
      CloseHandle(handle);check(got!=FALSE && bytes>=sizeof(VOLUME_DISK_EXTENTS),"actual root single-disk extent observation");
      const auto* extents=reinterpret_cast<const VOLUME_DISK_EXTENTS*>(response.data());check(extents->NumberOfDiskExtents==1U,"single actual-root extent only");
      std::cout<<"ROOT_ACTUAL_DISK="<<extents->Extents[0].DiskNumber<<" EXPECTED_DISK="<<target.disk_number
          <<" ROOT_ACTUAL_OFFSET="<<extents->Extents[0].StartingOffset.QuadPart<<'\n';
      for(const auto& relative:{L"Boot\\BCD.ytec-rebuild-backup",L"Y-TEC-Diagnostic-Backup-v284\\BCD.ytec-rebuild-backup"}){
        const auto direct=fs->observe_regular_file_identity(point+relative);const auto named=fs->observe_regular_file_identity(volume.volume_name+relative);
        check(direct && named,"both current root namespaces observed read-only");
        std::cout<<"ROOT_DIRECT_PRESENT="<<direct.value().has_value()<<" ROOT_GUID_PRESENT="<<named.value().has_value()
            <<" RETAINED="<<std::wstring(relative).starts_with(L"Y-TEC-")<<'\n';
        if(direct.value() && named.value()){
          std::cout<<"ROOT_FILE_VOLUME_SAME="<<(direct.value()->volume_serial_number==named.value()->volume_serial_number)
              <<" ROOT_FILE_ID_SAME="<<(direct.value()->file_id==named.value()->file_id)<<'\n';
        }
      }
    }
    const auto boot=volume.volume_name+L"Boot";const DWORD attributes=GetFileAttributesW(boot.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES){check(GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND,"known missing target Boot directory only");std::cout<<"BOOT_DIRECTORY_ABSENT\n";continue;}
    check((attributes&FILE_ATTRIBUTE_DIRECTORY)!=0U && (attributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U,"ordinary target Boot directory only");
    for(const auto& relative:{L"Boot\\BCD",L"Boot\\BCD.ytec-rebuild-backup",L"Y-TEC-Diagnostic-Backup-v284\\BCD.ytec-rebuild-backup"}){
      const auto identity=fs->observe_regular_file_identity(volume.volume_name+relative);
      check(identity.has_value(),"read-only exact target BCD identity");
      const bool retained=std::wstring(relative).starts_with(L"Y-TEC-");const bool backup=std::wstring(relative).ends_with(L".ytec-rebuild-backup");
      std::cout<<"BCD_PRESENT="<<identity.value().has_value()<<" BACKUP="<<backup<<" RETAINED="<<retained;
      if(identity.value()){std::cout<<" LENGTH="<<identity.value()->length;}std::cout<<'\n';
    }
  }
  return 0;
}
}
int wmain(int argc,wchar_t** argv){try{
  std::vector<wchar_t> module(32768U,L'\0');const DWORD n=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
  check(n>0U && n<module.size() && CompareStringOrdinal(module.data(),-1,L"R:\\Y-TEC-Test\\System-Window-Package-v250\\boot-diagnostic-v334.exe",-1,TRUE)==CSTR_EQUAL,"exact isolated boot diagnostic path");
  std::ifstream marker(L"C:\\Y-TEC-Test\\System-Corpus-v247\\owned-source.txt",std::ios::binary);
  check(std::string((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>())=="Y-TEC VM14 owned synthetic system clone source v247","owned original source marker");
  if(argc==2 && std::wstring(argv[1])==L"--owned-hive-characterization"){return characterize_owned_hive();}

  const bool retain=argc==2 && std::wstring(argv[1])==L"--retain-owned-prior-backup";
  const bool retain_flushed=argc==2 && std::wstring(argv[1])==L"--retain-flushed-prior-backup";
  const bool retain_root=argc==2 && std::wstring(argv[1])==L"--retain-flushed-root-backup";
  const bool flush_finalizer=argc==2 && std::wstring(argv[1])==L"--flush-finalizer";
  const bool inspect=argc==2 && std::wstring(argv[1])==L"--inspect-owned-bcd-files";
  check(argc==1 || retain || retain_flushed || retain_root || flush_finalizer || inspect,"only reviewed diagnostic modes allowed");
  auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();auto report=inventory->enumerate();check(report && report.value().issues.empty(),"native inventory");
  check(std::count_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";})==1,"unique original failed system target");
  const auto target=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";});
  check(target->size_bytes==51539607552ULL && !target->is_system_disk && target->offline.value_or(false) &&
      target->partition_style==ytec::diskmodel::PartitionStyle::mbr && target->partitions.size()==3U,"exact offline MBR failed target");
  auto identity=ytec::diskmodel::make_stable_disk_identity(*target,false);check(identity.has_value(),"stable target identity");
  const ytec::clonecore::TargetConfirmation confirmation{.first_step_acknowledged=true,.typed_token=L"OK"};
  auto online=ytec::diskmodel::set_verified_physical_target_offline_with_windows_apis(identity.value(),confirmation,false);
  if(!online){std::cout<<"ONLINE FAILURE\n";print_error(online.error());return 1;}
  int result=1;
  try{
    if(retain){result=retain_exact_prior_backup(*target);}
    else if(retain_flushed){result=retain_exact_prior_backup(*target,true);}
    else if(retain_root){result=retain_exact_prior_backup(*target,true,true);}
    else if(inspect){result=inspect_owned_target_bcd_files(*target);}
    else{
    auto service=ytec::bootrepair::make_windows_clone_boot_finalization_service(*inventory);
    auto done=service->execute({.expected_target=identity.value(),.expected_style=ytec::diskmodel::PartitionStyle::mbr});
    if(done){if(flush_finalizer){flush_exact_target_system_volume(*target);}result=0;std::cout<<"BOOT FINALIZER DIAGNOSTIC PASS; original full clone remains failed\n";}
    else{std::cout<<"BOOT FINALIZER DIAGNOSTIC FAILURE\n";print_error(done.error());}
    }
  }catch(const std::exception& exception){
    result=1;
    const std::string text=exception.what();
    const bool ascii=text.size()<=512U && std::all_of(text.begin(),text.end(),[](unsigned char c){return c<128U;});
    print_error({.code=ytec::clonecore::ErrorCode::internal_error,.native_code=ERROR_INVALID_STATE,
        .operation=L"VM診断チェック",.message=ascii?std::wstring(text.begin(),text.end()):L"診断チェックで停止しました。"});
  }catch(...){result=1;std::cout<<"BOOT FINALIZER EXCEPTION; original clone remains failed\n";}
  auto offline=ytec::diskmodel::set_verified_physical_target_offline_with_windows_apis(identity.value(),confirmation,true);
  if(!offline){std::cout<<"OFFLINE FAILURE\n";print_error(offline.error());return 1;}
  std::cout<<"TARGET OFFLINE RESTORED\n";return result;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
