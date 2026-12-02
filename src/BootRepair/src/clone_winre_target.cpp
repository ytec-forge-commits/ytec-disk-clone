#include "ytec/bootrepair/clone_winre_target.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"

#include <Windows.h>
#include <combaseapi.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <optional>

namespace ytec::bootrepair {
namespace {
using R=clonecore::Result<WindowsClonedWinRePreparationRequest>;
bool equal(std::wstring_view a,std::wstring_view b) {
  return a.size()==b.size() && _wcsnicmp(a.data(),b.data(),a.size())==0;
}
clonecore::Error invalid() {
  return {.code=clonecore::ErrorCode::unsupported_layout,.native_code=ERROR_INVALID_DATA,
      .operation=L"WinRE target layout bridge",
      .message=L"確認済みのコピー先構成と回復環境の対応を一意に検証できません"};
}
std::optional<BcdDeviceGuid> guid(std::wstring_view text) {
  if(text.size()!=38 || text.front()!=L'{' || text.back()!=L'}')return {};
  for(std::size_t i=1;i<37;++i) {
    if(i==9 || i==14 || i==19 || i==24) {if(text[i]!=L'-')return {};}
    else if(!((text[i]>=L'0'&&text[i]<=L'9') || (text[i]>=L'a'&&text[i]<=L'f') ||
        (text[i]>=L'A'&&text[i]<=L'F')))return {};
  }
  GUID native{};const std::wstring terminated(text);
  if(FAILED(CLSIDFromString(terminated.c_str(),&native)))return {};
  BcdDeviceGuid result{};static_assert(sizeof(native)==result.size());
  std::memcpy(result.data(),&native,result.size());
  if(std::all_of(result.begin(),result.end(),[](auto b){return b==std::byte{};}))return {};
  return result;
}
bool volume_root(std::wstring_view text) {
  return text.size()==49 && equal(text.substr(0,10),L"\\\\?\\Volume") &&
      text.back()==L'\\' && guid(text.substr(10,38)).has_value();
}
bool same_extent(const BootRepairVolumeLocation& a,const diskmodel::DiskInfo& disk,
    const diskmodel::PartitionInfo& p) {
  return a.disk_number==disk.disk_number && a.starting_offset==p.offset_bytes && a.extent_length==p.size_bytes;
}
std::optional<std::uint32_t> signature(std::wstring_view text) {
  if(text.size()!=10 || !equal(text.substr(0,2),L"0x"))return {};
  std::uint32_t result{};
  for(auto c:text.substr(2)) {
    unsigned digit{};
    if(c>=L'0'&&c<=L'9')digit=static_cast<unsigned>(c-L'0');
    else if(c>=L'a'&&c<=L'f')digit=static_cast<unsigned>(c-L'a'+10);
    else if(c>=L'A'&&c<=L'F')digit=static_cast<unsigned>(c-L'A'+10);
    else return {};
    result=(result<<4U)|digit;
  }
  return result==0?std::nullopt:std::optional(result);
}
constexpr std::wstring_view basic=L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}";
constexpr std::wstring_view recovery_type=L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}";
constexpr std::wstring_view esp=L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}";
bool same_reviewed_target(const diskmodel::DiskInfo& a,const diskmodel::DiskInfo& b) {
  if(a.disk_number!=b.disk_number || a.is_system_disk!=b.is_system_disk || a.partition_style!=b.partition_style ||
      !equal(a.disk_identifier,b.disk_identifier) || a.size_bytes!=b.size_bytes || a.sector_count!=b.sector_count ||
      a.logical_sector_size!=b.logical_sector_size || a.physical_sector_size!=b.physical_sector_size ||
      a.bus_type!=b.bus_type || a.offline!=b.offline || a.read_only!=b.read_only || a.removable!=b.removable ||
      a.partitions.size()!=b.partitions.size())return false;
  for(std::size_t i=0;i<a.partitions.size();++i) {
    const auto& p=a.partitions[i];const auto& q=b.partitions[i];
    if(p.number!=q.number || p.offset_bytes!=q.offset_bytes || p.size_bytes!=q.size_bytes || p.style!=q.style ||
        !equal(p.type,q.type) || !equal(p.identifier,q.identifier) || p.name!=q.name || p.bootable!=q.bootable)return false;
  }
  return true;
}
}  // namespace
clonecore::Status validate_cloned_winre_root_observation(
    std::wstring_view expected_root,std::wstring_view observed_handle_path) {
  if(observed_handle_path.size()!=48 && observed_handle_path.size()!=49)
    return clonecore::Status::failure(invalid());
  std::wstring observed(observed_handle_path);
  if(observed.size()==48)observed.push_back(L'\\');
  if(!volume_root(expected_root) || !volume_root(observed) || !equal(expected_root,observed))
    return clonecore::Status::failure(invalid());
  return clonecore::success_status();
}
clonecore::Result<WindowsClonedWinRePreparationRequest>
build_cloned_winre_target_request(const ClonedWinReTargetLayoutRequest& request) {
  const auto& disk=request.observed_target;const auto& source=request.source;
  if(source.enablement!=WinReEnablement::enabled || !source.source.is_system_disk ||
      !source.registered_partition_offset || !source.registered_path_kind ||
      source.windows_partition_offset==0 || source.windows_partition_offset>=source.source.size_bytes ||
      *source.registered_partition_offset==0 || *source.registered_partition_offset>=source.source.size_bytes ||
      request.expected_target.is_system_disk || disk.is_system_disk ||
      disk.disk_number!=request.expected_target.disk_number || disk.offline!=false || disk.read_only!=false || disk.removable!=false ||
      disk.partitions.empty() || disk.partitions.size()>128 || request.volume_roots.empty() || request.volume_roots.size()>1024 ||
      (disk.partition_style!=diskmodel::PartitionStyle::mbr && disk.partition_style!=diskmodel::PartitionStyle::gpt) ||
      std::all_of(request.transaction_id.begin(),request.transaction_id.end(),[](auto b){return b==std::byte{};}))
    return R::failure(invalid());
  auto identity=diskmodel::make_stable_disk_identity(disk,disk.is_system_disk);
  if(!identity)return R::failure(identity.error());
  const auto selection=clonecore::validate_clone_selection(source.source,source.source,request.expected_target,identity.value());
  if(!selection)return R::failure(selection.error());
  const auto fresh_recovery=guid(request.new_recovery_guid),fresh_options=guid(request.new_options_guid);
  if(!fresh_recovery || !fresh_options || *fresh_recovery==*fresh_options)return R::failure(invalid());
  const bool gpt=disk.partition_style==diskmodel::PartitionStyle::gpt;
  const auto disk_guid=gpt?guid(disk.disk_identifier):std::nullopt;
  const auto mbr=gpt?std::nullopt:signature(disk.disk_identifier);
  if((gpt&&!disk_guid) || (!gpt&&!mbr))return R::failure(invalid());
  const auto sector=disk.logical_sector_size;
  if((sector!=512 && sector!=4096) || disk.size_bytes%sector!=0 ||
      disk.sector_count!=disk.size_bytes/sector || source.windows_partition_offset%sector!=0 ||
      *source.registered_partition_offset%sector!=0)return R::failure(invalid());
  std::vector<const diskmodel::PartitionInfo*> ordered;
  const diskmodel::PartitionInfo *windows=nullptr,*recovery=nullptr,*system=nullptr;
  unsigned system_candidates{};
  for(const auto& p:disk.partitions) {
    if(p.number==0 || p.offset_bytes==0 || p.size_bytes==0 || p.style!=disk.partition_style ||
        p.offset_bytes%sector!=0 || p.size_bytes%sector!=0 || p.offset_bytes>disk.size_bytes ||
        p.size_bytes>disk.size_bytes-p.offset_bytes)return R::failure(invalid());
    for(const auto* prior:ordered) {
      if(prior->number==p.number || (gpt&&equal(prior->identifier,p.identifier)))return R::failure(invalid());
    }
    if(gpt && !guid(p.identifier))return R::failure(invalid());
    ordered.push_back(&p);
    if(p.offset_bytes==source.windows_partition_offset)windows=&p;
    if(p.offset_bytes==*source.registered_partition_offset)recovery=&p;
    const bool candidate=gpt?equal(p.type,esp):p.bootable;
    if(candidate) {
      ++system_candidates;
      if(p.offset_bytes==request.system_partition_offset && (gpt||equal(p.type,L"0x07")))system=&p;
    }
  }
  std::sort(ordered.begin(),ordered.end(),[](const auto* a,const auto* b){return a->offset_bytes<b->offset_bytes;});
  for(std::size_t i=1;i<ordered.size();++i) {
    if(ordered[i-1]->size_bytes>ordered[i]->offset_bytes-ordered[i-1]->offset_bytes)return R::failure(invalid());
  }
  if(!windows || !recovery || !system || system_candidates!=1 ||
      !(gpt?equal(windows->type,basic):equal(windows->type,L"0x07")) ||
      !(gpt?(equal(recovery->type,basic)||equal(recovery->type,recovery_type)):
          (equal(recovery->type,L"0x07")||equal(recovery->type,L"0x27"))))return R::failure(invalid());
  std::wstring directory;
  if(*source.registered_path_kind==WinReRegisteredPathKind::recovery_windows_re)directory=L"\\Recovery\\WindowsRE";
  else if(*source.registered_path_kind==WinReRegisteredPathKind::windows_system32_recovery && windows==recovery)
    directory=L"\\Windows\\System32\\Recovery";
  else return R::failure(invalid());
  WindowsClonedWinRePreparationRequest result;
  result.transaction_id=request.transaction_id;result.target=request.expected_target;result.source=source;
  const std::array<const diskmodel::PartitionInfo*,3> roles{system,windows,recovery};
  for(std::size_t i=0;i<roles.size();++i) {
    const WinReMetadataDirectoryBinding* match=nullptr;
    for(const auto& v:request.volume_roots) {
      if(!same_extent(v.location,disk,*roles[i]))continue;
      if(match)return R::failure(invalid());match=&v;
    }
    if(!match || !volume_root(match->volume_name) || !match->relative_directory.empty() || match->volume_serial_number==0 ||
        !equal(match->location.file_system,i==0&&gpt?L"FAT32":L"NTFS"))return R::failure(invalid());
    result.directories[i]=*match;
    for(const auto& v:request.volume_roots) {
      if(equal(v.volume_name,match->volume_name) && !same_extent(v.location,disk,*roles[i]))return R::failure(invalid());
    }
  }
  result.directories[0].relative_directory=gpt?L"EFI\\Microsoft\\Boot":L"Boot";
  const auto reference=[&](const diskmodel::PartitionInfo& p)->BcdPartitionReference {
    if(!gpt)return BcdMbrPartitionReference{*mbr,p.offset_bytes};
    return BcdGptPartitionReference{*disk_guid,*guid(p.identifier)};
  };
  result.logical={.windows_partition=reference(*windows),.recovery_partition=reference(*recovery),
      .firmware=gpt?BcdBootFirmware::uefi:BcdBootFirmware::bios,.recovery_directory=std::move(directory),
      .new_recovery_guid=request.new_recovery_guid,.new_options_guid=request.new_options_guid};
  return R::success(std::move(result));
}
clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_target(const ClonedWinReTargetLayoutRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  auto mapped=build_cloned_winre_target_request(request);
  if(!mapped)return clonecore::Result<WindowsWinRePreparedMetadata>::failure(mapped.error());
  return prepare_windows_cloned_winre_metadata(mapped.value(),guard);
}
clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_target_from_selection(const CloneSourceWinReState& source,
    const clonecore::StableDiskIdentity& expected_target,const diskmodel::DiskInfo& reviewed_target,
    std::uint64_t system_partition_offset,IWinReRegistrationTargetGuard& guard) {
  using Prepared=clonecore::Result<WindowsWinRePreparedMetadata>;
  if(source.enablement!=WinReEnablement::enabled || !source.source.is_system_disk ||
      !source.registered_partition_offset || !source.registered_path_kind || source.windows_partition_offset==0 ||
      expected_target.is_system_disk || reviewed_target.is_system_disk ||
      reviewed_target.disk_number!=expected_target.disk_number || reviewed_target.offline!=false ||
      reviewed_target.read_only!=false || reviewed_target.removable!=false || system_partition_offset==0)
    return Prepared::failure(invalid());
  const auto reviewed_identity=diskmodel::make_stable_disk_identity(reviewed_target,false);
  if(!reviewed_identity)return Prepared::failure(reviewed_identity.error());
  const auto separated=clonecore::validate_clone_selection(source.source,source.source,expected_target,reviewed_identity.value());
  if(!separated)return Prepared::failure(separated.error());
  auto proof=guard.revalidate_target();if(!proof)return Prepared::failure(proof.error());
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  if(!inventory)return Prepared::failure(invalid());
  const auto revalidate=[&]()->clonecore::Status {
    auto checked=guard.revalidate_target();if(!checked)return checked;
    auto observed=diskmodel::reidentify_read_only_physical_disk(expected_target,*inventory);
    if(!observed)return clonecore::Status::failure(observed.error());
    if(!same_reviewed_target(reviewed_target,observed.value().observed))return clonecore::Status::failure(invalid());
    return guard.revalidate_target();
  };
  proof=revalidate();if(!proof)return Prepared::failure(proof.error());
  auto volumes=enumerate_windows_boot_volumes_read_only();
  if(!volumes)return Prepared::failure(volumes.error());
  ClonedWinReTargetLayoutRequest request;
  request.source=source;request.expected_target=expected_target;request.observed_target=reviewed_target;
  request.system_partition_offset=system_partition_offset;
  for(const auto& v:volumes.value()) {
    if(v.location.disk_number!=expected_target.disk_number ||
        (v.location.starting_offset!=system_partition_offset && v.location.starting_offset!=source.windows_partition_offset &&
         v.location.starting_offset!=*source.registered_partition_offset))continue;
    if(!volume_root(v.volume_name))return Prepared::failure(invalid());
    proof=revalidate();if(!proof)return Prepared::failure(proof.error());
    clonecore::UniqueHandle root(CreateFileW(v.volume_name.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!root)return Prepared::failure(clonecore::make_win32_error(clonecore::ErrorCode::io_failed,
        L"WinRE target volume root observation",GetLastError()));
    FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_ID_INFO id{};
    if(!GetFileInformationByHandleEx(root.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)) ||
        !GetFileInformationByHandleEx(root.get(),FileIdInfo,&id,sizeof(id)))
      return Prepared::failure(clonecore::make_win32_error(clonecore::ErrorCode::query_failed,
          L"WinRE target root identity",GetLastError()));
    if((attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)==0 ||
        (attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0 || id.VolumeSerialNumber==0)
      return Prepared::failure(invalid());
    std::array<wchar_t,128> path{};
    const auto n=GetFinalPathNameByHandleW(root.get(),path.data(),static_cast<DWORD>(path.size()),VOLUME_NAME_GUID|FILE_NAME_NORMALIZED);
    if(n==0)return Prepared::failure(clonecore::make_win32_error(clonecore::ErrorCode::query_failed,
        L"WinRE target canonical root",GetLastError()));
    if(n>=path.size())return Prepared::failure(invalid());
    const auto named=validate_cloned_winre_root_observation(v.volume_name,std::wstring_view(path.data(),n));
    if(!named)return Prepared::failure(named.error());
    proof=revalidate();if(!proof)return Prepared::failure(proof.error());
    request.volume_roots.push_back({v.volume_name,v.location,id.VolumeSerialNumber,L""});
  }
  proof=revalidate();if(!proof)return Prepared::failure(proof.error());
  std::array<GUID,3> ids{};
  for(auto& id:ids) {
    const auto status=CoCreateGuid(&id);
    if(FAILED(status))return Prepared::failure({.code=clonecore::ErrorCode::query_failed,
        .native_code=static_cast<std::uint32_t>(status),.operation=L"Fresh WinRE transaction ID"});
  }
  static_assert(sizeof(ids[0])==request.transaction_id.size());
  std::memcpy(request.transaction_id.data(),&ids[0],request.transaction_id.size());
  std::array<wchar_t,39> recovery{},options{};
  if(StringFromGUID2(ids[1],recovery.data(),static_cast<int>(recovery.size()))!=39 ||
      StringFromGUID2(ids[2],options.data(),static_cast<int>(options.size()))!=39)return Prepared::failure(invalid());
  request.new_recovery_guid=recovery.data();request.new_options_guid=options.data();
  proof=revalidate();if(!proof)return Prepared::failure(proof.error());
  return prepare_windows_cloned_winre_target(request,guard);
}
}  // namespace ytec::bootrepair
