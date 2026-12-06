#include "ytec/bootrepair/winre_metadata_windows.h"
#include "ytec/bootrepair/clone_source_winre_snapshot.h"
#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/bootrepair/winre_bcd_stage_windows.h"
#include "windows_metadata_primitives.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/diskmodel/physical_disk.h"

#include <winioctl.h>
#include <objbase.h>
#include <sddl.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace ytec::bootrepair {
clonecore::Result<std::unique_ptr<IWindowsWinReBcdStage>>
prepare_windows_winre_bcd_stage(const WindowsWinReBcdStageRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  auto trust=make_windows_authenticode_verifier();auto runner=make_windows_servicing_process_runner();
  return prepare_windows_winre_bcd_stage(request,guard,*trust,*runner);
}
namespace {
using clonecore::Result;
using clonecore::Status;
using clonecore::UniqueHandle;

clonecore::Error rejected(DWORD code=ERROR_REVISION_MISMATCH) {
  return {.code=clonecore::ErrorCode::verification_failed,.native_code=code,
    .operation=L"WinRE metadata held session",
    .message=L"対象volume、保持fileまたは配置を確認できません。 / Target volume, held file or placement could not be verified."};
}
clonecore::Error os_error() {
  return clonecore::make_win32_error(clonecore::ErrorCode::io_failed,
      L"WinRE metadata held session",GetLastError());
}
bool equal_text(std::wstring_view a,std::wstring_view b) {
  return a.size()==b.size() && _wcsnicmp(a.data(),b.data(),a.size())==0;
}
bool same_object(const BcdStoreFileIdentity& a,const BcdStoreFileIdentity& b) {
  return a.volume_serial_number==b.volume_serial_number && a.file_id==b.file_id;
}
bool same_file(const WinReMetadataFile& a,const WinReMetadataFile& b) {
  return same_object(a.identity,b.identity) && a.identity.length==b.identity.length &&
    a.identity.last_write_time==b.identity.last_write_time && a.sha256==b.sha256;
}
bool safe_component(std::wstring_view s) {
  return !s.empty() && s.size()<=255U && s!=L"." && s!=L".." &&
    s.back()!=L'.' && s.back()!=L' ' &&
    std::none_of(s.begin(),s.end(),[](wchar_t ch){return ch<32 ||
      std::wstring_view(L"\\/:*?\"<>|").find(ch)!=std::wstring_view::npos;});
}
bool valid_volume(std::wstring_view s) {
  if(s.size()!=49U || !s.starts_with(L"\\\\?\\Volume{") || !s.ends_with(L"}\\"))return false;
  for(std::size_t i=11U;i<47U;++i){
    const auto j=i-11U;
    if(j==8U||j==13U||j==18U||j==23U){if(s[i]!=L'-')return false;}
    else if(std::wstring_view(L"0123456789abcdefABCDEF").find(s[i])==std::wstring_view::npos)return false;
  }
  return true;
}
Result<std::wstring> final_path(HANDLE handle) {
  constexpr DWORD flags=FILE_NAME_NORMALIZED|VOLUME_NAME_GUID;
  const DWORD n=GetFinalPathNameByHandleW(handle,nullptr,0U,flags);
  if(n==0U)return Result<std::wstring>::failure(os_error());
  if(n>32768U)return Result<std::wstring>::failure(rejected(ERROR_FILENAME_EXCED_RANGE));
  std::vector<wchar_t> buffer(static_cast<std::size_t>(n)+1U);
  const DWORD got=GetFinalPathNameByHandleW(handle,buffer.data(),static_cast<DWORD>(buffer.size()),flags);
  if(got==0U)return Result<std::wstring>::failure(os_error());
  if(got>=buffer.size())return Result<std::wstring>::failure(rejected(ERROR_BUFFER_OVERFLOW));
  return Result<std::wstring>::success(std::wstring(buffer.data(),got));
}
Result<WinReMetadataFile> observe_file(HANDLE handle,std::uint64_t maximum) {
  auto before=detail::metadata_file_identity(handle);
  if(!before)return Result<WinReMetadataFile>::failure(before.error());
  if(before.value().length>maximum || before.value().volume_serial_number==0U)
    return Result<WinReMetadataFile>::failure(rejected(ERROR_FILE_INVALID));
  auto hash=detail::metadata_file_sha256(handle,before.value().length);
  if(!hash)return Result<WinReMetadataFile>::failure(hash.error());
  auto after=detail::metadata_file_identity(handle);
  if(!after)return Result<WinReMetadataFile>::failure(after.error());
  if(!equivalent_bcd_store_file_identity(before.value(),after.value()))
    return Result<WinReMetadataFile>::failure(rejected(ERROR_FILE_INVALID));
  return Result<WinReMetadataFile>::success({after.value(),hash.value()});
}
struct HeldFile final {
  UniqueHandle handle;
  WinReMetadataFile reviewed;
};
struct HeldRole final {
  WinReMetadataDirectoryBinding binding;
  UniqueHandle volume;
  std::vector<UniqueHandle> directories;
  std::vector<std::wstring> directory_paths;
  std::wstring parent_path;
  std::array<std::wstring,3> names;
  std::vector<HeldFile> files;
};
Status verify_target(const clonecore::StableDiskIdentity& target) {
  if(target.is_system_disk)return Status::failure(rejected(ERROR_ACCESS_DENIED));
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto identified=diskmodel::reidentify_read_only_physical_disk(target,*inventory);
  if(!identified)return Status::failure(identified.error());
  const auto& disk=identified.value().observed;
  // Stable identity lookup intentionally tolerates OS renumbering. These
  // immutable volume bindings do not: never verify disk A and open disk B.
  if(disk.disk_number!=target.disk_number)return Status::failure({
    .code=clonecore::ErrorCode::identity_mismatch,.native_code=ERROR_DEVICE_NOT_CONNECTED,
    .operation=L"WinRE metadata target/extent binding",
    .message=L"再識別した対象とvolumeのディスク番号が一致しません。 / Reidentified target and volume disk numbers do not match."});
  if(disk.is_system_disk || disk.offline!=false || disk.read_only!=false || disk.removable!=false)
    return Status::failure(rejected(ERROR_WRITE_PROTECT));
  return clonecore::success_status();
}
Status verify_target_fat32_gpt_partition(const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& binding,bool scratch) {
  constexpr std::wstring_view esp_type=L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}";
  constexpr std::wstring_view basic_data_type=L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}";
  constexpr std::wstring_view zero_guid=L"{00000000-0000-0000-0000-000000000000}";
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto identified=diskmodel::reidentify_read_only_physical_disk(target,*inventory);
  if(!identified)return Status::failure(identified.error());
  const auto& disk=identified.value().observed;
  if(disk.disk_number!=binding.location.disk_number ||
      disk.partition_style!=diskmodel::PartitionStyle::gpt ||
      disk.disk_identifier.empty() || equal_text(disk.disk_identifier,zero_guid))
    return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  if(scratch) {
    constexpr std::wstring_view msr_type=L"{E3C9E316-0B5C-4DB8-817D-F92DF00215AE}";
    if(disk.partitions.empty() || disk.partitions.size()>2U)
      return Status::failure(rejected(ERROR_UNSUPPORTED_TYPE));
    bool basic_data_seen=false,msr_seen=false;
    GUID basic_guid{},msr_guid{};
    for(const auto& partition:disk.partitions) {
      GUID parsed{};
      if(partition.style!=diskmodel::PartitionStyle::gpt ||
          partition.offset_bytes==0U || partition.size_bytes==0U ||
          partition.offset_bytes>disk.size_bytes ||
          partition.size_bytes>disk.size_bytes-partition.offset_bytes ||
          partition.identifier.size()!=38U ||
          FAILED(CLSIDFromString(partition.identifier.c_str(),&parsed)) ||
          IsEqualGUID(parsed,GUID_NULL))
        return Status::failure(rejected(ERROR_INVALID_DATA));
      if(equal_text(partition.type,basic_data_type)) {
        if(basic_data_seen ||
            partition.offset_bytes!=binding.location.starting_offset ||
            partition.size_bytes!=binding.location.extent_length)
          return Status::failure(rejected(ERROR_INVALID_DATA));
        basic_data_seen=true;basic_guid=parsed;
      }else if(equal_text(partition.type,msr_type)) {
        if(msr_seen) return Status::failure(rejected(ERROR_INVALID_DATA));
        msr_seen=true;msr_guid=parsed;
      }else return Status::failure(rejected(ERROR_UNSUPPORTED_TYPE));
    }
    if(!basic_data_seen ||
        (disk.partitions.size()==2U && !msr_seen) ||
        (msr_seen && IsEqualGUID(basic_guid,msr_guid)))
      return Status::failure(rejected(ERROR_INVALID_DATA));
    if(msr_seen) {
      const auto& a=disk.partitions[0];const auto& b=disk.partitions[1];
      if(a.offset_bytes<b.offset_bytes+b.size_bytes &&
          b.offset_bytes<a.offset_bytes+a.size_bytes)
        return Status::failure(rejected(ERROR_INVALID_DATA));
    }
  }
  const diskmodel::PartitionInfo* matched=nullptr;
  for(const auto& partition:disk.partitions) {
    if(partition.offset_bytes!=binding.location.starting_offset ||
        partition.size_bytes!=binding.location.extent_length)continue;
    if(matched)return Status::failure(rejected(ERROR_INVALID_DATA));
    matched=&partition;
  }
  if(!matched || matched->style!=diskmodel::PartitionStyle::gpt ||
      !equal_text(matched->type,scratch?basic_data_type:esp_type) ||
      matched->identifier.empty() ||
      equal_text(matched->identifier,zero_guid))
    return Status::failure(rejected(ERROR_UNSUPPORTED_TYPE));
  return clonecore::success_status();
}
Status verify_target_esp_partition(const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& binding) {
  return verify_target_fat32_gpt_partition(target,binding,false);
}
Status verify_volume(const HeldRole& role) {
  std::array<std::byte,4096U> buffer{};DWORD n{};
  if(!DeviceIoControl(role.volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
      nullptr,0U,buffer.data(),static_cast<DWORD>(buffer.size()),&n,nullptr))return Status::failure(os_error());
  if(n>buffer.size())return Status::failure(rejected());
  auto extent=diskmodel::decode_single_physical_volume_extent(std::span(buffer).first(n));
  if(!extent)return Status::failure(extent.error());
  const auto& expected=role.binding.location;
  if(extent.value().disk_number!=expected.disk_number || extent.value().offset_bytes!=expected.starting_offset ||
      extent.value().length_bytes!=expected.extent_length)return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  std::array<wchar_t,32U> fs{};
  if(!GetVolumeInformationByHandleW(role.volume.get(),nullptr,0U,nullptr,nullptr,nullptr,
      fs.data(),static_cast<DWORD>(fs.size())))return Status::failure(os_error());
  if(!equal_text(fs.data(),expected.file_system))return Status::failure(rejected(ERROR_UNSUPPORTED_TYPE));
  return clonecore::success_status();
}
Status verify_directory(HANDLE directory,std::wstring_view expected,std::uint64_t serial,
    bool fat32=false) {
  FILE_STANDARD_INFO standard{};
  const auto query_error=[](const wchar_t* operation){return Status::failure(
      clonecore::make_win32_error(clonecore::ErrorCode::query_failed,
          operation,GetLastError()));};
  if(!GetFileInformationByHandleEx(directory,FileStandardInfo,&standard,sizeof(standard)))
    return query_error(L"Held directory standard info");
  std::uint64_t observed_serial{};
  DWORD attributes{};
  if(fat32){
    BY_HANDLE_FILE_INFORMATION id{};
    if(!GetFileInformationByHandle(directory,&id))
      return query_error(L"FAT32 held directory identity");
    observed_serial=id.dwVolumeSerialNumber;
    attributes=id.dwFileAttributes;
  }else{
    FILE_ID_INFO id{};
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if(!GetFileInformationByHandleEx(directory,FileAttributeTagInfo,&tag,sizeof(tag)))
      return query_error(L"NTFS held directory attributes");
    if(!GetFileInformationByHandleEx(directory,FileIdInfo,&id,sizeof(id)))
      return query_error(L"NTFS held directory identity");
    observed_serial=id.VolumeSerialNumber;
    attributes=tag.FileAttributes;
  }
  if((attributes&FILE_ATTRIBUTE_DIRECTORY)==0U ||
      (attributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0U ||
      standard.DeletePending || observed_serial!=serial)
    return Status::failure(rejected(ERROR_REPARSE_TAG_INVALID));
  auto path=final_path(directory);if(!path)return Status::failure(path.error());
  auto actual=path.take_value();
  if(actual.size()==48U)actual.push_back(L'\\'); // Root paths may omit their trailing separator.
  if(!equal_text(actual,expected))return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  return clonecore::success_status();
}
std::array<std::wstring,3> file_names(const WinReMetadataPlan& plan,std::size_t role) {
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring tx;tx.reserve(32U);
  for(auto b:plan.transaction_id){auto n=std::to_integer<unsigned>(b);tx+=hex[n>>4U];tx+=hex[n&15U];}
  const std::wstring live=role==0U?L"BCD":L"ReAgent.xml";
  const auto prefix=L".ytec-winre-"+tx+L"-"+live;
  return {live,prefix+L".new",prefix+L".old"};
}
Status acquire_directory(HeldRole& role,bool allow_root=false,bool writable_parent=true,bool create_subdirectory=false) {
  const auto& binding=role.binding;
  if(!valid_volume(binding.volume_name) || binding.volume_serial_number==0U ||
      binding.location.extent_length==0U || binding.location.starting_offset==0U ||
      (!equal_text(binding.location.file_system,L"NTFS") && !equal_text(binding.location.file_system,L"FAT32")) ||
      (!allow_root && binding.relative_directory.empty()) || binding.relative_directory.size()>4096U)
    return Status::failure(rejected(ERROR_INVALID_NAME));
  std::vector<std::wstring> paths{binding.volume_name};
  std::size_t from=0U;
  while(from<binding.relative_directory.size()){
    auto end=binding.relative_directory.find(L'\\',from);
    if(end==std::wstring::npos)end=binding.relative_directory.size();
    const auto part=std::wstring_view(binding.relative_directory).substr(from,end-from);
    if(!safe_component(part) || end+1U==binding.relative_directory.size())return Status::failure(rejected(ERROR_INVALID_NAME));
    paths.push_back(paths.back()+(paths.size()==1U?L"":L"\\")+std::wstring(part));
    from=end+1U;
  }
  role.parent_path=paths.back();
  role.directory_paths=paths;
  auto device=binding.volume_name;device.pop_back();
  role.volume=UniqueHandle(CreateFileW(device.c_str(),GENERIC_READ|(writable_parent?GENERIC_WRITE:0U),
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
  if(!role.volume)return Status::failure(os_error());
  auto volume=verify_volume(role);if(!volume)return volume;
  for(std::size_t i=0;i<paths.size();++i){
    const DWORD access=FILE_READ_ATTRIBUTES|FILE_TRAVERSE|SYNCHRONIZE|
        (i+1U==paths.size()&&writable_parent?FILE_ADD_FILE:0U)|
        (i+1U==paths.size()&&create_subdirectory?FILE_ADD_SUBDIRECTORY:0U);
    UniqueHandle directory(CreateFileW(paths[i].c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!directory)return Status::failure(os_error());
    auto proof=verify_directory(directory.get(),paths[i],binding.volume_serial_number,
        equal_text(binding.location.file_system,L"FAT32"));if(!proof)return proof;
    role.directories.push_back(std::move(directory));
  }
  return clonecore::success_status();
}
bool same_volume_binding(const WinReMetadataDirectoryBinding& a,const WinReMetadataDirectoryBinding& b) {
  return equal_text(a.volume_name,b.volume_name)&&a.volume_serial_number==b.volume_serial_number&&
    a.location.disk_number==b.location.disk_number&&a.location.starting_offset==b.location.starting_offset&&
    a.location.extent_length==b.location.extent_length&&equal_text(a.location.file_system,b.location.file_system);
}
Result<HeldRole> duplicate_physical_role(const HeldRole& original) {
  using R=Result<HeldRole>;
  HeldRole role;role.binding=original.binding;role.parent_path=original.parent_path;
  role.names=original.names;role.directory_paths=original.directory_paths;
  const auto duplicate=[](HANDLE handle)->Result<UniqueHandle>{HANDLE copy=INVALID_HANDLE_VALUE;
    if(!DuplicateHandle(GetCurrentProcess(),handle,GetCurrentProcess(),&copy,0U,FALSE,DUPLICATE_SAME_ACCESS))
      return Result<UniqueHandle>::failure(os_error());
    return Result<UniqueHandle>::success(UniqueHandle(copy));};
  auto volume=duplicate(original.volume.get());if(!volume)return R::failure(volume.error());role.volume=volume.take_value();
  for(const auto& directory:original.directories){auto copy=duplicate(directory.get());if(!copy)return R::failure(copy.error());
    role.directories.push_back(copy.take_value());}
  return R::success(std::move(role));
}
constexpr std::array<std::uint64_t,3> recovery_input_limits{
  64ULL*1024ULL,32ULL*1024ULL*1024ULL*1024ULL,64ULL*1024ULL*1024ULL};
constexpr std::array<std::wstring_view,3> recovery_input_names{L"ReAgent.xml",L"Winre.wim",L"boot.sdi"};
Result<std::vector<std::byte>> read_held_xml(HANDLE file,const WinReMetadataFile& reviewed) {
  using R=Result<std::vector<std::byte>>;
  if(reviewed.identity.length==0U || reviewed.identity.length>recovery_input_limits[0])
    return R::failure(rejected(ERROR_FILE_INVALID));
  std::vector<std::byte> bytes(static_cast<std::size_t>(reviewed.identity.length));
  LARGE_INTEGER start{};
  DWORD count{};
  if(!SetFilePointerEx(file,start,nullptr,FILE_BEGIN) ||
      !ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr))
    return R::failure(os_error());
  if(count!=bytes.size() ||
      !detail::matches_snapshot_xml(bytes,{reviewed.identity.length,reviewed.sha256}))
    return R::failure(rejected(ERROR_CRC));
  return R::success(std::move(bytes));
}
class WindowsWinReRecoveryInputs final:public IWindowsWinReRecoveryInputs {
 public:
  WindowsWinReRecoveryInputs(WindowsWinReRecoveryInputsRequest request,IWinReRegistrationTargetGuard& guard)
      :request_(std::move(request)),guard_(guard){}
  std::span<const std::byte> xml_snapshot() const noexcept override {return xml_;}
  Status bind_partition_xml(const std::optional<CloneWinReFileContent>& evidence) {
    auto proof=revalidate();if(!proof)return proof;
    if(same_volume_binding(roles_[0].binding,roles_[1].binding))
      return evidence?Status::failure(rejected(ERROR_FILE_INVALID)):clonecore::success_status();
    if(!equal_text(roles_[1].binding.relative_directory,L"Recovery\\WindowsRE"))
      return Status::failure(rejected(ERROR_INVALID_NAME));
    if(!evidence){
      if(partition_xml_)return Status::failure(rejected(ERROR_FILE_INVALID));
      proof=verify_partition_xml_absent();
      if(proof)partition_xml_absent_=true;
      return proof;
    }
    if(partition_xml_absent_)return Status::failure(rejected(ERROR_FILE_INVALID));
    if(!partition_xml_){
      const DWORD share=FILE_SHARE_READ|(request_.publication_handoff?
          FILE_SHARE_WRITE|FILE_SHARE_DELETE:0U);
      UniqueHandle file(CreateFileW(partition_xml_path().c_str(),GENERIC_READ|SYNCHRONIZE,
          share,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!file)return Status::failure(os_error());
      auto observed=observe_file(file.get(),recovery_input_limits[0]);
      if(!observed)return Status::failure(observed.error());
      if(observed.value().identity.volume_serial_number!=roles_[1].binding.volume_serial_number ||
          std::any_of(request_.reviewed.begin(),request_.reviewed.end(),[&](const auto& other){
            return same_object(observed.value().identity,other.identity);}))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      if(observed.value().identity.length!=evidence->length ||
          observed.value().sha256!=evidence->sha256)return Status::failure(rejected(ERROR_CRC));
      auto bytes=read_held_xml(file.get(),observed.value());
      if(!bytes)return Status::failure(bytes.error());
      partition_xml_=CloneSourceRecoveryXml{observed.take_value(),bytes.take_value()};
      partition_file_=std::move(file);
    }
    if(partition_xml_->file.identity.length!=evidence->length ||
        partition_xml_->file.sha256!=evidence->sha256)return Status::failure(rejected(ERROR_CRC));
    return revalidate();
  }
  std::wstring partition_xml_path() const {return roles_[1].parent_path+L"\\ReAgent.xml";}
  Status verify_partition_xml_absent() const {
    UniqueHandle found(CreateFileW(partition_xml_path().c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    if(found)return Status::failure(rejected(ERROR_FILE_EXISTS));
    if(GetLastError()!=ERROR_FILE_NOT_FOUND)return Status::failure(os_error());
    return clonecore::success_status();
  }
  Status revalidate() override {return validate_inputs(false);}
  // Live XML names change during publication and are then checked by the
  // session. The original WIM/SDI and directory holds stay authoritative.
  Status validate_inputs(bool publication_in_progress) {
    auto proof=guard_.revalidate_target();if(!proof)return proof;
    proof=verify_target(request_.target);if(!proof)return proof;
    for(const auto& role:roles_){
      proof=verify_volume(role);if(!proof)return proof;
      if(role.directories.size()!=role.directory_paths.size())return Status::failure(rejected());
      for(std::size_t j=0;j<role.directories.size();++j){
        proof=verify_directory(role.directories[j].get(),role.directory_paths[j],role.binding.volume_serial_number);
        if(!proof)return proof;
      }
    }
    for(std::size_t i=publication_in_progress?1U:0U;i<files_.size();++i){
      if(!files_[i])continue;
      auto observed=detail::metadata_file_identity(files_[i].get());if(!observed)return Status::failure(observed.error());
      auto path=final_path(files_[i].get());if(!path)return Status::failure(path.error());
      if(!equivalent_bcd_store_file_identity(observed.value(),request_.reviewed[i].identity)||
          !equal_text(path.value(),roles_[i==0U?0U:1U].parent_path+L"\\"+std::wstring(recovery_input_names[i])))
        return Status::failure(rejected(ERROR_FILE_INVALID));
    }
    if(partition_xml_absent_){
      proof=verify_partition_xml_absent();if(!proof)return proof;
    }
    if(partition_xml_ && !publication_in_progress){
      auto identity=detail::metadata_file_identity(partition_file_.get());
      if(!identity)return Status::failure(identity.error());
      auto path=final_path(partition_file_.get());if(!path)return Status::failure(path.error());
      if(!equivalent_bcd_store_file_identity(identity.value(),partition_xml_->file.identity) ||
          !equal_text(path.value(),partition_xml_path()))return Status::failure(rejected(ERROR_FILE_INVALID));
    }
    return guard_.revalidate_target();
  }
  WindowsWinReRecoveryInputsRequest request_;
  IWinReRegistrationTargetGuard& guard_;
  // Input handles close before their ancestor/volume holds.
  std::array<HeldRole,2> roles_;
  std::array<UniqueHandle,3> files_;
  UniqueHandle partition_file_;
  std::optional<CloneSourceRecoveryXml> partition_xml_;
  bool partition_xml_absent_{};
  std::vector<std::byte> xml_;
};
constexpr std::array<std::wstring_view,4> esp_bcd_names{
    L"BCD",L"BCD.LOG",L"BCD.LOG1",L"BCD.LOG2"};

Result<BcdStoreFileIdentity> fat32_file_identity(HANDLE handle) {
  using R=Result<BcdStoreFileIdentity>;
  BY_HANDLE_FILE_INFORMATION legacy{};
  FILE_STANDARD_INFO standard{};
  FILE_BASIC_INFO basic{};
  const auto query_error=[](const wchar_t* operation){return R::failure(
      clonecore::make_win32_error(clonecore::ErrorCode::query_failed,
          operation,GetLastError()));};
  if(!GetFileInformationByHandle(handle,&legacy))
    return query_error(L"FAT32 BCD member identity");
  if(!GetFileInformationByHandleEx(handle,FileStandardInfo,&standard,sizeof(standard)))
    return query_error(L"FAT32 BCD member standard info");
  if(!GetFileInformationByHandleEx(handle,FileBasicInfo,&basic,sizeof(basic)))
    return query_error(L"FAT32 BCD member basic info");
  const auto file_index=(static_cast<std::uint64_t>(legacy.nFileIndexHigh)<<32U)|
      legacy.nFileIndexLow;
  const auto legacy_length=(static_cast<std::uint64_t>(legacy.nFileSizeHigh)<<32U)|
      legacy.nFileSizeLow;
  if((legacy.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U ||
      legacy.nNumberOfLinks!=1U || standard.NumberOfLinks!=1U || standard.DeletePending ||
      standard.EndOfFile.QuadPart<0 ||
      legacy_length!=static_cast<std::uint64_t>(standard.EndOfFile.QuadPart) ||
      basic.LastWriteTime.QuadPart<0 || basic.ChangeTime.QuadPart<0 ||
      legacy.dwVolumeSerialNumber==0U || file_index==0U)
    return R::failure(rejected(ERROR_FILE_INVALID));
  BcdStoreFileIdentity identity{
      .volume_serial_number=legacy.dwVolumeSerialNumber,
      .length=legacy_length,
      .last_write_time=static_cast<std::uint64_t>(basic.LastWriteTime.QuadPart),
      .change_time=static_cast<std::uint64_t>(basic.ChangeTime.QuadPart)};
  std::memcpy(identity.file_id.data(),&file_index,sizeof(file_index));
  return R::success(std::move(identity));
}

Result<WinReMetadataFile> observe_esp_bcd_member(HANDLE handle,std::size_t index) {
  using R=Result<WinReMetadataFile>;
  const auto identity=[&]{return fat32_file_identity(handle);};
  auto before=identity();if(!before)return R::failure(before.error());
  const auto limit=index==0U?16ULL*1024ULL*1024ULL:64ULL*1024ULL*1024ULL;
  if((index==0U && before.value().length<4096U)||before.value().length>limit ||
      before.value().volume_serial_number==0U)return R::failure(rejected(ERROR_FILE_INVALID));
  auto hash=detail::metadata_file_sha256(handle,before.value().length);
  if(!hash)return R::failure(hash.error());
  auto after=identity();if(!after)return R::failure(after.error());
  if(!equivalent_bcd_store_file_identity(before.value(),after.value()))
    return R::failure(rejected(ERROR_FILE_INVALID));
  return R::success({after.value(),hash.value()});
}

Status verify_target_recovery_bcd_binding(
    const WindowsTargetRecoveryBcdScratchRequest& request);

class WindowsEspBcdStoreMembers final:public IWindowsEspBcdStoreMembers {
 public:
  WindowsEspBcdStoreMembers(WindowsEspBcdStoreMembersRequest request,
      IWinReRegistrationTargetGuard& guard,bool scratch,
      std::optional<EspBcdXmlTargetBinding> target_recovery=std::nullopt)
      :request_(std::move(request)),guard_(guard),scratch_(scratch),
       target_recovery_(std::move(target_recovery)) {
    role_.binding=request_.directory;
  }
  const BcdStoreMemberSet& members() const noexcept override{return members_;}
  Result<std::vector<std::byte>> bcd_snapshot() override;
  Status revalidate() override {
    auto proof=guard_.revalidate_target();if(!proof)return proof;
    proof=verify_target(request_.target);if(!proof)return proof;
    if(target_recovery_){
      proof=verify_target_recovery_bcd_binding({request_,*target_recovery_});
    }else{
      proof=verify_target_fat32_gpt_partition(request_.target,request_.directory,
          scratch_);
    }
    if(!proof)return proof;
    proof=verify_volume(role_);if(!proof)return proof;
    if(generated_efi_){
      proof=detail::verify_recovery_boot_names(generated_root_.get(),generated_efi_.get());
      if(!proof)return proof;
    }
    if(role_.directories.size()!=role_.directory_paths.size())return Status::failure(rejected());
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,!target_recovery_);if(!proof)return proof;
    }
    for(std::size_t i=0;i<files_.size();++i){
      const auto path=role_.parent_path+L"\\"+std::wstring(esp_bcd_names[i]);
      if(!files_[i]){
        if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES ||
            GetLastError()!=ERROR_FILE_NOT_FOUND)
          return Status::failure(rejected(ERROR_FILE_INVALID));
        continue;
      }
      auto observed=target_recovery_?
          detail::observe_ntfs_bcd_scratch_member(files_[i].get(),i):
          observe_esp_bcd_member(files_[i].get(),i);
      if(!observed)return Status::failure(observed.error());
      auto actual=final_path(files_[i].get());if(!actual)return Status::failure(actual.error());
      if(!members_[i] || !same_file(observed.value(),*members_[i]) ||
          !equivalent_bcd_store_file_identity(observed.value().identity,members_[i]->identity) ||
          !equal_text(actual.value(),path))return Status::failure(rejected(ERROR_FILE_INVALID));
    }
    proof=validate_bcd_store_member_set(members_);if(!proof)return proof;
    return guard_.revalidate_target();
  }
  WindowsEspBcdStoreMembersRequest request_;
  IWinReRegistrationTargetGuard& guard_;
  bool scratch_{};
  std::optional<EspBcdXmlTargetBinding> target_recovery_;
  // File handles close before the ancestor directory and volume holds.
  HeldRole role_;
  UniqueHandle generated_root_, generated_efi_;
  std::array<UniqueHandle,4> files_;
  BcdStoreMemberSet members_{};
};

class WindowsEspBcdWorkCopy final:public IWindowsEspBcdWorkCopy {
 public:
  WindowsEspBcdWorkCopy(WindowsEspBcdWorkCopyRequest request,
      IWinReRegistrationTargetGuard& scratch_guard,
      IWinReRegistrationTargetGuard& target_guard,
      std::optional<EspBcdXmlTargetBinding> target_recovery=std::nullopt)
      :request_(std::move(request)),scratch_guard_(scratch_guard),
       target_guard_(target_guard),
       target_recovery_(std::move(target_recovery)){}
  const WindowsEspBcdWorkCopyRequest& reviewed_request() const noexcept override {
    return request_;
  }
  bool owned_by_target_guard(const IWinReRegistrationTargetGuard& guard) const noexcept {
    return &target_guard_==&guard;
  }
  const std::wstring& work_directory() const noexcept override {return work_path_;}
  const BcdStoreMemberSet& copied_members() const noexcept override {return members_;}
  Result<std::vector<std::byte>> bcd_snapshot() override;
  Status revalidate() override {
    if(!source_ || !prior_)return Status::failure(rejected(ERROR_INVALID_STATE));
    auto proof=source_->revalidate();if(!proof)return proof;
    proof=prior_->revalidate();if(!proof)return proof;
    proof=scratch_guard_.revalidate_target();if(!proof)return proof;
    proof=target_guard_.revalidate_target();if(!proof)return proof;
    proof=verify_target(request_.scratch.target);if(!proof)return proof;
    proof=verify_target(request_.target.target);if(!proof)return proof;
    if(target_recovery_){
      proof=verify_target_recovery_bcd_binding(
          {request_.scratch,*target_recovery_});
    }else{
      proof=verify_target_fat32_gpt_partition(request_.scratch.target,
          request_.scratch.directory,true);
    }
    if(!proof)return proof;
    proof=verify_target_esp_partition(request_.target.target,
        request_.target.directory);if(!proof)return proof;
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.directories.size()!=role_.directory_paths.size() ||
        role_.parent_path!=work_path_ || !work_path_.starts_with(
            request_.target.directory.volume_name))
      return Status::failure(rejected(ERROR_INVALID_NAME));
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,true);if(!proof)return proof;
    }
    for(std::size_t i=0;i<files_.size();++i){
      if(!files_[i] || !members_[i])return Status::failure(rejected(ERROR_FILE_INVALID));
      auto observed=observe_esp_bcd_member(files_[i].get(),i);
      if(!observed)return Status::failure(observed.error());
      auto path=final_path(files_[i].get());if(!path)return Status::failure(path.error());
      if(!same_file(observed.value(),*members_[i]) ||
          !equal_text(path.value(),work_path_+L"\\"+std::wstring(esp_bcd_names[i])))
        return Status::failure(rejected(ERROR_FILE_INVALID));
    }
    proof=validate_bcd_store_member_set(members_);if(!proof)return proof;
    proof=source_->revalidate();if(!proof)return proof;
    return target_guard_.revalidate_target();
  }
  WindowsEspBcdWorkCopyRequest request_;
  IWinReRegistrationTargetGuard& scratch_guard_;
  IWinReRegistrationTargetGuard& target_guard_;
  std::optional<EspBcdXmlTargetBinding> target_recovery_;
  // Work handles close before the held directory, prior live store and source.
  std::unique_ptr<IWindowsEspBcdStoreMembers> source_;
  std::unique_ptr<IWindowsEspBcdStoreMembers> prior_;
  HeldRole role_;
  std::array<UniqueHandle,4> files_;
  BcdStoreMemberSet members_{};
  std::wstring work_path_;
};

Result<std::wstring> native_volume_name(
    const WinReMetadataDirectoryBinding& binding);
bool same_target_binding(const EspBcdXmlTargetBinding& a,
    const EspBcdXmlTargetBinding& b) {
  if(a.stable_identity_sha256!=b.stable_identity_sha256 ||
      a.disk_size_bytes!=b.disk_size_bytes || a.disk_guid!=b.disk_guid)
    return false;
  for(std::size_t i=0;i<a.partitions.size();++i){
    if(a.partitions[i].partition_guid!=b.partitions[i].partition_guid ||
        a.partitions[i].offset_bytes!=b.partitions[i].offset_bytes ||
        a.partitions[i].length_bytes!=b.partitions[i].length_bytes)
      return false;
  }
  return true;
}

Status verify_target_recovery_bcd_binding(
    const WindowsTargetRecoveryBcdScratchRequest& request) {
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto identified=diskmodel::reidentify_read_only_physical_disk(
      request.recovery.target,*inventory);
  if(!identified)return Status::failure(identified.error());
  const auto& observed=identified.value().observed;
  if(observed.disk_number!=request.recovery.target.disk_number)
    return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  const std::array<std::uint64_t,3> offsets{
      request.reviewed_target.partitions[0].offset_bytes,
      request.reviewed_target.partitions[1].offset_bytes,
      request.recovery.directory.location.starting_offset};
  auto derived=build_esp_bcd_xml_target_binding(
      request.recovery.target,observed,offsets);
  if(!derived)return Status::failure(derived.error());
  if(!same_target_binding(derived.value(),request.reviewed_target))
    return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  constexpr std::wstring_view recovery_type=
      L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}";
  bool found=false;
  for(const auto& part:observed.partitions){
    if(part.offset_bytes!=offsets[2])continue;
    if(found || part.size_bytes!=request.recovery.directory.location.extent_length ||
        part.style!=diskmodel::PartitionStyle::gpt ||
        !equal_text(part.type,recovery_type))
      return Status::failure(rejected(ERROR_UNSUPPORTED_TYPE));
    found=true;
  }
  return found?clonecore::success_status():
      Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
}

class WindowsEspBcdPrivateEdit final:public IWindowsEspBcdPrivateEdit {
 public:
  WindowsEspBcdPrivateEdit(std::unique_ptr<IWindowsEspBcdWorkCopy> source,
      IWinReRegistrationTargetGuard& guard)
      :source_(std::move(source)),guard_(guard),
       request_(source_->reviewed_request()){}
  const std::wstring& edit_directory() const noexcept override{return path_;}
  const BcdStoreMemberSet& original_members() const noexcept override{return members_;}
  Result<WindowsEspBcdTargetRoles> bind_target_roles(
      const std::array<WinReMetadataDirectoryBinding,2>& roots,
      const EspBcdXmlTargetBinding& reviewed) override {
    using R=Result<WindowsEspBcdTargetRoles>;
    if(roles_bound_ || roots[0].relative_directory!=L"" ||
        roots[1].relative_directory!=L"" ||
        !equal_text(roots[0].location.file_system,L"NTFS") ||
        !equal_text(roots[1].location.file_system,L"NTFS") ||
        roots[0].location.disk_number!=request_.target.target.disk_number ||
        roots[1].location.disk_number!=request_.target.target.disk_number ||
        equal_text(roots[0].volume_name,request_.target.directory.volume_name) ||
        equal_text(roots[1].volume_name,request_.target.directory.volume_name))
      return R::failure(rejected(ERROR_INVALID_PARAMETER));
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    std::array<HeldRole,2> held;
    for(std::size_t i=0;i<held.size();++i){
      held[i].binding=roots[i];
      proof=acquire_directory(held[i],true,false);
      if(!proof)return R::failure(proof.error());
    }
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto target=diskmodel::reidentify_read_only_physical_disk(
        request_.target.target,*inventory);
    if(!target)return R::failure(target.error());
    const std::array<std::uint64_t,3> offsets{
        request_.target.directory.location.starting_offset,
        roots[0].location.starting_offset,roots[1].location.starting_offset};
    auto derived=build_esp_bcd_xml_target_binding(
        request_.target.target,target.value().observed,offsets);
    if(!derived)return R::failure(derived.error());
    if(!same_target_binding(derived.value(),reviewed) ||
        request_.target.directory.location.extent_length!=
            reviewed.partitions[0].length_bytes ||
        roots[0].location.extent_length!=reviewed.partitions[1].length_bytes ||
        roots[1].location.extent_length!=reviewed.partitions[2].length_bytes)
      return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    WindowsEspBcdTargetRoles result;result.target=reviewed;
    const std::array<const WinReMetadataDirectoryBinding*,3> bindings{
        &request_.target.directory,&roots[0],&roots[1]};
    for(std::size_t i=0;i<bindings.size();++i){
      auto name=native_volume_name(*bindings[i]);
      if(!name)return R::failure(name.error());
      result.native_volumes[i]=name.take_value();
    }
    if(result.native_volumes[0]==result.native_volumes[1] ||
        result.native_volumes[0]==result.native_volumes[2] ||
        (roots[0].location.starting_offset==roots[1].location.starting_offset)!=
            (result.native_volumes[1]==result.native_volumes[2]))
      return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    proof=revalidate();if(!proof)return R::failure(proof.error());
    roots_=std::move(held);
    target_roles_=result;
    roles_bound_=true;
    proof=revalidate();if(!proof)return R::failure(proof.error());
    return R::success(std::move(result));
  }
  Status revalidate() override {
    auto proof=source_->revalidate();if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    proof=verify_target(request_.target.target);if(!proof)return proof;
    proof=verify_target_esp_partition(request_.target.target,
        request_.target.directory);if(!proof)return proof;
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.parent_path!=path_ ||
        role_.directories.size()!=role_.directory_paths.size())
      return Status::failure(rejected(ERROR_INVALID_NAME));
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,true);if(!proof)return proof;
    }
    for(std::size_t i=0;i<files_.size();++i){
      if(!files_[i] || !members_[i])
        return Status::failure(rejected(ERROR_FILE_INVALID));
      const auto expected=path_+L"\\"+std::wstring(esp_bcd_names[i]);
      auto held=observe_esp_bcd_member(files_[i].get(),i);
      if(!held)return Status::failure(held.error());
      auto actual=final_path(files_[i].get());if(!actual)return Status::failure(actual.error());
      if(!same_file(held.value(),*members_[i]) ||
          !equal_text(actual.value(),expected))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      UniqueHandle lookup(CreateFileW(expected.c_str(),GENERIC_READ,
          FILE_SHARE_READ,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!lookup)return Status::failure(os_error());
      auto readback=observe_esp_bcd_member(lookup.get(),i);
      if(!readback)return Status::failure(readback.error());
      if(!same_file(held.value(),readback.value()))
        return Status::failure(rejected(ERROR_CRC));
    }
    proof=validate_bcd_store_member_set(members_);if(!proof)return proof;
    if(roles_bound_){
      if(!target_roles_)return Status::failure(rejected(ERROR_INVALID_STATE));
      for(auto& root:roots_){
        proof=verify_volume(root);if(!proof)return proof;
        if(root.directories.size()!=1U || root.directory_paths.size()!=1U)
          return Status::failure(rejected(ERROR_INVALID_STATE));
        proof=verify_directory(root.directories[0].get(),root.directory_paths[0],
            root.binding.volume_serial_number);if(!proof)return proof;
      }
      auto inventory=diskmodel::make_windows_disk_inventory_provider();
      auto target=diskmodel::reidentify_read_only_physical_disk(
          request_.target.target,*inventory);
      if(!target)return Status::failure(target.error());
      const std::array<std::uint64_t,3> offsets{
          request_.target.directory.location.starting_offset,
          roots_[0].binding.location.starting_offset,
          roots_[1].binding.location.starting_offset};
      auto derived=build_esp_bcd_xml_target_binding(
          request_.target.target,target.value().observed,offsets);
      if(!derived)return Status::failure(derived.error());
      if(!same_target_binding(derived.value(),target_roles_->target))
        return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    }
    proof=source_->revalidate();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  std::unique_ptr<IWindowsEspBcdWorkCopy> source_;
  IWinReRegistrationTargetGuard& guard_;
  WindowsEspBcdWorkCopyRequest request_;
  HeldRole role_;
  std::wstring path_;
  std::array<UniqueHandle,4> files_;
  BcdStoreMemberSet members_{};
  std::array<HeldRole,2> roots_;
  std::optional<WindowsEspBcdTargetRoles> target_roles_;
  bool roles_bound_{};
};

class WindowsEspBcdRunCopy final:public IWindowsEspBcdRunCopy {
 public:
  WindowsEspBcdRunCopy(std::unique_ptr<WindowsEspBcdPrivateEdit> source,
      IWinReRegistrationTargetGuard& guard)
      :source_(std::move(source)),guard_(guard),
       roles_(*source_->target_roles_){}
  const std::wstring& run_directory() const noexcept override{return path_;}
  const BcdStoreMemberSet& copied_members() const noexcept override{return members_;}
  const WindowsEspBcdTargetRoles& target_roles() const noexcept override{return roles_;}
  Result<std::vector<std::byte>> bcd_snapshot() override;
  Status revalidate() override {
    auto proof=source_->revalidate();if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    const auto& request=source_->request_;
    proof=verify_target(request.target.target);if(!proof)return proof;
    proof=verify_target_esp_partition(request.target.target,
        request.target.directory);if(!proof)return proof;
    if(!source_->target_roles_ ||
        !same_target_binding(roles_.target,source_->target_roles_->target) ||
        roles_.native_volumes!=source_->target_roles_->native_volumes)
      return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.parent_path!=path_ ||
        role_.directories.size()!=role_.directory_paths.size())
      return Status::failure(rejected(ERROR_INVALID_NAME));
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,true);if(!proof)return proof;
    }
    for(std::size_t i=0;i<files_.size();++i){
      if(!files_[i] || !members_[i])
        return Status::failure(rejected(ERROR_FILE_INVALID));
      const auto expected=path_+L"\\"+std::wstring(esp_bcd_names[i]);
      auto held=observe_esp_bcd_member(files_[i].get(),i);
      if(!held)return Status::failure(held.error());
      auto actual=final_path(files_[i].get());if(!actual)return Status::failure(actual.error());
      if(!same_file(held.value(),*members_[i]) ||
          !equivalent_bcd_store_file_identity(held.value().identity,
              members_[i]->identity) || !equal_text(actual.value(),expected))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      UniqueHandle lookup(CreateFileW(expected.c_str(),GENERIC_READ,
          FILE_SHARE_READ,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!lookup)return Status::failure(os_error());
      auto readback=observe_esp_bcd_member(lookup.get(),i);
      if(!readback)return Status::failure(readback.error());
      if(!same_file(held.value(),readback.value()))
        return Status::failure(rejected(ERROR_CRC));
    }
    proof=validate_bcd_store_member_set(members_);if(!proof)return proof;
    proof=source_->revalidate();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  // The immutable source and its physical roots outlive the run handles.
  std::unique_ptr<WindowsEspBcdPrivateEdit> source_;
  IWinReRegistrationTargetGuard& guard_;
  WindowsEspBcdTargetRoles roles_;
  HeldRole role_;
  std::wstring path_;
  std::array<UniqueHandle,4> files_;
  BcdStoreMemberSet members_{};
};

class WindowsEspBcdEditedStore final:public IWindowsEspBcdEditedStore {
 public:
  WindowsEspBcdEditedStore(std::unique_ptr<WindowsEspBcdRunCopy> source,
      IWinReRegistrationTargetGuard& guard)
      :source_(std::move(source)),guard_(guard),
       roles_(source_->target_roles()){}
  const std::wstring& edit_directory() const noexcept override{return path_;}
  const BcdStoreMemberSet& members() const noexcept override{return members_;}
  const WinReBcdStagePlan& winre_plan() const noexcept override{return winre_plan_;}
  const WindowsEspBcdTargetRoles& target_roles() const noexcept override{return roles_;}
  Result<std::vector<std::byte>> bcd_snapshot() override;
  Result<std::vector<std::byte>> stage_bytes();
  Status revalidate() override {return observe(false);}
  Status refresh_after_child(){return observe(true);}
  Status observe(bool accept_child_change) {
    auto proof=source_->revalidate();if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    const auto& request=source_->source_->request_;
    proof=verify_target(request.target.target);if(!proof)return proof;
    proof=verify_target_esp_partition(request.target.target,
        request.target.directory);if(!proof)return proof;
    if(!same_target_binding(roles_.target,source_->target_roles().target) ||
        roles_.native_volumes!=source_->target_roles().native_volumes)
      return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.parent_path!=path_ ||
        role_.directories.size()!=role_.directory_paths.size())
      return Status::failure(rejected(ERROR_INVALID_NAME));
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,true);if(!proof)return proof;
    }
    BcdStoreMemberSet next{};
    for(std::size_t i=0;i<files_.size();++i){
      if(!files_[i] || !members_[i])
        return Status::failure(rejected(ERROR_FILE_INVALID));
      const auto expected=path_+L"\\"+std::wstring(esp_bcd_names[i]);
      auto held=fat32_file_identity(files_[i].get());
      if(!held || !same_object(held.value(),initial_[i]))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      auto actual=final_path(files_[i].get());if(!actual)return Status::failure(actual.error());
      if(!equal_text(actual.value(),expected))
        return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
      UniqueHandle lookup(CreateFileW(expected.c_str(),GENERIC_READ|SYNCHRONIZE,
          FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!lookup)return Status::failure(os_error());
      auto current=observe_esp_bcd_member(lookup.get(),i);
      if(!current || !same_object(current.value().identity,initial_[i]))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      if(!accept_child_change && !same_file(current.value(),*members_[i]))
        return Status::failure(rejected(ERROR_CRC));
      next[i]=current.take_value();
    }
    proof=validate_bcd_store_member_set(next);if(!proof)return proof;
    if(accept_child_change)members_=std::move(next);
    proof=source_->revalidate();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  // The immutable run copy and target roles outlive the mutable file holds.
  std::unique_ptr<WindowsEspBcdRunCopy> source_;
  IWinReRegistrationTargetGuard& guard_;
  WindowsEspBcdTargetRoles roles_;
  HeldRole role_;
  std::wstring path_;
  std::array<UniqueHandle,4> files_;
  std::array<BcdStoreFileIdentity,4> initial_{};
  BcdStoreMemberSet members_{};
  WinReBcdStagePlan winre_plan_{};
  bool sealed_{};
};

std::array<std::wstring,3> esp_bcd_xml_names(const EspBcdXmlPreparation& plan,
    std::size_t index);

class WindowsEspBcdXmlStagedPair final:public IWindowsEspBcdXmlStagedPair {
 public:
  WindowsEspBcdXmlStagedPair(
      std::unique_ptr<IWindowsEspBcdEditedStore> stage,
      std::unique_ptr<IWindowsWinReRecoveryInputs> target,
      ICloneSourceWinReSnapshot& source,
      CloneSourceWinReSnapshotContent content,std::wstring active_set,
      CloneSourceSnapshotGuard source_guard,
      IWinReRegistrationTargetGuard& guard)
      :stage_(std::move(stage)),target_(std::move(target)),source_(source),
       content_(std::move(content)),active_set_(std::move(active_set)),
       source_guard_(std::move(source_guard)),guard_(guard),
       roots_(content_.recovery_xml?3U:2U),files_(content_.recovery_xml?6U:5U),
       paths_(files_.size()){}
  const EspBcdXmlPreparation& preparation() const noexcept override{return plan_;}
  Status revalidate() override {
    if(!source_guard_ || !equal_text(content_.snapshot_set_id,active_set_))
      return Status::failure(rejected(ERROR_INVALID_STATE));
    auto proof=source_guard_();if(!proof)return proof;
    proof=source_.revalidate();if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    proof=stage_->revalidate();if(!proof)return proof;
    proof=target_->revalidate();if(!proof)return proof;
    proof=verify_held_clone_source_winre_snapshot_content(content_,source_);
    if(!proof)return proof;
    proof=validate_esp_bcd_xml_preparation(plan_);if(!proof)return proof;
    for(std::size_t i=0;i<roots_.size();++i){
      proof=verify_volume(roots_[i]);if(!proof)return proof;
      if(roots_[i].directories.size()!=roots_[i].directory_paths.size())
        return Status::failure(rejected(ERROR_INVALID_STATE));
      for(std::size_t j=0;j<roots_[i].directories.size();++j){
        proof=verify_directory(roots_[i].directories[j].get(),
            roots_[i].directory_paths[j],roots_[i].binding.volume_serial_number,
            i==0U);
        if(!proof)return proof;
      }
    }
    for(std::size_t i=0;i<files_.size();++i){
      if(!files_[i])return Status::failure(rejected(ERROR_FILE_INVALID));
      const auto expected=i<4U?plan_.staged_bcd[i]:
          std::optional<WinReMetadataFile>(i==4U?plan_.staged_xml:plan_.recovery_xml->staged);
      if(!expected)return Status::failure(rejected(ERROR_FILE_INVALID));
      auto observed=i<4U?observe_esp_bcd_member(files_[i].get(),i):
          observe_file(files_[i].get(),256U*1024U);
      if(!observed || !same_file(observed.value(),*expected))
        return Status::failure(rejected(ERROR_CRC));
      auto actual=final_path(files_[i].get());if(!actual)return Status::failure(actual.error());
      if(!equal_text(actual.value(),paths_[i]))
        return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
      UniqueHandle lookup(CreateFileW(paths_[i].c_str(),GENERIC_READ|SYNCHRONIZE,
          FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!lookup)return Status::failure(os_error());
      auto readback=i<4U?observe_esp_bcd_member(lookup.get(),i):
          observe_file(lookup.get(),256U*1024U);
      if(!readback || !same_file(readback.value(),*expected))
        return Status::failure(rejected(ERROR_CRC));
      const auto names=esp_bcd_xml_names(plan_,i);
      const auto backup=roots_[i<4U?0U:i-3U].parent_path+L"\\"+names[2];
      if(GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES ||
          GetLastError()!=ERROR_FILE_NOT_FOUND)
        return Status::failure(rejected(ERROR_FILE_EXISTS));
    }
    proof=stage_->revalidate();if(!proof)return proof;
    proof=target_->revalidate();if(!proof)return proof;
    proof=source_guard_();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  std::unique_ptr<IWindowsEspBcdEditedStore> stage_;
  std::unique_ptr<IWindowsWinReRecoveryInputs> target_;
  ICloneSourceWinReSnapshot& source_;
  CloneSourceWinReSnapshotContent content_;
  std::wstring active_set_;
  CloneSourceSnapshotGuard source_guard_;
  IWinReRegistrationTargetGuard& guard_;
  EspBcdXmlPreparation plan_;
  std::vector<HeldRole> roots_;
  std::vector<UniqueHandle> files_;
  std::vector<std::wstring> paths_;
};

class SourceBoundEspBcdXmlGuard final:public IWinReRegistrationTargetGuard {
 public:
  SourceBoundEspBcdXmlGuard(ICloneSourceWinReSnapshot& source,
      CloneSourceWinReSnapshotContent content,std::wstring active_set,
      CloneSourceSnapshotGuard source_guard,
      WindowsWinReRecoveryInputs& inputs)
      :source_(source),content_(std::move(content)),
       active_set_(std::move(active_set)),source_guard_(std::move(source_guard)),
       inputs_(inputs){}
  Status revalidate_target() override {
    if(!source_guard_ || !equal_text(content_.snapshot_set_id,active_set_))
      return Status::failure(rejected(ERROR_INVALID_STATE));
    auto proof=source_guard_();if(!proof)return proof;
    proof=source_.revalidate();if(!proof)return proof;
    proof=verify_held_clone_source_winre_snapshot_content(content_,source_);
    if(!proof)return proof;
    proof=inputs_.validate_inputs(true);if(!proof)return proof;
    return source_guard_();
  }
 private:
  ICloneSourceWinReSnapshot& source_;
  CloneSourceWinReSnapshotContent content_;
  std::wstring active_set_;
  CloneSourceSnapshotGuard source_guard_;
  WindowsWinReRecoveryInputs& inputs_;
};

class WindowsEspBcdXmlOwnedPublication final:
    public IWindowsEspBcdXmlOwnedPublication {
 public:
  WindowsEspBcdXmlOwnedPublication(ICloneSourceWinReSnapshot& source,
      CloneSourceWinReSnapshotContent content,std::wstring active_set,
      CloneSourceSnapshotGuard source_guard,
      WindowsWinReRecoveryInputs& inputs,EspBcdXmlPreparation plan)
      :source_guard_(source,std::move(content),std::move(active_set),
           std::move(source_guard),inputs),
       guard_([this] { return source_guard_.revalidate_target(); }),plan_(std::move(plan)){}
  Status revalidate() override {
    if(!session_ || !record_)return Status::failure(rejected(ERROR_INVALID_STATE));
    auto proof=guard_.revalidate_target();if(!proof)return proof;
    if(!used_ && staged_){
      auto* input=dynamic_cast<WindowsEspBcdXmlStagedPair*>(staged_.get());
      if(!input)return Status::failure(rejected(ERROR_INVALID_STATE));
      // The session now exclusively observes the live/staged names.
      // Revalidate only the retained source and recovery-input chain here;
      // the old stage's temporary name lookups conflict with exclusive holds.
      proof=input->stage_->revalidate();if(!proof)return proof;
      proof=input->target_->revalidate();if(!proof)return proof;
    }
    auto snapshot=session_->observe();if(!snapshot)return Status::failure(snapshot.error());
    auto journal=record_->read();if(!journal)return Status::failure(journal.error());
    return guard_.revalidate_target();
  }
  Result<EspBcdXmlReport> publish() override {
    if(used_ || !session_ || !record_)
      return Result<EspBcdXmlReport>::failure(rejected(ERROR_INVALID_STATE));
    auto proof=revalidate();
    if(!proof)return Result<EspBcdXmlReport>::failure(proof.error());
    used_=true;
    return publish_esp_bcd_xml_set(plan_,*session_,*record_,guard_);
  }
  SourceBoundEspBcdXmlGuard source_guard_;
  EspBcdXmlPublicationGuard guard_;
  EspBcdXmlPreparation plan_;
  std::unique_ptr<IWindowsEspBcdXmlStagedPair> staged_;
  std::unique_ptr<IEspBcdXmlSession> session_;
  std::unique_ptr<IEspBcdXmlRecordStore> record_;
  bool used_{};
};

class WindowsEspBcdXmlRecordStore final:public IEspBcdXmlRecordStore {
 public:
  WindowsEspBcdXmlRecordStore(EspBcdXmlPreparation plan,
      clonecore::StableDiskIdentity target,HeldRole role,
      IWinReRegistrationTargetGuard& guard,EspBcdXmlRecordBytes prepared)
      :plan_(std::move(plan)),target_(std::move(target)),role_(std::move(role)),
       location_guard_([this,&guard]{return verify_location(guard);}),prepared_(std::move(prepared)) {
    static constexpr wchar_t hex[]=L"0123456789abcdef";
    std::wstring suffix; suffix.reserve(32U);
    for(const auto byte:plan_.transaction_id){const auto n=std::to_integer<unsigned>(byte);
      suffix+=hex[n>>4U];suffix+=hex[n&15U];}
    path_=role_.parent_path+L"\\.ytec-esp-"+suffix+L"-bcd-xml.journal";
  }
  Status create_prepared(const EspBcdXmlPreparation& plan) override {
    if(!same_plan(plan)||journal_)return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto absent=read();if(!absent)return Status::failure(absent.error());
    if(absent.value())return Status::failure(rejected(ERROR_FILE_EXISTS));
    auto proof=revalidate();if(!proof)return proof;
    journal_=UniqueHandle(CreateFileW(path_.c_str(),GENERIC_READ|GENERIC_WRITE|SYNCHRONIZE,
        FILE_SHARE_READ,nullptr,CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
    if(!journal_)return Status::failure(os_error());
    auto identity=fat32_file_identity(journal_.get());
    if(!identity)return Status::failure(identity.error());
    created_=identity.value();
    proof=append(prepared_,0U);if(!proof)return proof;
    auto verified=read();
    if(!verified)return Status::failure(verified.error());
    return verified.value() && verified.value()->state==EspBcdXmlRecordState::prepared?
        clonecore::success_status():Status::failure(rejected(ERROR_FILE_INVALID));
  }
  Result<std::optional<EspBcdXmlRecord>> read() override {
    using R=Result<std::optional<EspBcdXmlRecord>>;
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!journal_){
      UniqueHandle foreign(CreateFileW(path_.c_str(),FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(foreign)return R::failure(rejected(ERROR_FILE_EXISTS));
      const auto code=GetLastError();
      return code==ERROR_FILE_NOT_FOUND?R::success(std::nullopt):R::failure(rejected(code));
    }
    proof=verify_journal(journal_.get());if(!proof)return R::failure(proof.error());
    if(!FlushFileBuffers(journal_.get()))return R::failure(os_error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!FlushFileBuffers(role_.volume.get()))return R::failure(os_error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    auto parsed=read_matching_journal(created_->file_id,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE);
    if(!parsed)return R::failure(parsed.error());
    const auto state=parsed.value().state;
    if((state!=EspBcdXmlRecordState::prepared && intended_!=state) ||
        (proven_ && *proven_!=state))return R::failure(rejected(ERROR_FILE_INVALID));
    if(state!=EspBcdXmlRecordState::prepared)proven_=state;
    parsed.value().durability_verified=true;
    return R::success(parsed.take_value());
  }
  Result<EspBcdXmlRecordState> inspect_closed(const std::array<std::byte,16>& recorded_id) {
    using R=Result<EspBcdXmlRecordState>;
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    // Exclude writers and replacement throughout the independent read.
    auto parsed=read_matching_journal(recorded_id,FILE_SHARE_READ);
    if(!parsed)return R::failure(parsed.error());
    return R::success(parsed.value().state);
  }
  Status set_terminal(const EspBcdXmlPreparation& plan,EspBcdXmlRecordState state) override {
    if(!same_plan(plan)||(state!=EspBcdXmlRecordState::committed &&
        state!=EspBcdXmlRecordState::rolled_back))
      return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto prior=read();if(!prior)return Status::failure(prior.error());
    if(!prior.value())return Status::failure(rejected(ERROR_FILE_NOT_FOUND));
    if(prior.value()->state!=EspBcdXmlRecordState::prepared)
      return prior.value()->state==state?clonecore::success_status():
          Status::failure(rejected(ERROR_INVALID_STATE));
    auto encoded=serialize_esp_bcd_xml_record({plan,state,false});
    if(!encoded)return Status::failure(encoded.error());
    intended_=state;
    auto written=append(encoded.value(),prepared_.size());
    if(!written)return written;
    auto verified=read();if(!verified)return Status::failure(verified.error());
    return verified.value() && verified.value()->state==state?
        clonecore::success_status():Status::failure(rejected(ERROR_FILE_INVALID));
  }
 private:
  bool same_plan(const EspBcdXmlPreparation& plan) const {
    auto bytes=serialize_esp_bcd_xml_record({plan,EspBcdXmlRecordState::prepared,false});
    return bytes && bytes.value()==prepared_;
  }
  Status revalidate() {return location_guard_.revalidate_target();}
  Status verify_location(IWinReRegistrationTargetGuard& owner) {
    auto proof=owner.revalidate_target();if(!proof)return proof;
    proof=verify_target(target_);if(!proof)return proof;
    proof=verify_target_esp_partition(target_,role_.binding);if(!proof)return proof;
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto identified=diskmodel::reidentify_read_only_physical_disk(target_,*inventory);
    if(!identified)return Status::failure(identified.error());
    proof=verify_esp_bcd_xml_target_binding(plan_,target_,identified.value().observed);
    if(!proof)return proof;
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.directories.size()!=role_.directory_paths.size())return Status::failure(rejected());
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),role_.directory_paths[i],
          role_.binding.volume_serial_number,true);if(!proof)return proof;
    }
    return owner.revalidate_target();
  }
  Result<BcdStoreFileIdentity> journal_identity(
      HANDLE file,const std::array<std::byte,16>& expected_id) const {
    using R=Result<BcdStoreFileIdentity>;
    auto current=fat32_file_identity(file);if(!current)return current;
    auto path=final_path(file);if(!path)return R::failure(path.error());
    if(current.value().volume_serial_number!=role_.binding.volume_serial_number ||
        current.value().file_id!=expected_id || !equal_text(path.value(),path_))
      return R::failure(rejected(ERROR_FILE_INVALID));
    return current;
  }
  Result<EspBcdXmlRecord> read_matching_journal(
      const std::array<std::byte,16>& expected_id,DWORD share) {
    using R=Result<EspBcdXmlRecord>;
    UniqueHandle reader(CreateFileW(path_.c_str(),GENERIC_READ,share,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!reader)return R::failure(os_error());
    auto before=journal_identity(reader.get(),expected_id);if(!before)return R::failure(before.error());
    const auto length=before.value().length;
    if(length!=prepared_.size() && length!=2U*prepared_.size())
      return R::failure(rejected(ERROR_FILE_INVALID));
    std::array<std::byte,2U*kEspBcdDualXmlRecordBytes+1U> bytes{};DWORD count{};
    if(!ReadFile(reader.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&count,nullptr))
      return R::failure(os_error());
    auto after=journal_identity(reader.get(),expected_id);if(!after)return R::failure(after.error());
    if(count!=length || !equivalent_bcd_store_file_identity(before.value(),after.value()))
      return R::failure(rejected(ERROR_FILE_INVALID));
    if(journal_){
      auto held=verify_journal(journal_.get());if(!held)return R::failure(held.error());
    }
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    return parse_bound_esp_bcd_xml_journal(std::span(bytes).first(count),prepared_);
  }
  Status verify_journal(HANDLE file) const {
    if(!created_)return Status::failure(rejected(ERROR_FILE_INVALID));
    const auto identity=journal_identity(file,created_->file_id);
    return identity?clonecore::success_status():Status::failure(identity.error());
  }
  Status append(const EspBcdXmlRecordBytes& bytes,std::uint64_t offset) {
    auto proof=revalidate();if(!proof)return proof;
    proof=verify_journal(journal_.get());if(!proof)return proof;
    LARGE_INTEGER size{};if(!GetFileSizeEx(journal_.get(),&size))return Status::failure(os_error());
    if(size.QuadPart<0 || static_cast<std::uint64_t>(size.QuadPart)!=offset)
      return Status::failure(rejected(ERROR_FILE_INVALID));
    LARGE_INTEGER location{};location.QuadPart=static_cast<LONGLONG>(offset);
    if(!SetFilePointerEx(journal_.get(),location,nullptr,FILE_BEGIN))return Status::failure(os_error());
    proof=revalidate();if(!proof)return proof;
    DWORD n{};if(!WriteFile(journal_.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr))
      return Status::failure(os_error());
    return n==bytes.size()?clonecore::success_status():Status::failure(rejected(ERROR_WRITE_FAULT));
  }
  EspBcdXmlPreparation plan_;
  clonecore::StableDiskIdentity target_;
  HeldRole role_;
  EspBcdXmlPublicationGuard location_guard_;
  EspBcdXmlRecordBytes prepared_;
  std::wstring path_;
  UniqueHandle journal_;
  std::optional<BcdStoreFileIdentity> created_;
  std::optional<EspBcdXmlRecordState> intended_,proven_;
};

std::array<std::wstring,3> esp_bcd_xml_names(const EspBcdXmlPreparation& plan,
    std::size_t index) {
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring tx;tx.reserve(32U);
  for(const auto byte:plan.transaction_id){const auto n=std::to_integer<unsigned>(byte);
    tx+=hex[n>>4U];tx+=hex[n&15U];}
  const std::wstring live=index<4U?std::wstring(esp_bcd_names[index]):L"ReAgent.xml";
  const auto private_name=L".ytec-esp-"+tx+L"-"+live;
  return {live,private_name+L".new",private_name+L".old"};
}

class WindowsEspBcdXmlSession final:public IEspBcdXmlSession {
 public:
  WindowsEspBcdXmlSession(EspBcdXmlPreparation plan,
      clonecore::StableDiskIdentity target,IWinReRegistrationTargetGuard& guard)
      :roles_(plan.recovery_xml?3U:2U),plan_(std::move(plan)),target_(std::move(target)),
       location_guard_([this,&guard]{return verify_location(guard);}) {
    for(std::size_t i=0;i<names_.size();++i)names_[i]=esp_bcd_xml_names(plan_,i);
  }
  Status preflight() {
    auto proof=revalidate_physical();if(!proof)return proof;
    for(std::size_t i=0;i<role_count();++i){
      const auto& role=directory(i);
      for(std::size_t position=0;position<3U;++position){
        const auto& expected=planned(i,position);
        const auto path=role.parent_path+L"\\"+names_[i][position];
        if(!expected){
          UniqueHandle foreign(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
              FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
              FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
          if(foreign)return Status::failure(rejected(ERROR_FILE_EXISTS));
          if(GetLastError()!=ERROR_FILE_NOT_FOUND)return Status::failure(os_error());
          continue;
        }
        UniqueHandle handle(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!handle)return Status::failure(os_error());
        auto observed=inspect(handle.get(),i);if(!observed)return Status::failure(observed.error());
        auto actual=final_path(handle.get());if(!actual)return Status::failure(actual.error());
        if(!same_file(observed.value(),*expected) || !equal_text(actual.value(),path) ||
            observed.value().identity.volume_serial_number!=role.binding.volume_serial_number)
          return Status::failure(rejected(ERROR_FILE_INVALID));
        owned_[i].push_back({std::move(handle),*expected});
      }
    }
    auto snapshot=observe();return snapshot?clonecore::success_status():Status::failure(snapshot.error());
  }
  Result<EspBcdXmlSnapshot> observe() override {
    using R=Result<EspBcdXmlSnapshot>;
    auto proof=revalidate_physical();if(!proof)return R::failure(proof.error());
    EspBcdXmlSnapshot snapshot{};
    EspBcdXmlSnapshot current_snapshot{};
    for(std::size_t i=0;i<role_count();++i){
      const auto& role=directory(i);
      for(auto& file:owned_[i]){
        auto current=inspect(file.handle.get(),i);if(!current)return R::failure(current.error());
        const auto& before=file.reviewed;
        if(current.value().identity.volume_serial_number!=before.identity.volume_serial_number ||
            current.value().identity.length!=before.identity.length ||
            current.value().identity.last_write_time!=before.identity.last_write_time ||
            current.value().sha256!=before.sha256 ||
            (i>=4U && current.value().identity.file_id!=before.identity.file_id))
          return R::failure(rejected(ERROR_FILE_INVALID));
        auto actual=final_path(file.handle.get());if(!actual)return R::failure(actual.error());
        bool matched=false;
        for(std::size_t position=0;position<3U;++position){
          const auto path=role.parent_path+L"\\"+names_[i][position];
          if(equal_text(actual.value(),path)){
            if(snapshot[i][position])return R::failure(rejected(ERROR_FILE_INVALID));
            // Preserve the reviewed identity for the pure transaction classifier.
            // FAT32 may assign a different file index after an owned rename.
             snapshot[i][position]=before;
             current_snapshot[i][position]=current.value();
             matched=true;break;
          }
        }
        if(!matched)return R::failure(rejected(ERROR_FILE_INVALID));
      }
      for(std::size_t position=0;position<3U;++position){
        const auto path=role.parent_path+L"\\"+names_[i][position];
        UniqueHandle lookup(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!lookup){const auto code=GetLastError();
          if(code==ERROR_FILE_NOT_FOUND && !snapshot[i][position])continue;
          return R::failure(rejected(code));}
        if(!snapshot[i][position])return R::failure(rejected(ERROR_FILE_EXISTS));
        auto looked=inspect(lookup.get(),i);if(!looked)return R::failure(looked.error());
        if(!current_snapshot[i][position])return R::failure(rejected(ERROR_FILE_INVALID));
        proof=verify_esp_bcd_xml_lookup_readback(*snapshot[i][position],
            *current_snapshot[i][position],looked.value(),i<4U);
        if(!proof)return R::failure(proof.error());
      }
    }
    proof=revalidate_physical();if(!proof)return R::failure(proof.error());
    return R::success(std::move(snapshot));
  }
  Status move_no_replace(EspBcdXmlRole role,EspBcdXmlPosition from,
      EspBcdXmlPosition to,const WinReMetadataFile& expected) override {
    const auto i=static_cast<std::size_t>(role),a=static_cast<std::size_t>(from),
        b=static_cast<std::size_t>(to);
    if(i>=role_count() || a>=3U || b>=3U || a==b)return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto before=observe();if(!before)return Status::failure(before.error());
    if(!before.value()[i][a] || before.value()[i][b] ||
        !same_file(*before.value()[i][a],expected))
      return Status::failure(rejected(ERROR_FILE_INVALID));
    for(auto& file:owned_[i])if(same_file(file.reviewed,expected)){
      auto proof=revalidate_physical();if(!proof)return proof;
      auto& parent=directory(i);
      auto renamed=detail::metadata_rename_no_replace(file.handle.get(),
          parent.directories.back().get(),names_[i][b]);
      if(!renamed)return renamed;
      // Complete the authorized rename on the held volume before the next
      // ownership check can stop the transaction and take the disk offline.
      if(!FlushFileBuffers(file.handle.get()) || !FlushFileBuffers(parent.volume.get()))
        return Status::failure(os_error());
      return clonecore::success_status();
    }
    return Status::failure(rejected(ERROR_FILE_INVALID));
  }
  Status flush_owned() override {
    auto before=observe();if(!before)return Status::failure(before.error());
    for(std::size_t i=0;i<owned_.size();++i){
      for(auto& file:owned_[i]){
        auto proof=revalidate_physical();if(!proof)return proof;
        if(!FlushFileBuffers(file.handle.get()))return Status::failure(os_error());
      }
    }
    for(auto& role:roles_){auto proof=revalidate_physical();if(!proof)return proof;
      if(!FlushFileBuffers(role.volume.get()))return Status::failure(os_error());}
    auto after=observe();return after?clonecore::success_status():Status::failure(after.error());
  }
  std::vector<HeldRole> roles_;
 private:
  std::size_t role_count() const {return plan_.recovery_xml?6U:5U;}
  const HeldRole& directory(std::size_t i) const {return roles_[i<4U?0U:i-3U];}
  std::optional<WinReMetadataFile> planned(std::size_t i,std::size_t position) const {
    if(position==2U)return std::nullopt;
    if(i==5U)return position==0U?plan_.recovery_xml->prior:plan_.recovery_xml->staged;
    if(i==4U)return position==0U?plan_.prior_xml:plan_.staged_xml;
    return position==0U?plan_.prior_bcd[i]:plan_.staged_bcd[i];
  }
  Result<BcdStoreFileIdentity> inspect_identity(HANDLE handle,std::size_t i) const {
    return i<4U?fat32_file_identity(handle):detail::metadata_file_identity(handle);
  }
  Result<WinReMetadataFile> inspect(HANDLE handle,std::size_t i) const {
    return i<4U?observe_esp_bcd_member(handle,i):observe_file(handle,256ULL*1024ULL);
  }
  Status revalidate_physical() {return location_guard_.revalidate_target();}
  Status verify_location(IWinReRegistrationTargetGuard& owner) {
    auto proof=owner.revalidate_target();if(!proof)return proof;
    proof=verify_target(target_);if(!proof)return proof;
    proof=verify_target_esp_partition(target_,roles_[0].binding);if(!proof)return proof;
    auto inventory=diskmodel::make_windows_disk_inventory_provider();
    auto identified=diskmodel::reidentify_read_only_physical_disk(target_,*inventory);
    if(!identified)return Status::failure(identified.error());
    proof=verify_esp_bcd_xml_target_binding(plan_,target_,identified.value().observed);
    if(!proof)return proof;
    for(auto& role:roles_){
      proof=verify_volume(role);if(!proof)return proof;
      if(role.directories.size()!=role.directory_paths.size())return Status::failure(rejected());
      for(std::size_t j=0;j<role.directories.size();++j){
        proof=verify_directory(role.directories[j].get(),role.directory_paths[j],
            role.binding.volume_serial_number,
            equal_text(role.binding.location.file_system,L"FAT32"));
        if(!proof)return proof;
      }
    }
    return owner.revalidate_target();
  }
  EspBcdXmlPreparation plan_;
  clonecore::StableDiskIdentity target_;
  EspBcdXmlPublicationGuard location_guard_;
  std::array<std::array<std::wstring,3>,6> names_;
  // File holds close before their ancestor directories and volumes.
  std::array<std::vector<HeldFile>,6> owned_;
};
Status acquire_role(HeldRole& role,const WinReMetadataPlan& plan,std::size_t index) {
  auto directory=acquire_directory(role);if(!directory)return directory;
  const auto& binding=role.binding;role.names=file_names(plan,index);
  for(const auto& name:role.names){
    const auto path=role.parent_path+L"\\"+name;
    UniqueHandle handle(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!handle){const auto code=GetLastError();if(code==ERROR_FILE_NOT_FOUND)continue;
      return Status::failure(clonecore::make_win32_error(clonecore::ErrorCode::io_failed,L"WinRE metadata file hold",code));}
    auto file=observe_file(handle.get(),index==0U?16ULL*1024ULL*1024ULL:256ULL*1024ULL);
    if(!file)return Status::failure(file.error());
    const auto& pair=plan.files[index];
    if(file.value().identity.volume_serial_number!=binding.volume_serial_number ||
      (!same_file(file.value(),pair.replacement) && (!pair.prior || !same_file(file.value(),*pair.prior))))
      return Status::failure(rejected(ERROR_FILE_INVALID));
    role.files.push_back({std::move(handle),file.take_value()});
  }
  return clonecore::success_status();
}
Result<std::vector<std::byte>> bcd_bytes(HANDLE file) {
  using R=Result<std::vector<std::byte>>;
  auto id=detail::metadata_file_identity(file);if(!id)return R::failure(id.error());
  if(id.value().length<4096U||id.value().length>16U*1024U*1024U)return R::failure(rejected(ERROR_FILE_INVALID));
  LARGE_INTEGER zero{};if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))return R::failure(os_error());
  std::vector<std::byte> bytes(static_cast<std::size_t>(id.value().length));DWORD n{};
  if(!ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr))return R::failure(os_error());
  if(n!=bytes.size())return R::failure(rejected(ERROR_READ_FAULT));
  auto after=detail::metadata_file_identity(file);if(!after)return R::failure(after.error());
  if(!equivalent_bcd_store_file_identity(id.value(),after.value()))return R::failure(rejected(ERROR_FILE_INVALID));
  return R::success(std::move(bytes));
}
Result<std::vector<std::byte>> esp_bcd_bytes(HANDLE file) {
  using R=Result<std::vector<std::byte>>;
  auto before=fat32_file_identity(file);if(!before)return R::failure(before.error());
  if(before.value().length<4096U || before.value().length>16U*1024U*1024U)
    return R::failure(rejected(ERROR_FILE_INVALID));
  LARGE_INTEGER zero{};
  if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))return R::failure(os_error());
  std::vector<std::byte> bytes(static_cast<std::size_t>(before.value().length));
  DWORD n{};
  if(!ReadFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr))
    return R::failure(os_error());
  if(n!=bytes.size())return R::failure(rejected(ERROR_READ_FAULT));
  auto after=fat32_file_identity(file);if(!after)return R::failure(after.error());
  if(!equivalent_bcd_store_file_identity(before.value(),after.value()))
    return R::failure(rejected(ERROR_FILE_INVALID));
  return R::success(std::move(bytes));
}
Result<std::array<std::byte,32>> esp_bcd_buffer_sha256(
    std::span<const std::byte> bytes) {
  using R=Result<std::array<std::byte,32>>;
  if(bytes.size()<4096U || bytes.size()>16U*1024U*1024U)
    return R::failure(rejected(ERROR_FILE_INVALID));
  struct Hash final {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    std::vector<UCHAR> object;
    ~Hash(){if(hash)BCryptDestroyHash(hash);
      if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0U);}
  } holder;
  auto status=BCryptOpenAlgorithmProvider(&holder.algorithm,BCRYPT_SHA256_ALGORITHM,
      nullptr,0U);
  if(!BCRYPT_SUCCESS(status))return R::failure(rejected(ERROR_INVALID_FUNCTION));
  ULONG object_length{},digest_length{},returned{};
  status=BCryptGetProperty(holder.algorithm,BCRYPT_OBJECT_LENGTH,
      reinterpret_cast<PUCHAR>(&object_length),sizeof(object_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status) || returned!=sizeof(object_length) ||
      object_length==0U || object_length>1024U*1024U)
    return R::failure(rejected(ERROR_INVALID_DATA));
  status=BCryptGetProperty(holder.algorithm,BCRYPT_HASH_LENGTH,
      reinterpret_cast<PUCHAR>(&digest_length),sizeof(digest_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status) || returned!=sizeof(digest_length) ||
      digest_length!=32U)return R::failure(rejected(ERROR_INVALID_DATA));
  holder.object.resize(object_length);
  status=BCryptCreateHash(holder.algorithm,&holder.hash,holder.object.data(),
      object_length,nullptr,0U,0U);
  if(!BCRYPT_SUCCESS(status))return R::failure(rejected(ERROR_INVALID_FUNCTION));
  status=BCryptHashData(holder.hash,
      reinterpret_cast<PUCHAR>(const_cast<std::byte*>(bytes.data())),
      static_cast<ULONG>(bytes.size()),0U);
  if(!BCRYPT_SUCCESS(status))return R::failure(rejected(ERROR_INVALID_DATA));
  std::array<std::byte,32> digest{};
  status=BCryptFinishHash(holder.hash,
      reinterpret_cast<PUCHAR>(digest.data()),
      static_cast<ULONG>(digest.size()),0U);
  if(!BCRYPT_SUCCESS(status))return R::failure(rejected(ERROR_INVALID_DATA));
  return R::success(digest);
}
Result<std::vector<std::byte>> WindowsEspBcdStoreMembers::bcd_snapshot() {
  using R=Result<std::vector<std::byte>>;
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  if(!files_[0] || !members_[0])return R::failure(rejected(ERROR_FILE_INVALID));
  auto bytes=target_recovery_?bcd_bytes(files_[0].get()):
      esp_bcd_bytes(files_[0].get());
  if(!bytes)return R::failure(bytes.error());
  if(bytes.value().size()!=members_[0]->identity.length)
    return R::failure(rejected(ERROR_FILE_INVALID));
  auto digest=esp_bcd_buffer_sha256(bytes.value());
  if(!digest)return R::failure(digest.error());
  if(digest.value()!=members_[0]->sha256)return R::failure(rejected(ERROR_CRC));
  proof=revalidate();if(!proof)return R::failure(proof.error());
  return R::success(bytes.take_value());
}
Result<std::vector<std::byte>> WindowsEspBcdWorkCopy::bcd_snapshot() {
  using R=Result<std::vector<std::byte>>;
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  if(!files_[0] || !members_[0])return R::failure(rejected(ERROR_FILE_INVALID));
  auto bytes=esp_bcd_bytes(files_[0].get());if(!bytes)return R::failure(bytes.error());
  if(bytes.value().size()!=members_[0]->identity.length)
    return R::failure(rejected(ERROR_FILE_INVALID));
  auto digest=esp_bcd_buffer_sha256(bytes.value());
  if(!digest)return R::failure(digest.error());
  if(digest.value()!=members_[0]->sha256)return R::failure(rejected(ERROR_CRC));
  proof=revalidate();if(!proof)return R::failure(proof.error());
  return R::success(bytes.take_value());
}
Result<std::vector<std::byte>> WindowsEspBcdRunCopy::bcd_snapshot() {
  using R=Result<std::vector<std::byte>>;
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  if(!files_[0] || !members_[0])return R::failure(rejected(ERROR_FILE_INVALID));
  auto bytes=esp_bcd_bytes(files_[0].get());if(!bytes)return R::failure(bytes.error());
  if(bytes.value().size()!=members_[0]->identity.length)
    return R::failure(rejected(ERROR_FILE_INVALID));
  auto digest=esp_bcd_buffer_sha256(bytes.value());
  if(!digest)return R::failure(digest.error());
  if(digest.value()!=members_[0]->sha256)return R::failure(rejected(ERROR_CRC));
  proof=revalidate();if(!proof)return R::failure(proof.error());
  return R::success(bytes.take_value());
}
Result<std::vector<std::byte>> WindowsEspBcdEditedStore::bcd_snapshot() {
  if(!sealed_)return Result<std::vector<std::byte>>::failure(
      rejected(ERROR_INVALID_STATE));
  return stage_bytes();
}
Result<std::vector<std::byte>> WindowsEspBcdEditedStore::stage_bytes() {
  using R=Result<std::vector<std::byte>>;
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  const auto path=path_+L"\\BCD";
  UniqueHandle lookup(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!lookup)return R::failure(os_error());
  auto bytes=esp_bcd_bytes(lookup.get());if(!bytes)return R::failure(bytes.error());
  if(!members_[0] || bytes.value().size()!=members_[0]->identity.length)
    return R::failure(rejected(ERROR_FILE_INVALID));
  auto digest=esp_bcd_buffer_sha256(bytes.value());
  if(!digest || digest.value()!=members_[0]->sha256)
    return R::failure(rejected(ERROR_CRC));
  proof=revalidate();if(!proof)return R::failure(proof.error());
  return R::success(bytes.take_value());
}
Result<std::wstring> native_volume_name(const WinReMetadataDirectoryBinding& binding) {
  using R=Result<std::wstring>;
  if(!valid_volume(binding.volume_name))return R::failure(rejected(ERROR_INVALID_NAME));
  const auto name=binding.volume_name.substr(4U,binding.volume_name.size()-5U);
  std::vector<wchar_t> buffer(32768U);
  const DWORD n=QueryDosDeviceW(name.c_str(),buffer.data(),static_cast<DWORD>(buffer.size()));
  if(n==0U)return R::failure(os_error());
  if(n>buffer.size())return R::failure(rejected(ERROR_INVALID_DATA));
  const auto first=std::find(buffer.begin(),buffer.begin()+n,L'\0');
  if(first==buffer.begin()+n||first==buffer.begin()||
      std::any_of(first,buffer.begin()+n,[](auto c){return c!=L'\0';}))return R::failure(rejected(ERROR_INVALID_DATA));
  return R::success(std::wstring(buffer.begin(),first));
}
bool guid_matches(std::wstring_view text,const BcdDeviceGuid& expected) {
  if(text.size()!=38U||text.front()!=L'{'||text.back()!=L'}')return false;
  GUID guid{};const std::wstring terminated(text);
  return SUCCEEDED(CLSIDFromString(terminated.c_str(),&guid))&&std::memcmp(&guid,expected.data(),expected.size())==0;
}
Status stage_physical_binding(const WindowsWinReBcdStageRequest& request) {
  if(request.target.is_system_disk)return Status::failure(rejected(ERROR_ACCESS_DENIED));
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto found=diskmodel::reidentify_read_only_physical_disk(request.target,*inventory);
  if(!found)return Status::failure(found.error());const auto& d=found.value().observed;
  if(d.disk_number!=request.target.disk_number||d.is_system_disk||d.offline!=false||d.read_only!=false||d.removable!=false)
    return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  for(std::size_t i=0U;i<3U;++i){
    const auto& extent=request.directories[i].location;const diskmodel::PartitionInfo* partition=nullptr;
    if(extent.disk_number!=d.disk_number)return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    for(const auto& p:d.partitions)if(p.offset_bytes==extent.starting_offset&&p.size_bytes==extent.extent_length){
      if(partition)return Status::failure(rejected(ERROR_INVALID_DATA));partition=&p;
    }
    if(!partition)return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    if(i==0U)continue;
    const auto& logical=i==1U?request.logical.windows_partition:request.logical.recovery_partition;
    if(const auto* m=std::get_if<BcdMbrPartitionReference>(&logical)){
      wchar_t signature[11]{};
      if(swprintf_s(signature,L"0x%08X",m->signature)<0||d.partition_style!=diskmodel::PartitionStyle::mbr||
          partition->style!=diskmodel::PartitionStyle::mbr||m->offset!=extent.starting_offset||!equal_text(d.disk_identifier,signature))
        return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    }else{
      const auto& g=std::get<BcdGptPartitionReference>(logical);
      if(d.partition_style!=diskmodel::PartitionStyle::gpt||partition->style!=diskmodel::PartitionStyle::gpt||
          !guid_matches(d.disk_identifier,g.disk_guid)||!guid_matches(partition->identifier,g.partition_guid))
        return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
    }
  }
  return clonecore::success_status();
}
struct StageSecurity final {
  PSECURITY_DESCRIPTOR descriptor{};
  SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES),nullptr,FALSE};
  ~StageSecurity(){if(descriptor)LocalFree(descriptor);}
  Status create(const wchar_t* sddl){
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl,SDDL_REVISION_1,&descriptor,nullptr))return Status::failure(os_error());
    attributes.lpSecurityDescriptor=descriptor;return clonecore::success_status();
  }
};
class WindowsWinReBcdStage final:public IWindowsWinReBcdStage {
 public:
  WindowsWinReBcdStage(WindowsWinReBcdStageRequest request,IWinReRegistrationTargetGuard& guard)
    :request_(std::move(request)),guard_(guard){}
  const WinReBcdStagePlan& plan() const noexcept override{return plan_;}
  const WinReMetadataFile& prior() const noexcept override{return request_.reviewed_bcd;}
  const WinReMetadataFile& replacement() const noexcept override{return replacement_;}
  const std::wstring& stage_path() const noexcept override{return final_stage_path_;}
  Status physical(){
    auto proof=guard_.revalidate_target();if(!proof)return proof;
    proof=stage_physical_binding(request_);if(!proof)return proof;
    for(const auto& role:roles_){proof=verify_volume(role);if(!proof)return proof;
      proof=verify_directory(role.directories.back().get(),role.parent_path,role.binding.volume_serial_number);if(!proof)return proof;}
    if(private_){proof=verify_directory(private_.get(),work_path_,roles_[0].binding.volume_serial_number);if(!proof)return proof;}
    for(std::size_t i=1U;i<3U;++i){auto name=native_volume_name(roles_[i].binding);if(!name)return Status::failure(name.error());
      const auto& expected=i==1U?logical_.windows_native_volume:logical_.recovery_native_volume;
      if(!equal_text(name.value(),expected))return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));}
    return guard_.revalidate_target();
  }
  Status revalidate() override {
    auto proof=physical();if(!proof)return proof;
    if(live_){auto live=observe_file(live_.get(),16U*1024U*1024U);if(!live)return Status::failure(live.error());
      auto path=final_path(live_.get());if(!path)return Status::failure(path.error());
      if(!same_file(live.value(),request_.reviewed_bcd)||!equivalent_bcd_store_file_identity(live.value().identity,request_.reviewed_bcd.identity)||
          !equal_text(path.value(),roles_[0].parent_path+L"\\BCD"))return Status::failure(rejected(ERROR_FILE_INVALID));}
    if(stage_||working_hold_){const HANDLE handle=stage_?stage_.get():working_hold_.get();
      auto id=detail::metadata_file_identity(handle);if(!id)return Status::failure(id.error());
      auto path=final_path(handle);if(!path)return Status::failure(path.error());
      if(!same_object(id.value(),created_)||id.value().length<4096U||id.value().length>16U*1024U*1024U||!equal_text(path.value(),current_stage_path_))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      if(sealed_){auto value=observe_file(handle,16U*1024U*1024U);if(!value)return Status::failure(value.error());
        if(!same_file(value.value(),replacement_)||!equivalent_bcd_store_file_identity(value.value().identity,replacement_.identity))return Status::failure(rejected(ERROR_FILE_INVALID));}}
    return guard_.revalidate_target();
  }
  WindowsWinReBcdStageRequest request_;
  IWinReRegistrationTargetGuard& guard_;
  std::array<HeldRole,3> roles_;
  WinReBcdStageRequest logical_;
  WinReBcdStagePlan plan_;
  WinReMetadataFile replacement_;
  std::wstring final_stage_path_,current_stage_path_,work_path_;
  UniqueHandle live_,private_,working_hold_,stage_;
  BcdStoreFileIdentity created_;
  bool sealed_{};
};
Result<FILE_ID_INFO> journal_object(HANDLE file) {
  FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};FILE_ID_INFO id{};
  if(!GetFileInformationByHandleEx(file,FileAttributeTagInfo,&attributes,sizeof(attributes)) ||
      !GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)) ||
      !GetFileInformationByHandleEx(file,FileIdInfo,&id,sizeof(id)))return Result<FILE_ID_INFO>::failure(os_error());
  if((attributes.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U ||
      standard.NumberOfLinks!=1U || standard.DeletePending || standard.EndOfFile.QuadPart<0 ||
      standard.EndOfFile.QuadPart>2U*kWinReMetadataRecordBytes || id.VolumeSerialNumber==0U ||
      std::all_of(std::begin(id.FileId.Identifier),std::end(id.FileId.Identifier),[](auto b){return b==0U;}))
    return Result<FILE_ID_INFO>::failure(rejected(ERROR_FILE_INVALID));
  return Result<FILE_ID_INFO>::success(id);
}
class WindowsWinReMetadataSession final : public IWindowsWinReMetadataTransaction,
    private IWinReMetadataRecordStore {
 public:
  WindowsWinReMetadataSession(std::array<HeldRole,2> roles,
      clonecore::StableDiskIdentity target,IWinReRegistrationTargetGuard& guard,
      WinReMetadataRecordBytes prepared,std::unique_ptr<WindowsWinReBcdStage> keeper={},
      std::unique_ptr<WindowsWinReRecoveryInputs> inputs={})
      :keeper_(std::move(keeper)),recovery_keeper_(std::move(inputs)),roles_(std::move(roles)),
       target_(std::move(target)),guard_(guard),prepared_(prepared){
    const auto& stage=roles_[0].names[1];
    journal_path_=roles_[0].parent_path+L"\\"+stage.substr(0U,stage.size()-4U)+L".journal";
  }
  IWinReMetadataRecordStore& record_store() noexcept override {return *this;}
  Result<WinReMetadataSnapshot> observe() override {
    auto proof=revalidate();if(!proof)return Result<WinReMetadataSnapshot>::failure(proof.error());
    WinReMetadataSnapshot snapshot{};
    for(std::size_t i=0;i<2U;++i){
      auto& role=roles_[i];
      for(auto& file:role.files){
        auto current=observe_file(file.handle.get(),i==0U?16ULL*1024ULL*1024ULL:256ULL*1024ULL);
        if(!current)return Result<WinReMetadataSnapshot>::failure(current.error());
        if(!same_file(current.value(),file.reviewed))return Result<WinReMetadataSnapshot>::failure(rejected(ERROR_FILE_INVALID));
        auto path=final_path(file.handle.get());if(!path)return Result<WinReMetadataSnapshot>::failure(path.error());
        bool matched=false;
        for(std::size_t j=0;j<3U;++j)if(equal_text(path.value(),role.parent_path+L"\\"+role.names[j])){
          if(snapshot[i][j])return Result<WinReMetadataSnapshot>::failure(rejected());
          snapshot[i][j]=current.value();matched=true;break;
        }
        if(!matched)return Result<WinReMetadataSnapshot>::failure(rejected(ERROR_FILE_INVALID));
      }
      // Confirm the namespace, including every supposedly absent position.
      // These metadata-only lookup handles cannot replace the retained holds.
      for(std::size_t j=0;j<3U;++j){
        const auto path=role.parent_path+L"\\"+role.names[j];
        UniqueHandle lookup(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES|SYNCHRONIZE,
          FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!lookup){const auto code=GetLastError();if(code==ERROR_FILE_NOT_FOUND && !snapshot[i][j])continue;
          return Result<WinReMetadataSnapshot>::failure(rejected(code));}
        auto identity=detail::metadata_file_identity(lookup.get());
        if(!identity)return Result<WinReMetadataSnapshot>::failure(identity.error());
        if(!snapshot[i][j] || !equivalent_bcd_store_file_identity(identity.value(),snapshot[i][j]->identity))
          return Result<WinReMetadataSnapshot>::failure(rejected(ERROR_FILE_INVALID));
      }
    }
    proof=revalidate();if(!proof)return Result<WinReMetadataSnapshot>::failure(proof.error());
    return Result<WinReMetadataSnapshot>::success(std::move(snapshot));
  }
  Status move_no_replace(WinReMetadataRole role_value,WinReMetadataPosition from_value,
      WinReMetadataPosition to_value,const WinReMetadataFile& expected) override {
    const auto i=static_cast<std::size_t>(role_value),from=static_cast<std::size_t>(from_value),to=static_cast<std::size_t>(to_value);
    if(i>=2U||from>=3U||to>=3U||from==to)return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto current=observe();if(!current)return Status::failure(current.error());
    if(!current.value()[i][from] || current.value()[i][to] || !same_file(*current.value()[i][from],expected))
      return Status::failure(rejected(ERROR_FILE_INVALID));
    auto& role=roles_[i];
    for(auto& file:role.files)if(same_object(file.reviewed.identity,expected.identity)){
      auto proof=revalidate();if(!proof)return proof;
      return detail::metadata_rename_no_replace(file.handle.get(),role.directories.back().get(),role.names[to]);
    }
    return Status::failure(rejected(ERROR_FILE_INVALID));
  }
  Status flush_owned() override {
    auto before=observe();if(!before)return Status::failure(before.error());
    for(auto& role:roles_){
      for(auto& file:role.files){auto proof=revalidate();if(!proof)return proof;
        if(!FlushFileBuffers(file.handle.get()))return Status::failure(os_error());}
      auto proof=revalidate();if(!proof)return proof;
      if(!FlushFileBuffers(role.volume.get()))return Status::failure(os_error());
    }
    auto after=observe();return after?clonecore::success_status():Status::failure(after.error());
  }
 private:
  bool matches_plan(const WinReMetadataPlan& plan) const {
    const auto encoded=serialize_winre_metadata_record({plan,WinReMetadataRecordState::prepared,false});
    return encoded && encoded.value()==prepared_;
  }
  Status verify_journal(HANDLE file) {
    auto id=journal_object(file);if(!id)return Status::failure(id.error());
    if(id.value().VolumeSerialNumber!=roles_[0].binding.volume_serial_number ||
        id.value().VolumeSerialNumber!=journal_id_.VolumeSerialNumber ||
        !std::equal(std::begin(id.value().FileId.Identifier),std::end(id.value().FileId.Identifier),
          std::begin(journal_id_.FileId.Identifier)))return Status::failure(rejected(ERROR_FILE_INVALID));
    auto path=final_path(file);if(!path)return Status::failure(path.error());
    return equal_text(path.value(),journal_path_)?clonecore::success_status():Status::failure(rejected(ERROR_FILE_INVALID));
  }
  Status create_prepared(const WinReMetadataPlan& plan) override {
    if(!matches_plan(plan) || journal_)return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto absent=read();if(!absent)return Status::failure(absent.error());
    if(absent.value())return Status::failure(rejected(ERROR_FILE_EXISTS));
    auto proof=revalidate();if(!proof)return proof;
    // All ancestor directories remain held without delete-sharing. CREATE_NEW
    // never opens or overwrites an existing leaf, including a reparse object.
    journal_=UniqueHandle(CreateFileW(journal_path_.c_str(),GENERIC_READ|GENERIC_WRITE,
      FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
    if(!journal_)return Status::failure(os_error());
    auto id=journal_object(journal_.get());if(!id)return Status::failure(id.error());
    journal_id_=id.value();
    auto written=write_record(prepared_,0U);if(!written)return written;
    auto verified=read();return verified?clonecore::success_status():Status::failure(verified.error());
  }
  Result<std::optional<WinReMetadataRecord>> read() override {
    using R=Result<std::optional<WinReMetadataRecord>>;
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!journal_){
      UniqueHandle existing(CreateFileW(journal_path_.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(existing)return R::failure(rejected(ERROR_FILE_EXISTS));
      const auto code=GetLastError();
      return code==ERROR_FILE_NOT_FOUND?R::success(std::nullopt):R::failure(rejected(code));
    }
    proof=verify_journal(journal_.get());if(!proof)return R::failure(proof.error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!FlushFileBuffers(journal_.get()))return R::failure(os_error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!FlushFileBuffers(roles_[0].volume.get()))return R::failure(os_error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    // Read back through a newly opened handle, never cached record state. Its
    // permissive sharing coexists with our exclusive writer; it grants no new
    // writer/delete access while that original handle remains held.
    UniqueHandle reader(CreateFileW(journal_path_.c_str(),GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!reader)return R::failure(os_error());
    proof=verify_journal(reader.get());if(!proof)return R::failure(proof.error());
    auto before=detail::metadata_file_identity(reader.get());if(!before)return R::failure(before.error());
    if(before.value().length!=kWinReMetadataRecordBytes && before.value().length!=2U*kWinReMetadataRecordBytes)
      return R::failure(rejected(ERROR_FILE_INVALID));
    std::array<std::byte,2U*kWinReMetadataRecordBytes+1U> bytes{};DWORD n{};
    if(!ReadFile(reader.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr))return R::failure(os_error());
    auto after=detail::metadata_file_identity(reader.get());if(!after)return R::failure(after.error());
    if(n!=before.value().length || !equivalent_bcd_store_file_identity(before.value(),after.value()))
      return R::failure(rejected(ERROR_FILE_INVALID));
    auto record=parse_winre_metadata_journal(std::span(bytes).first(n));if(!record)return R::failure(record.error());
    const auto state=record.value().state;
    if(!matches_plan(record.value().plan) ||
        (state!=WinReMetadataRecordState::prepared && intended_terminal_!=state) ||
        (proven_terminal_ && *proven_terminal_!=state))return R::failure(rejected(ERROR_FILE_INVALID));
    proof=verify_journal(journal_.get());if(!proof)return R::failure(proof.error());
    proof=revalidate();if(!proof)return R::failure(proof.error());
    if(state!=WinReMetadataRecordState::prepared)proven_terminal_=state;
    record.value().durability_verified=true;
    return R::success(record.take_value());
  }
  Status set_terminal(const WinReMetadataPlan& plan,WinReMetadataRecordState state) override {
    if(!matches_plan(plan) || (state!=WinReMetadataRecordState::committed && state!=WinReMetadataRecordState::rolled_back))
      return Status::failure(rejected(ERROR_INVALID_PARAMETER));
    auto current=read();if(!current)return Status::failure(current.error());
    if(!current.value())return Status::failure(rejected(ERROR_FILE_NOT_FOUND));
    if(current.value()->state!=WinReMetadataRecordState::prepared)
      return current.value()->state==state?clonecore::success_status():Status::failure(rejected(ERROR_INVALID_STATE));
    auto encoded=serialize_winre_metadata_record({plan,state,false});if(!encoded)return Status::failure(encoded.error());
    intended_terminal_=state;
    auto written=write_record(encoded.value(),kWinReMetadataRecordBytes);if(!written)return written;
    auto verified=read();return verified?clonecore::success_status():Status::failure(verified.error());
  }
  Status write_record(const WinReMetadataRecordBytes& bytes,std::uint64_t offset) {
    auto proof=revalidate();if(!proof)return proof;
    proof=verify_journal(journal_.get());if(!proof)return proof;
    LARGE_INTEGER size{};if(!GetFileSizeEx(journal_.get(),&size))return Status::failure(os_error());
    if(size.QuadPart<0 || static_cast<std::uint64_t>(size.QuadPart)!=offset)
      return Status::failure(rejected(ERROR_FILE_INVALID));
    LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
    if(!SetFilePointerEx(journal_.get(),position,nullptr,FILE_BEGIN))return Status::failure(os_error());
    proof=revalidate();if(!proof)return proof;
    DWORD written{};
    if(!WriteFile(journal_.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr))return Status::failure(os_error());
    // A short/failed append is preserved. Never truncate, skip a tail, retry
    // over unknown bytes or infer a previous state from cached visibility.
    if(written!=bytes.size())return Status::failure(rejected(ERROR_WRITE_FAULT));
    return clonecore::success_status();
  }
  Status revalidate(){
    // Preparation's fixed live/stage names are no longer valid after owned
    // publication renames. Retain and recheck its physical bindings instead;
    // observe() follows the transferred file handles at their current names.
    if(keeper_){auto physical=keeper_->physical();if(!physical)return physical;}
    if(recovery_keeper_){auto inputs=recovery_keeper_->revalidate();if(!inputs)return inputs;}
    auto target=guard_.revalidate_target();if(!target)return target;
    target=verify_target(target_);if(!target)return target;
    for(auto& role:roles_){auto volume=verify_volume(role);if(!volume)return volume;
      auto parent=verify_directory(role.directories.back().get(),role.parent_path,role.binding.volume_serial_number);
      if(!parent)return parent;}
    return guard_.revalidate_target();
  }
  // Declared first so the preparation's volume/ancestor holds outlive all
  // transferred files and the owned journal during reverse destruction.
  std::unique_ptr<WindowsWinReBcdStage> keeper_;
  std::unique_ptr<WindowsWinReRecoveryInputs> recovery_keeper_;
  std::array<HeldRole,2> roles_;
  clonecore::StableDiskIdentity target_;
  IWinReRegistrationTargetGuard& guard_;
  WinReMetadataRecordBytes prepared_;
  std::wstring journal_path_;
  UniqueHandle journal_;
  FILE_ID_INFO journal_id_{};
  std::optional<WinReMetadataRecordState> intended_terminal_;
  std::optional<WinReMetadataRecordState> proven_terminal_;
};
}  // namespace

namespace detail {
Status verify_recovery_boot_names(HANDLE root, HANDLE owned_efi) {
  constexpr std::array<const wchar_t*,4> boot_names{L"EFI",L"Boot",L"bootmgr",L"bootmgr.efi"};
  const auto occupied=[] {
    return Status::failure({clonecore::ErrorCode::invalid_data,ERROR_ALREADY_EXISTS,
        L"Recovery boot workspace",
        L"回復区画に既存の起動ファイルまたはディレクトリがあります。 / The Recovery partition already contains boot files or directories."});
  };
  auto path=final_path(root);
  if(!path)return Status::failure(path.error());
  auto prefix=path.take_value();
  if(!prefix.ends_with(L'\\'))prefix.push_back(L'\\');
  // Ask NTFS to resolve each name using this volume's own case and short-name rules.
  if(owned_efi){
    UniqueHandle named(CreateFileW((prefix+L"EFI").c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    FILE_ID_INFO original{},current{};
    if(!named || !GetFileInformationByHandleEx(owned_efi,FileIdInfo,&original,sizeof(original)) ||
        !GetFileInformationByHandleEx(named.get(),FileIdInfo,&current,sizeof(current)))return Status::failure(os_error());
    if(original.VolumeSerialNumber!=current.VolumeSerialNumber ||
        std::memcmp(original.FileId.Identifier,current.FileId.Identifier,sizeof(original.FileId.Identifier))!=0)
      return Status::failure(rejected(ERROR_FILE_INVALID));
    auto proof=verify_directory(owned_efi,prefix+L"EFI",current.VolumeSerialNumber);
    if(!proof)return proof;
  }
  for(const auto leaf:boot_names){
    if(owned_efi && std::wstring_view(leaf)==L"EFI")continue;
    if(GetFileAttributesW((prefix+leaf).c_str())!=INVALID_FILE_ATTRIBUTES)return occupied();
    const auto error=GetLastError();
    if(error!=ERROR_FILE_NOT_FOUND)return Status::failure(clonecore::make_win32_error(
        clonecore::ErrorCode::query_failed,L"Recovery boot path lookup",error));
  }
  // Also reject case variants on case-sensitive directories, including DOS aliases.
  const auto reserved=[&](std::wstring_view name){
    return std::any_of(boot_names.begin(),boot_names.end(),
        [&](const wchar_t* leaf){return equal_text(name,leaf);});
  };
  constexpr std::size_t capacity=64U*1024U;
  constexpr auto header=offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
  std::vector<std::uint64_t> storage(capacity/sizeof(std::uint64_t));
  const auto* data=reinterpret_cast<const std::byte*>(storage.data());
  auto query=FileIdBothDirectoryRestartInfo;
  for(;;){
    if(!GetFileInformationByHandleEx(root,query,storage.data(),capacity)){
      const auto error=GetLastError();
      if(error==ERROR_NO_MORE_FILES)return clonecore::success_status();
      return Status::failure(clonecore::make_win32_error(clonecore::ErrorCode::enumeration_failed,
          L"Recovery boot workspace enumeration",error));
    }
    query=FileIdBothDirectoryInfo;
    for(std::size_t offset=0;;){
      if(offset>capacity-header || offset%alignof(FILE_ID_BOTH_DIR_INFO)!=0)
        return Status::failure(rejected(ERROR_INVALID_DATA));
      const auto* entry=reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(data+offset);
      const auto available=capacity-offset;
      const auto length=entry->NextEntryOffset?entry->NextEntryOffset:available;
      const auto short_bytes=static_cast<unsigned char>(entry->ShortNameLength);
      if(length>available || length<header || entry->FileNameLength==0 ||
          entry->FileNameLength>length-header || entry->FileNameLength%sizeof(wchar_t)!=0 ||
          short_bytes>sizeof(entry->ShortName) || short_bytes%sizeof(wchar_t)!=0)
        return Status::failure(rejected(ERROR_INVALID_DATA));
      const std::wstring_view name(entry->FileName,entry->FileNameLength/sizeof(wchar_t));
      const std::wstring_view alias(entry->ShortName,short_bytes/sizeof(wchar_t));
      if((reserved(name) && !(owned_efi && name==L"EFI")) ||
          (reserved(alias) && !(owned_efi && name==L"EFI" && equal_text(alias,L"EFI"))))
        return occupied();
      if(!entry->NextEntryOffset)break;
      offset+=entry->NextEntryOffset;
    }
  }
}

Status verify_fresh_recovery_boot_root(HANDLE root) {
  return verify_recovery_boot_names(root,nullptr);
}

clonecore::Result<WinReMetadataFile>
observe_ntfs_bcd_scratch_member(HANDLE file,std::size_t index) {
  using R=clonecore::Result<WinReMetadataFile>;
  if(index>=4U)return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto before=metadata_file_identity_allow_empty(file);
  if(!before)return R::failure(before.error());
  const auto limit=index==0U?16ULL*1024ULL*1024ULL:64ULL*1024ULL*1024ULL;
  if((index==0U && before.value().length<4096U) ||
      before.value().length>limit ||
      before.value().volume_serial_number==0U)
    return R::failure(rejected(ERROR_FILE_INVALID));
  auto hash=metadata_file_sha256(file,before.value().length);
  if(!hash)return R::failure(hash.error());
  auto after=metadata_file_identity_allow_empty(file);
  if(!after)return R::failure(after.error());
  if(!equivalent_bcd_store_file_identity(before.value(),after.value()))
    return R::failure(rejected(ERROR_FILE_INVALID));
  return R::success({after.take_value(),hash.take_value()});
}
}  // namespace detail

namespace {
using RecoveryRoots = std::array<HeldRole,2>;

Status verify_recovery_layout(const clonecore::StableDiskIdentity& target,
    const EspBcdXmlTargetBinding& layout,IWinReRegistrationTargetGuard& guard) {
  auto proof=guard.revalidate_target();
  if(!proof)return proof;
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto disk=diskmodel::reidentify_read_only_physical_disk(target,*inventory);
  if(!disk)return Status::failure(disk.error());
  if(disk.value().observed.disk_number!=target.disk_number)return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  const auto current=build_esp_bcd_xml_target_binding(target,disk.value().observed,
      {layout.partitions[0].offset_bytes,layout.partitions[1].offset_bytes,layout.partitions[2].offset_bytes});
  if(!current)return Status::failure(current.error());
  if(!same_target_binding(current.value(),layout))return Status::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  return guard.revalidate_target();
}

Status hold_recovery_roots(RecoveryRoots& roots,const clonecore::StableDiskIdentity& target,
    const EspBcdXmlTargetBinding& layout,const std::wstring& windows_volume,const std::wstring& recovery_volume,
    IWinReRegistrationTargetGuard& guard,bool create_workspace) {
  if(target.is_system_disk || !valid_volume(windows_volume) || !valid_volume(recovery_volume) ||
      equal_text(windows_volume,recovery_volume) || layout.partitions[1].offset_bytes==layout.partitions[2].offset_bytes)
    return Status::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=verify_recovery_layout(target,layout,guard);
  if(!proof)return proof;
  for(std::size_t i=0;i<roots.size();++i){
    auto& role=roots[i];
    const auto& name=i==0?windows_volume:recovery_volume;
    const auto& partition=layout.partitions[i+1];
    role.binding.volume_name=name;
    role.binding.location={target.disk_number,partition.offset_bytes,partition.length_bytes,L"NTFS"};
    // Only the provisioning session flushes its held Recovery volume.
    const DWORD volume_access=GENERIC_READ | (i==1U && create_workspace?GENERIC_WRITE:0U);
    role.volume=UniqueHandle(CreateFileW(name.substr(0,name.size()-1).c_str(),volume_access,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
    if(!role.volume)return Status::failure(os_error());
    proof=verify_volume(role);
    if(!proof)return proof;
    const DWORD access=FILE_READ_ATTRIBUTES | (i==1U?FILE_LIST_DIRECTORY:0U) |
        (i==1U && create_workspace?FILE_ADD_SUBDIRECTORY:0U);
    UniqueHandle root(CreateFileW(name.c_str(),access,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!root)return Status::failure(os_error());
    NTFS_VOLUME_DATA_BUFFER ntfs{};
    DWORD bytes{};
    if(!DeviceIoControl(role.volume.get(),FSCTL_GET_NTFS_VOLUME_DATA,nullptr,0,
        &ntfs,sizeof(ntfs),&bytes,nullptr))return Status::failure(os_error());
    if(bytes<sizeof(ntfs) || ntfs.VolumeSerialNumber.QuadPart==0)return Status::failure(rejected(ERROR_INVALID_DATA));
    role.binding.volume_serial_number=static_cast<std::uint64_t>(ntfs.VolumeSerialNumber.QuadPart);
    proof=verify_directory(root.get(),name,role.binding.volume_serial_number);
    if(!proof)return proof;
    role.directories.push_back(std::move(root));
  }
  return detail::verify_fresh_recovery_boot_root(roots[1].directories.front().get());
}

Status verify_held_recovery_roots(const RecoveryRoots& roots) {
  for(const auto& role:roots){
    auto proof=verify_volume(role);if(!proof)return proof;
    proof=verify_directory(role.directories.front().get(),role.binding.volume_name,role.binding.volume_serial_number);
    if(!proof)return proof;
  }
  return clonecore::success_status();
}
}  // namespace

Status verify_windows_recovery_boot_workspace(
    const clonecore::StableDiskIdentity& target,const EspBcdXmlTargetBinding& layout,
    const std::wstring& windows_volume,const std::wstring& recovery_volume,IWinReRegistrationTargetGuard& guard) {
  RecoveryRoots roots;
  auto proof=hold_recovery_roots(roots,target,layout,windows_volume,recovery_volume,guard,false);
  if(proof)proof=verify_held_recovery_roots(roots);
  return proof?verify_recovery_layout(target,layout,guard):proof;
}


clonecore::Status validate_windows_target_recovery_bcd_scratch_request(
    const WindowsTargetRecoveryBcdScratchRequest& request) {
  const auto fail=[] {return Status::failure(rejected(ERROR_INVALID_PARAMETER));};
  const auto& disk=request.recovery.target;
  const auto& root=request.recovery.directory;
  const auto& binding=request.reviewed_target;
  const auto nonzero=[](const auto& bytes){return std::any_of(bytes.begin(),bytes.end(),
      [](std::byte value){return value!=std::byte{};});};
  if(disk.is_system_disk || disk.size_bytes==0U ||
      binding.disk_size_bytes!=disk.size_bytes ||
      !nonzero(binding.stable_identity_sha256) || !nonzero(binding.disk_guid) ||
      !valid_volume(root.volume_name) || root.volume_serial_number==0U ||
      root.location.disk_number!=disk.disk_number ||
      !equal_text(root.location.file_system,L"NTFS") ||
      !equal_text(root.relative_directory,L"EFI\\Microsoft\\Boot") ||
      root.location.starting_offset!=binding.partitions[2].offset_bytes ||
      root.location.extent_length!=binding.partitions[2].length_bytes)
    return fail();
  for(const auto& part:binding.partitions){
    if(!nonzero(part.partition_guid) || part.offset_bytes==0U ||
        part.length_bytes==0U || part.offset_bytes%512U!=0U ||
        part.length_bytes%512U!=0U || part.offset_bytes>disk.size_bytes ||
        part.length_bytes>disk.size_bytes-part.offset_bytes)
      return fail();
  }
  for(std::size_t i=0;i<binding.partitions.size();++i){
    for(std::size_t j=0;j<i;++j){
      const auto& a=binding.partitions[i];
      const auto& b=binding.partitions[j];
      if(a.partition_guid==b.partition_guid ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return fail();
    }
  }
  return clonecore::success_status();
}

clonecore::Status validate_windows_target_recovery_bcd_work_copy_request(
    const WindowsTargetRecoveryBcdWorkCopyRequest& request) {
  const auto fail=[] {return Status::failure(rejected(ERROR_INVALID_PARAMETER));};
  auto proof=validate_windows_target_recovery_bcd_scratch_request(
      request.scratch);
  if(!proof)return proof;
  const auto& source=request.scratch.recovery;
  const auto& esp=request.target;
  const auto& reviewed=request.scratch.reviewed_target.partitions[0];
  if(std::all_of(request.transaction_id.begin(),request.transaction_id.end(),
        [](std::byte value){return value==std::byte{};}) ||
      esp.target.is_system_disk ||
      esp.target.disk_number!=source.target.disk_number ||
      !valid_volume(esp.directory.volume_name) ||
      equal_text(esp.directory.volume_name,source.directory.volume_name) ||
      esp.directory.volume_serial_number==0U ||
      !equal_text(esp.directory.location.file_system,L"FAT32") ||
      !equal_text(esp.directory.relative_directory,L"EFI\\Microsoft\\Boot") ||
      esp.directory.location.disk_number!=esp.target.disk_number ||
      esp.directory.location.starting_offset!=reviewed.offset_bytes ||
      esp.directory.location.extent_length!=reviewed.length_bytes)
    return fail();
  proof=clonecore::validate_stable_identity(
      source.target,esp.target,L"Target Recovery BCD scratch/ESP");
  return proof;
}

clonecore::Status validate_windows_esp_bcd_template_seed_request(
    const WindowsEspBcdTemplateSeedRequest& request) {
  const auto fail=[] {return clonecore::Status::failure(rejected(ERROR_INVALID_PARAMETER));};
  const auto& disk=request.target.target;
  const auto& esp=request.target.directory;
  const auto& windows=request.windows_root;
  const auto& binding=request.reviewed_target;
  const auto nonzero=[](const auto& bytes){return std::any_of(bytes.begin(),bytes.end(),
      [](std::byte value){return value!=std::byte{};});};
  if(!nonzero(request.transaction_id) || disk.is_system_disk ||
      disk.size_bytes==0U || disk.size_bytes!=binding.disk_size_bytes ||
      !nonzero(binding.disk_guid) ||
      !valid_volume(esp.volume_name) || !valid_volume(windows.volume_name) ||
      equal_text(esp.volume_name,windows.volume_name) ||
      esp.volume_serial_number==0U || windows.volume_serial_number==0U ||
      esp.volume_serial_number==windows.volume_serial_number ||
      !equal_text(esp.location.file_system,L"FAT32") ||
      !equal_text(windows.location.file_system,L"NTFS") ||
      !equal_text(esp.relative_directory,L"EFI\\Microsoft\\Boot") ||
      !windows.relative_directory.empty() ||
      esp.location.disk_number!=disk.disk_number ||
      windows.location.disk_number!=disk.disk_number ||
      esp.location.starting_offset!=binding.partitions[0].offset_bytes ||
      esp.location.extent_length!=binding.partitions[0].length_bytes ||
      windows.location.starting_offset!=binding.partitions[1].offset_bytes ||
      windows.location.extent_length!=binding.partitions[1].length_bytes)
    return fail();
  for(const auto& part:binding.partitions){
    if(!nonzero(part.partition_guid) || part.offset_bytes==0U ||
        part.length_bytes==0U || part.offset_bytes%512U!=0U ||
        part.length_bytes%512U!=0U || part.offset_bytes>disk.size_bytes ||
        part.length_bytes>disk.size_bytes-part.offset_bytes)return fail();
  }
  for(std::size_t i=0;i<binding.partitions.size();++i){
    for(std::size_t j=0;j<i;++j){
      const auto& a=binding.partitions[i];
      const auto& b=binding.partitions[j];
      const bool equal_role=a.partition_guid==b.partition_guid &&
          a.offset_bytes==b.offset_bytes && a.length_bytes==b.length_bytes;
      if(i==2U && j==1U && equal_role)continue;
      if(a.partition_guid==b.partition_guid ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return fail();
    }
  }
  return clonecore::success_status();
}

static clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_fat32_bcd_members(
    const WindowsEspBcdStoreMembersRequest& request,
    IWinReRegistrationTargetGuard& guard,bool scratch,
    bool publication_handoff=false) {
  using R=Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>;
  const auto& binding=request.directory;
  const auto& range=binding.location;
  if(request.target.is_system_disk || !equal_text(range.file_system,L"FAT32") ||
      !equal_text(binding.relative_directory,L"EFI\\Microsoft\\Boot") ||
      !valid_volume(binding.volume_name) || binding.volume_serial_number==0U ||
      range.disk_number!=request.target.disk_number || range.starting_offset==0U ||
      range.extent_length==0U || range.starting_offset>request.target.size_bytes ||
      range.extent_length>request.target.size_bytes-range.starting_offset)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.target);if(!proof)return R::failure(proof.error());
  proof=verify_target_fat32_gpt_partition(request.target,binding,scratch);
  if(!proof)return R::failure(proof.error());
  auto context=std::make_unique<WindowsEspBcdStoreMembers>(request,guard,scratch);
  proof=acquire_directory(context->role_,false,false);if(!proof)return R::failure(proof.error());
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=verify_target(request.target);if(!proof)return R::failure(proof.error());
    proof=verify_volume(context->role_);if(!proof)return R::failure(proof.error());
    const auto path=context->role_.parent_path+L"\\"+std::wstring(esp_bcd_names[i]);
    context->files_[i]=UniqueHandle(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
        publication_handoff?(FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE):
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!context->files_[i]){
      const auto code=GetLastError();
      if(i!=0U && code==ERROR_FILE_NOT_FOUND)continue;
      return R::failure(clonecore::make_win32_error(clonecore::ErrorCode::io_failed,
          L"Target ESP BCD/LOG hold",code));
    }
    auto observed=observe_esp_bcd_member(context->files_[i].get(),i);
    if(!observed)return R::failure(observed.error());
    auto actual=final_path(context->files_[i].get());if(!actual)return R::failure(actual.error());
    if(observed.value().identity.volume_serial_number!=binding.volume_serial_number ||
        !equal_text(actual.value(),path))return R::failure(rejected(ERROR_FILE_INVALID));
    context->members_[i]=observed.take_value();
  }
  proof=validate_bcd_store_member_set(context->members_);if(!proof)return R::failure(proof.error());
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_esp_bcd_store_members(
    const WindowsEspBcdStoreMembersRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  return open_windows_fat32_bcd_members(request,guard,false);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_fat32_bcd_scratch_members(
    const WindowsEspBcdStoreMembersRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  return open_windows_fat32_bcd_members(request,guard,true);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_target_recovery_bcd_scratch_members(
    const WindowsTargetRecoveryBcdScratchRequest& request,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>;
  auto proof=validate_windows_target_recovery_bcd_scratch_request(request);
  if(!proof)return R::failure(proof.error());
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.recovery.target);if(!proof)return R::failure(proof.error());
  proof=verify_target_recovery_bcd_binding(request);
  if(!proof)return R::failure(proof.error());
  auto context=std::make_unique<WindowsEspBcdStoreMembers>(
      request.recovery,target_guard,false,request.reviewed_target);
  proof=acquire_directory(context->role_,false,false);
  if(!proof)return R::failure(proof.error());
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=verify_target_recovery_bcd_binding(request);
    if(!proof)return R::failure(proof.error());
    proof=verify_volume(context->role_);if(!proof)return R::failure(proof.error());
    const auto path=context->role_.parent_path+L"\\"+
        std::wstring(esp_bcd_names[i]);
    context->files_[i]=UniqueHandle(CreateFileW(path.c_str(),
        GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!context->files_[i])return R::failure(os_error());
    auto held=detail::observe_ntfs_bcd_scratch_member(
        context->files_[i].get(),i);
    if(!held)return R::failure(held.error());
    auto actual=final_path(context->files_[i].get());
    if(!actual || !equal_text(actual.value(),path) ||
        held.value().identity.volume_serial_number!=
            request.recovery.directory.volume_serial_number)
      return R::failure(rejected(ERROR_FILE_INVALID));
    UniqueHandle lookup(CreateFileW(path.c_str(),GENERIC_READ,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!lookup)return R::failure(os_error());
    auto readback=detail::observe_ntfs_bcd_scratch_member(lookup.get(),i);
    if(!readback || !same_file(held.value(),readback.value()))
      return R::failure(rejected(ERROR_CRC));
    context->members_[i]=held.take_value();
  }
  proof=validate_bcd_store_member_set(context->members_);
  if(!proof)return R::failure(proof.error());
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

class WindowsEspBcdTemplateSeed final:public IWindowsEspBcdTemplateSeed {
 public:
  WindowsEspBcdTemplateSeed(WindowsEspBcdTemplateSeedRequest request,
      IWinReRegistrationTargetGuard& guard)
      :request_(std::move(request)),guard_(guard){}
  const WindowsEspBcdTemplateSeedRequest& reviewed_request() const noexcept override {
    return request_;
  }
  const std::wstring& seed_directory() const noexcept override{return path_;}
  const BcdStoreMemberSet& prior_live_members() const noexcept override {
    return prior_->members();
  }
  Result<std::vector<std::byte>> template_snapshot() override {
    using R=Result<std::vector<std::byte>>;
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    auto bytes=bcd_bytes(template_file_.get());
    if(!bytes)return R::failure(bytes.error());
    auto digest=esp_bcd_buffer_sha256(bytes.value());
    if(!digest || digest.value()!=template_observed_.sha256)
      return R::failure(rejected(ERROR_CRC));
    proof=revalidate();if(!proof)return R::failure(proof.error());
    return bytes;
  }
  Status revalidate() override {
    auto proof=validate_windows_esp_bcd_template_seed_request(request_);
    if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    proof=verify_target(request_.target.target);if(!proof)return proof;
    proof=verify_target_esp_partition(request_.target.target,
        request_.target.directory);if(!proof)return proof;
    if(!prior_ || !template_file_ || !seed_file_)
      return Status::failure(rejected(ERROR_INVALID_HANDLE));
    proof=prior_->revalidate();if(!proof)return proof;
    const std::array<HeldRole*,3> roles{&windows_,&esp_parent_,&stage_};
    for(auto* role:roles){
      proof=verify_volume(*role);if(!proof)return proof;
      if(role->directories.size()!=role->directory_paths.size())
        return Status::failure(rejected(ERROR_INVALID_STATE));
      for(std::size_t i=0;i<role->directories.size();++i){
        proof=verify_directory(role->directories[i].get(),
            role->directory_paths[i],role->binding.volume_serial_number,
            !equal_text(role->binding.location.file_system,L"NTFS"));
        if(!proof)return proof;
      }
    }
    if(stage_.parent_path!=path_ ||
        !path_.starts_with(request_.target.directory.volume_name))
      return Status::failure(rejected(ERROR_INVALID_NAME));
    auto source=observe_file(template_file_.get(),16ULL*1024ULL*1024ULL);
    if(!source || !same_file(source.value(),template_observed_))
      return Status::failure(source?rejected(ERROR_CRC):source.error());
    auto name=final_path(template_file_.get());
    if(!name || !equal_text(name.value(),template_path_))
      return Status::failure(name?rejected(ERROR_DEVICE_NOT_CONNECTED):name.error());
    auto copied=observe_esp_bcd_member(seed_file_.get(),0U);
    if(!copied || !same_file(copied.value(),seed_observed_) ||
        copied.value().sha256!=template_observed_.sha256 ||
        copied.value().identity.length!=template_observed_.identity.length)
      return Status::failure(copied?rejected(ERROR_CRC):copied.error());
    name=final_path(seed_file_.get());
    if(!name || !equal_text(name.value(),path_+L"\\BCD"))
      return Status::failure(name?rejected(ERROR_DEVICE_NOT_CONNECTED):name.error());
    UniqueHandle lookup(CreateFileW((path_+L"\\BCD").c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!lookup)return Status::failure(os_error());
    auto named=observe_esp_bcd_member(lookup.get(),0U);
    if(!named || !same_file(named.value(),seed_observed_))
      return Status::failure(named?rejected(ERROR_CRC):named.error());
    proof=prior_->revalidate();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  WindowsEspBcdTemplateSeedRequest request_;
  IWinReRegistrationTargetGuard& guard_;
  std::unique_ptr<IWindowsEspBcdStoreMembers> prior_;
  HeldRole windows_;
  HeldRole esp_parent_;
  HeldRole stage_;
  UniqueHandle template_file_;
  UniqueHandle seed_file_;
  WinReMetadataFile template_observed_{};
  WinReMetadataFile seed_observed_{};
  std::wstring template_path_;
  std::wstring path_;
};

clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateSeed>>
prepare_windows_esp_bcd_template_seed(
    const WindowsEspBcdTemplateSeedRequest& request,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdTemplateSeed>>;
  auto proof=validate_windows_esp_bcd_template_seed_request(request);
  if(!proof)return R::failure(proof.error());
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.target.target);if(!proof)return R::failure(proof.error());
  proof=verify_target_esp_partition(request.target.target,request.target.directory);
  if(!proof)return R::failure(proof.error());
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto disk=diskmodel::reidentify_read_only_physical_disk(request.target.target,*inventory);
  if(!disk)return R::failure(disk.error());
  const std::array<std::uint64_t,3> offsets{
      request.reviewed_target.partitions[0].offset_bytes,
      request.reviewed_target.partitions[1].offset_bytes,
      request.reviewed_target.partitions[2].offset_bytes};
  auto derived=build_esp_bcd_xml_target_binding(
      request.target.target,disk.value().observed,offsets);
  if(!derived)return R::failure(derived.error());
  if(!same_target_binding(derived.value(),request.reviewed_target))
    return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  // The retained live set remains verified, while the later owned five-role
  // transaction may open its exclusive rename session in this same process.
  auto prior=open_windows_fat32_bcd_members(
      request.target,target_guard,false,true);
  if(!prior)return R::failure(prior.error());
  auto context=std::make_unique<WindowsEspBcdTemplateSeed>(request,target_guard);
  context->prior_=prior.take_value();
  context->windows_.binding=request.windows_root;
  context->windows_.binding.relative_directory=L"Windows\\System32\\Config";
  proof=acquire_directory(context->windows_,false,false);
  if(!proof)return R::failure(proof.error());
  context->template_path_=context->windows_.parent_path+L"\\BCD-Template";
  context->template_file_=UniqueHandle(CreateFileW(context->template_path_.c_str(),
      GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
  if(!context->template_file_)return R::failure(os_error());
  auto source=observe_file(context->template_file_.get(),16ULL*1024ULL*1024ULL);
  if(!source || source.value().identity.length<4096U ||
      source.value().identity.volume_serial_number!=
          request.windows_root.volume_serial_number)
    return R::failure(source?rejected(ERROR_FILE_INVALID):source.error());
  context->template_observed_=source.take_value();
  auto name=final_path(context->template_file_.get());
  if(!name || !equal_text(name.value(),context->template_path_))
    return R::failure(name?rejected(ERROR_DEVICE_NOT_CONNECTED):name.error());
  auto bytes=bcd_bytes(context->template_file_.get());
  if(!bytes)return R::failure(bytes.error());
  auto digest=esp_bcd_buffer_sha256(bytes.value());
  if(!digest || digest.value()!=context->template_observed_.sha256)
    return R::failure(digest?rejected(ERROR_CRC):digest.error());
  context->esp_parent_.binding=request.target.directory;
  proof=acquire_directory(context->esp_parent_,false,true,true);
  if(!proof)return R::failure(proof.error());
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:request.transaction_id){const auto n=std::to_integer<unsigned>(value);
    suffix+=hex[n>>4U];suffix+=hex[n&15U];}
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.template";
  context->path_=context->esp_parent_.parent_path+L"\\"+leaf;
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=context->prior_->revalidate();if(!proof)return R::failure(proof.error());
  if(!CreateDirectoryW(context->path_.c_str(),nullptr))return R::failure(os_error());
  context->stage_.binding=request.target.directory;
  context->stage_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->stage_,false,true);
  if(!proof)return R::failure(proof.error());
  const auto output=context->path_+L"\\BCD";
  UniqueHandle writer(CreateFileW(output.c_str(),GENERIC_READ|GENERIC_WRITE,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,CREATE_NEW,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!writer)return R::failure(os_error());
  DWORD written{};
  if(!WriteFile(writer.get(),bytes.value().data(),
      static_cast<DWORD>(bytes.value().size()),&written,nullptr) ||
      written!=bytes.value().size() || !FlushFileBuffers(writer.get()))
    return R::failure(os_error());
  auto copied=observe_esp_bcd_member(writer.get(),0U);
  if(!copied || copied.value().identity.length!=
          context->template_observed_.identity.length ||
      copied.value().sha256!=context->template_observed_.sha256)
    return R::failure(copied?rejected(ERROR_CRC):copied.error());
  context->seed_observed_=copied.take_value();
  writer.reset();
  context->seed_file_=UniqueHandle(CreateFileW(output.c_str(),
      GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->seed_file_)return R::failure(os_error());
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

class WindowsEspBcdTemplateBoundStore final:
    public IWindowsEspBcdTemplateBoundStore,
    public IWindowsEspBcdEditedStore {
 public:
  WindowsEspBcdTemplateBoundStore(
      std::unique_ptr<WindowsEspBcdTemplateSeed> source,
      UefiPrivateTemplateRequest request,UefiPrivateTemplatePlan plan,
      IWinReRegistrationTargetGuard& guard)
      :source_(std::move(source)),request_(std::move(request)),
       plan_(std::move(plan)),guard_(guard){}
  const std::wstring& edit_directory() const noexcept override{return path_;}
  const BcdStoreMemberSet& members() const noexcept override{return members_;}
  const UefiPrivateTemplatePlan& plan() const noexcept override{return plan_;}
  const WinReBcdStagePlan& winre_plan() const noexcept override{return winre_plan_;}
  const WindowsEspBcdTargetRoles& target_roles() const noexcept override{return roles_;}
  Result<std::vector<std::byte>> bcd_snapshot() override {
    if(!sealed_)return Result<std::vector<std::byte>>::failure(
        rejected(ERROR_INVALID_STATE));
    return stage_bytes();
  }
  Result<std::vector<std::byte>> stage_bytes(){
    using R=Result<std::vector<std::byte>>;
    auto proof=revalidate();if(!proof)return R::failure(proof.error());
    if(!files_[0] || !members_[0])return R::failure(rejected(ERROR_FILE_INVALID));
    const auto path=path_+L"\\BCD";
    UniqueHandle lookup(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!lookup)return R::failure(os_error());
    auto bytes=esp_bcd_bytes(lookup.get());
    if(!bytes)return R::failure(bytes.error());
    auto digest=esp_bcd_buffer_sha256(bytes.value());
    if(!digest || bytes.value().size()!=members_[0]->identity.length ||
        digest.value()!=members_[0]->sha256)
      return R::failure(rejected(ERROR_CRC));
    proof=revalidate();if(!proof)return R::failure(proof.error());
    return bytes;
  }
  Status revalidate() override{return observe(false);}
  Status refresh_after_child(){return observe(true);}
  Status observe(bool accept_child_change){
    if(!source_)return Status::failure(rejected(ERROR_INVALID_HANDLE));
    auto proof=source_->revalidate();if(!proof)return proof;
    proof=guard_.revalidate_target();if(!proof)return proof;
    const auto& owner=source_->request_;
    proof=verify_target(owner.target.target);if(!proof)return proof;
    proof=verify_target_esp_partition(owner.target.target,
        owner.target.directory);if(!proof)return proof;
    proof=verify_volume(role_);if(!proof)return proof;
    if(role_.parent_path!=path_ ||
        role_.directories.size()!=role_.directory_paths.size())
      return Status::failure(rejected(ERROR_INVALID_NAME));
    for(std::size_t i=0;i<role_.directories.size();++i){
      proof=verify_directory(role_.directories[i].get(),
          role_.directory_paths[i],role_.binding.volume_serial_number,true);
      if(!proof)return proof;
    }
    if(roles_bound_){
      proof=verify_volume(recovery_);if(!proof)return proof;
      if(recovery_.directories.size()!=recovery_.directory_paths.size())
        return Status::failure(rejected(ERROR_INVALID_NAME));
      for(std::size_t i=0;i<recovery_.directories.size();++i){
        proof=verify_directory(recovery_.directories[i].get(),
            recovery_.directory_paths[i],
            recovery_.binding.volume_serial_number,false);
        if(!proof)return proof;
      }
    }
    const auto pattern=path_+L"\\*";
    WIN32_FIND_DATAW entry{};
    HANDLE finder=FindFirstFileW(pattern.c_str(),&entry);
    if(finder==INVALID_HANDLE_VALUE)return Status::failure(os_error());
    std::array<bool,4> present{};
    do {
      if(equal_text(entry.cFileName,L".")||equal_text(entry.cFileName,L".."))continue;
      std::optional<std::size_t> index;
      for(std::size_t i=0;i<esp_bcd_names.size();++i)
        if(equal_text(entry.cFileName,esp_bcd_names[i])){
          if(index){FindClose(finder);return Status::failure(rejected(ERROR_DUP_NAME));}
          index=i;
        }
      if(!index || present[*index] ||
          (entry.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|
              FILE_ATTRIBUTE_REPARSE_POINT))!=0U){
        FindClose(finder);return Status::failure(rejected(ERROR_FILE_INVALID));
      }
      present[*index]=true;
    }while(FindNextFileW(finder,&entry));
    const DWORD enumeration_error=GetLastError();FindClose(finder);
    if(enumeration_error!=ERROR_NO_MORE_FILES || !present[0])
      return Status::failure(rejected(ERROR_FILE_INVALID));
    BcdStoreMemberSet next=members_;
    for(std::size_t i=0;i<esp_bcd_names.size();++i){
      if(!present[i]){
        if(files_[i] || members_[i])
          return Status::failure(rejected(ERROR_FILE_NOT_FOUND));
        continue;
      }
      const auto expected=path_+L"\\"+std::wstring(esp_bcd_names[i]);
      if(!files_[i]){
        if(!accept_child_change && i!=0U)
          return Status::failure(rejected(ERROR_FILE_INVALID));
        files_[i]=UniqueHandle(CreateFileW(expected.c_str(),
            FILE_READ_ATTRIBUTES|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!files_[i])return Status::failure(os_error());
        auto initial=fat32_file_identity(files_[i].get());
        if(!initial)return Status::failure(initial.error());
        initial_[i]=initial.take_value();
      }
      auto held=fat32_file_identity(files_[i].get());
      if(!held || !same_object(held.value(),initial_[i]))
        return Status::failure(rejected(ERROR_FILE_INVALID));
      auto actual=final_path(files_[i].get());
      if(!actual || !equal_text(actual.value(),expected))
        return Status::failure(actual?rejected(ERROR_DEVICE_NOT_CONNECTED):
            actual.error());
      UniqueHandle lookup(CreateFileW(expected.c_str(),GENERIC_READ|SYNCHRONIZE,
          FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!lookup)return Status::failure(os_error());
      auto observed=observe_esp_bcd_member(lookup.get(),i);
      if(!observed || !same_object(observed.value().identity,initial_[i]))
        return Status::failure(observed?rejected(ERROR_FILE_INVALID):
            observed.error());
      if(members_[i] && !accept_child_change &&
          !same_file(observed.value(),*members_[i]))
        return Status::failure(rejected(ERROR_CRC));
      next[i]=observed.take_value();
    }
    proof=validate_bcd_store_member_set(next);if(!proof)return proof;
    if(accept_child_change)members_=std::move(next);
    proof=source_->revalidate();if(!proof)return proof;
    return guard_.revalidate_target();
  }
  std::unique_ptr<WindowsEspBcdTemplateSeed> source_;
  UefiPrivateTemplateRequest request_;
  UefiPrivateTemplatePlan plan_;
  WinReBcdStagePlan winre_plan_{};
  WindowsEspBcdTargetRoles roles_{};
  IWinReRegistrationTargetGuard& guard_;
  HeldRole role_;
  HeldRole recovery_;
  std::wstring path_;
  std::array<UniqueHandle,4> files_;
  std::array<BcdStoreFileIdentity,4> initial_{};
  BcdStoreMemberSet members_{};
  bool sealed_{};
  bool roles_bound_{};
  bool winre_sealed_{};
};

clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateBoundStore>>
prepare_windows_esp_bcd_template_bound_store(
    std::unique_ptr<IWindowsEspBcdTemplateSeed> seed,
    const UefiPrivateTemplateRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& runner){
  using R=Result<std::unique_ptr<IWindowsEspBcdTemplateBoundStore>>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"Target-only BCD-Template edit/"+std::wstring(phase)+
        L": "+error.operation;
    return R::failure(std::move(error));
  };
  auto* native=dynamic_cast<WindowsEspBcdTemplateSeed*>(seed.get());
  if(!native || &native->guard_!=&target_guard)
    return fail(rejected(ERROR_INVALID_PARAMETER),L"native owner");
  const auto& owner=native->request_;
  if(request.target_esp.disk_guid!=owner.reviewed_target.disk_guid ||
      request.target_windows.disk_guid!=owner.reviewed_target.disk_guid ||
      request.target_esp.partition_guid!=
          owner.reviewed_target.partitions[0].partition_guid ||
      request.target_windows.partition_guid!=
          owner.reviewed_target.partitions[1].partition_guid)
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"target roles");
  auto proof=seed->revalidate();if(!proof)return fail(proof.error(),L"seed");
  auto windows_name=native_volume_name(owner.windows_root);
  auto esp_name=native_volume_name(owner.target.directory);
  if(!windows_name || !esp_name ||
      !equal_text(windows_name.value(),request.target_windows_native_volume)||
      !equal_text(esp_name.value(),request.target_esp_native_volume)||
      equal_text(windows_name.value(),esp_name.value()))
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"native volumes");
  auto template_bytes=seed->template_snapshot();
  if(!template_bytes)return fail(template_bytes.error(),L"template snapshot");
  auto plan=build_uefi_private_template_plan(template_bytes.value(),request);
  if(!plan)return fail(plan.error(),L"private plan");
  std::vector<wchar_t> system(32768U);
  const UINT count=GetSystemDirectoryW(system.data(),
      static_cast<UINT>(system.size()));
  if(count==0U || count>=system.size())return fail(os_error(),L"System32");
  const std::wstring system_directory(system.data(),count);
  const auto executable=system_directory+L"\\bcdedit.exe";
  UniqueHandle executable_hold(CreateFileW(executable.c_str(),GENERIC_READ,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr));
  if(!executable_hold)return fail(os_error(),L"executable hold");
  FILE_ATTRIBUTE_TAG_INFO kind{};
  if(!GetFileInformationByHandleEx(executable_hold.get(),FileAttributeTagInfo,
      &kind,sizeof(kind)) ||
      (kind.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U)
    return fail(rejected(ERROR_FILE_INVALID),L"executable kind");
  proof=trust.verify_microsoft_signed(executable);
  if(!proof)return fail(proof.error(),L"signature");
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:owner.transaction_id){
    const auto k=std::to_integer<unsigned>(value);
    suffix+=hex[k>>4U];suffix+=hex[k&15U];
  }
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.bound";
  HeldRole parent;parent.binding=owner.target.directory;
  proof=acquire_directory(parent,false,true,true);
  if(!proof)return fail(proof.error(),L"parent hold");
  const auto path=parent.parent_path+L"\\"+leaf;
  proof=seed->revalidate();if(!proof)return fail(proof.error(),L"create guard");
  if(!CreateDirectoryW(path.c_str(),nullptr))
    return fail(os_error(),L"fresh bound directory");
  auto context=std::make_unique<WindowsEspBcdTemplateBoundStore>(
      std::unique_ptr<WindowsEspBcdTemplateSeed>(
          static_cast<WindowsEspBcdTemplateSeed*>(seed.release())),
      request,plan.take_value(),target_guard);
  context->role_.binding=owner.target.directory;
  context->role_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->role_,false,true);
  if(!proof)return fail(proof.error(),L"bound directory hold");
  context->path_=context->role_.parent_path;
  if(!equal_text(context->path_,path))
    return fail(rejected(ERROR_INVALID_NAME),L"bound path");
  const auto copied_path=path+L"\\BCD";
  if(!CopyFileW((context->source_->path_+L"\\BCD").c_str(),
      copied_path.c_str(),TRUE))return fail(os_error(),L"seed copy");
  UniqueHandle writer(CreateFileW(copied_path.c_str(),GENERIC_READ|GENERIC_WRITE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!writer)return fail(os_error(),L"copy writer");
  if(!FlushFileBuffers(writer.get()))return fail(os_error(),L"copy flush");
  auto initial=observe_esp_bcd_member(writer.get(),0U);
  if(!initial || initial.value().identity.length!=template_bytes.value().size() ||
      initial.value().sha256!=context->source_->seed_observed_.sha256)
    return fail(initial?rejected(ERROR_CRC):initial.error(),L"copy comparison");
  writer.reset();
  context->files_[0]=UniqueHandle(CreateFileW(copied_path.c_str(),
      FILE_READ_ATTRIBUTES|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->files_[0])return fail(os_error(),L"BCD identity hold");
  context->initial_[0]=initial.value().identity;
  context->members_[0]=initial.take_value();
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"initial bound");
  for(const auto& tail:context->plan_.command_tails){
    proof=context->revalidate();if(!proof)return fail(proof.error(),L"before child");
    std::vector<std::wstring> args{L"/store",copied_path};
    args.insert(args.end(),tail.begin(),tail.end());
    auto child=runner.run(executable,args,system_directory);
    proof=context->refresh_after_child();
    if(!proof)return fail(proof.error(),L"after child");
    if(!child)return fail(child.error(),L"BCDEdit child");
    if(child.value().exit_code!=0U)
      return fail(rejected(child.value().exit_code),L"BCDEdit exit");
  }
  auto bound=context->stage_bytes();
  if(!bound)return fail(bound.error(),L"bound bytes");
  proof=validate_uefi_private_template_bound_stage(template_bytes.value(),
      bound.value(),request,context->plan_,owner.reviewed_target);
  if(!proof)return fail(proof.error(),L"bound graph");
  if(std::any_of(context->members_.begin(),context->members_.end(),
      [](const auto& member){return !member;}))
    return fail(rejected(ERROR_FILE_NOT_FOUND),L"four BCD/LOG roles");
  for(std::size_t i=0;i<context->files_.size();++i){
    const auto file=path+L"\\"+std::wstring(esp_bcd_names[i]);
    UniqueHandle seal(CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!seal)return fail(os_error(),L"seal role");
    auto held=fat32_file_identity(seal.get());
    if(!held || !same_object(held.value(),context->initial_[i]) ||
        !FlushFileBuffers(seal.get()))
      return fail(rejected(ERROR_FILE_INVALID),L"seal role identity");
  }
  if(!FlushFileBuffers(context->role_.volume.get()))
    return fail(os_error(),L"seal ESP volume");
  proof=context->refresh_after_child();
  if(!proof)return fail(proof.error(),L"sealed readback");
  bound=context->stage_bytes();
  if(!bound)return fail(bound.error(),L"sealed bytes");
  proof=validate_uefi_private_template_bound_stage(template_bytes.value(),
      bound.value(),request,context->plan_,owner.reviewed_target);
  if(!proof)return fail(proof.error(),L"sealed graph");
  context->sealed_=true;
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"return seal");
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateBoundStore>>
prepare_windows_esp_bcd_template_bound_store(
    std::unique_ptr<IWindowsEspBcdTemplateSeed> seed,
    const UefiPrivateTemplateRequest& request,
    IWinReRegistrationTargetGuard& target_guard){
  auto trust=make_windows_authenticode_verifier();
  auto runner=make_windows_servicing_process_runner();
  return prepare_windows_esp_bcd_template_bound_store(
      std::move(seed),request,target_guard,*trust,*runner);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_template_winre_store(
    std::unique_ptr<IWindowsEspBcdTemplateBoundStore> bound,
    const WindowsEspBcdTemplateWinReRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& runner){
  using R=Result<std::unique_ptr<IWindowsEspBcdEditedStore>>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"Target-only private WinRE edit/"+std::wstring(phase)+
        L": "+error.operation;
    return R::failure(std::move(error));
  };
  auto* native=dynamic_cast<WindowsEspBcdTemplateBoundStore*>(bound.get());
  if(!native || &native->guard_!=&target_guard || !native->sealed_ ||
      native->winre_sealed_)
    return fail(rejected(ERROR_INVALID_PARAMETER),L"native bound owner");
  const auto& seed=native->source_->request_;
  const auto& recovery=request.recovery_root;
  if(!valid_volume(recovery.volume_name) ||
      !equal_text(recovery.location.file_system,L"NTFS") ||
      !recovery.relative_directory.empty() ||
      recovery.volume_serial_number==0U ||
      recovery.location.disk_number!=seed.target.target.disk_number ||
      recovery.location.starting_offset!=
          seed.reviewed_target.partitions[2].offset_bytes ||
      recovery.location.extent_length!=
          seed.reviewed_target.partitions[2].length_bytes ||
      equal_text(recovery.volume_name,seed.windows_root.volume_name) ||
      equal_text(recovery.volume_name,seed.target.directory.volume_name))
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"recovery role");
  auto proof=bound->revalidate();if(!proof)return fail(proof.error(),L"bound store");
  native->recovery_.binding=recovery;
  proof=acquire_directory(native->recovery_,true,false);
  if(!proof)return fail(proof.error(),L"recovery volume hold");
  auto recovery_native=native_volume_name(recovery);
  if(!recovery_native)return fail(recovery_native.error(),L"recovery native volume");
  if(equal_text(recovery_native.value(),native->request_.target_windows_native_volume)||
      equal_text(recovery_native.value(),native->request_.target_esp_native_volume))
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"recovery native alias");
  native->roles_.target=seed.reviewed_target;
  native->roles_.native_volumes={native->request_.target_esp_native_volume,
      native->request_.target_windows_native_volume,recovery_native.take_value()};
  native->roles_bound_=true;
  proof=bound->revalidate();if(!proof)return fail(proof.error(),L"three role hold");
  auto preimage=bound->bcd_snapshot();
  if(!preimage)return fail(preimage.error(),L"bound BCD");
  WinReBcdStageRequest logical;
  logical.windows_partition=native->request_.target_windows;
  logical.recovery_partition=BcdGptPartitionReference{
      seed.reviewed_target.disk_guid,
      seed.reviewed_target.partitions[2].partition_guid};
  logical.system_partition=native->request_.target_esp;
  logical.firmware=BcdBootFirmware::uefi;
  logical.recovery_directory=request.recovery_directory;
  logical.new_recovery_guid=request.new_recovery_guid;
  logical.new_options_guid=request.new_options_guid;
  logical.windows_native_volume=native->roles_.native_volumes[1];
  logical.recovery_native_volume=native->roles_.native_volumes[2];
  logical.system_native_volume=native->roles_.native_volumes[0];
  auto planned=build_winre_bcd_stage_plan(preimage.value(),logical);
  if(!planned || !equal_text(planned.value().binding.windows_loader_guid,
      native->plan_.windows_loader_guid))
    return fail(planned?rejected(ERROR_INVALID_DATA):planned.error(),L"WinRE plan");
  native->winre_plan_=planned.take_value();
  std::vector<wchar_t> system(32768U);
  const UINT count=GetSystemDirectoryW(system.data(),
      static_cast<UINT>(system.size()));
  if(count==0U || count>=system.size())return fail(os_error(),L"System32");
  const std::wstring system_directory(system.data(),count);
  const auto executable=system_directory+L"\\bcdedit.exe";
  UniqueHandle executable_hold(CreateFileW(executable.c_str(),GENERIC_READ,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr));
  if(!executable_hold)return fail(os_error(),L"executable hold");
  FILE_ATTRIBUTE_TAG_INFO kind{};
  if(!GetFileInformationByHandleEx(executable_hold.get(),FileAttributeTagInfo,
      &kind,sizeof(kind)) ||
      (kind.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U)
    return fail(rejected(ERROR_FILE_INVALID),L"executable kind");
  proof=trust.verify_microsoft_signed(executable);
  if(!proof)return fail(proof.error(),L"signature");
  const auto path=native->path_+L"\\BCD";
  for(const auto& tail:native->winre_plan_.command_tails){
    proof=bound->revalidate();if(!proof)return fail(proof.error(),L"before child");
    std::vector<std::wstring> args{L"/store",path};
    args.insert(args.end(),tail.begin(),tail.end());
    auto child=runner.run(executable,args,system_directory);
    proof=native->refresh_after_child();
    if(!proof)return fail(proof.error(),L"after child");
    if(!child)return fail(child.error(),L"BCDEdit child");
    if(child.value().exit_code!=0U)
      return fail(rejected(child.value().exit_code),L"BCDEdit exit");
  }
  auto final_bytes=native->stage_bytes();
  if(!final_bytes)return fail(final_bytes.error(),L"final BCD");
  proof=validate_prepared_uefi_bcd_target_binding(
      final_bytes.value(),native->winre_plan_,native->roles_.target);
  if(!proof)return fail(proof.error(),L"final target graph");
  for(std::size_t i=0;i<native->files_.size();++i){
    if(!native->files_[i] || !native->members_[i])
      return fail(rejected(ERROR_FILE_NOT_FOUND),L"four BCD/LOG roles");
    const auto file=native->path_+L"\\"+std::wstring(esp_bcd_names[i]);
    UniqueHandle seal(CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!seal)return fail(os_error(),L"seal role");
    auto held=fat32_file_identity(seal.get());
    if(!held || !same_object(held.value(),native->initial_[i]) ||
        !FlushFileBuffers(seal.get()))
      return fail(rejected(ERROR_FILE_INVALID),L"seal role identity");
  }
  if(!FlushFileBuffers(native->role_.volume.get()))
    return fail(os_error(),L"seal ESP volume");
  proof=native->refresh_after_child();if(!proof)return fail(proof.error(),L"seal readback");
  final_bytes=native->stage_bytes();
  if(!final_bytes)return fail(final_bytes.error(),L"sealed BCD");
  proof=validate_prepared_uefi_bcd_target_binding(
      final_bytes.value(),native->winre_plan_,native->roles_.target);
  if(!proof)return fail(proof.error(),L"sealed target graph");
  native->winre_sealed_=true;
  proof=bound->revalidate();if(!proof)return fail(proof.error(),L"return seal");
  return R::success(std::unique_ptr<IWindowsEspBcdEditedStore>(
      static_cast<WindowsEspBcdTemplateBoundStore*>(bound.release())));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_template_winre_store(
    std::unique_ptr<IWindowsEspBcdTemplateBoundStore> bound,
    const WindowsEspBcdTemplateWinReRequest& request,
    IWinReRegistrationTargetGuard& target_guard){
  auto trust=make_windows_authenticode_verifier();
  auto runner=make_windows_servicing_process_runner();
  return prepare_windows_esp_bcd_template_winre_store(
      std::move(bound),request,target_guard,*trust,*runner);
}

static clonecore::Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>
prepare_windows_esp_bcd_work_copy_held(
    const WindowsEspBcdWorkCopyRequest& request,
    IWinReRegistrationTargetGuard& scratch_guard,
    IWinReRegistrationTargetGuard& target_guard,
    std::unique_ptr<IWindowsEspBcdStoreMembers> source,
    std::unique_ptr<IWindowsEspBcdStoreMembers> prior,
    std::optional<EspBcdXmlTargetBinding> target_recovery) {
  using R=Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>;
  auto* held_source=dynamic_cast<WindowsEspBcdStoreMembers*>(source.get());
  if(!held_source)return R::failure(rejected(ERROR_INVALID_STATE));
  for(std::size_t i=0;i<esp_bcd_names.size();++i)
    if(!held_source->files_[i] || !held_source->members_[i])
      return R::failure(rejected(ERROR_FILE_NOT_FOUND));

  auto context=std::make_unique<WindowsEspBcdWorkCopy>(
      request,scratch_guard,target_guard,std::move(target_recovery));
  context->source_=std::move(source);
  context->prior_=std::move(prior);
  auto proof=context->source_->revalidate();if(!proof)return R::failure(proof.error());
  proof=context->prior_->revalidate();if(!proof)return R::failure(proof.error());
  HeldRole parent;parent.binding=request.target.directory;
  proof=acquire_directory(parent,false,true,true);if(!proof)return R::failure(proof.error());
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:request.transaction_id){const auto n=std::to_integer<unsigned>(value);
    suffix+=hex[n>>4U];suffix+=hex[n&15U];}
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.work";
  const std::wstring path=parent.parent_path+L"\\"+leaf;
  proof=context->source_->revalidate();if(!proof)return R::failure(proof.error());
  proof=context->prior_->revalidate();if(!proof)return R::failure(proof.error());
  if(!CreateDirectoryW(path.c_str(),nullptr))return R::failure(os_error());
  context->role_.binding=request.target.directory;
  context->role_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->role_,false,true);if(!proof)return R::failure(proof.error());
  context->work_path_=context->role_.parent_path;
  std::vector<std::byte> buffer(64U*1024U);
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=context->source_->revalidate();if(!proof)return R::failure(proof.error());
    proof=context->prior_->revalidate();if(!proof)return R::failure(proof.error());
    proof=verify_volume(context->role_);if(!proof)return R::failure(proof.error());
    const auto work_file=path+L"\\"+std::wstring(esp_bcd_names[i]);
    context->files_[i]=UniqueHandle(CreateFileW(work_file.c_str(),
        GENERIC_READ|GENERIC_WRITE|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!context->files_[i])return R::failure(os_error());
    LARGE_INTEGER zero{};
    if(!SetFilePointerEx(held_source->files_[i].get(),zero,nullptr,FILE_BEGIN))
      return R::failure(os_error());
    std::uint64_t remaining=held_source->members_[i]->identity.length;
    while(remaining>0U){
      const auto wanted=static_cast<DWORD>(std::min<std::uint64_t>(remaining,buffer.size()));
      DWORD got{};
      if(!ReadFile(held_source->files_[i].get(),buffer.data(),wanted,&got,nullptr) ||
          got==0U || got>wanted)return R::failure(os_error());
      DWORD written{};
      while(written<got){
        DWORD step{};
        if(!WriteFile(context->files_[i].get(),buffer.data()+written,got-written,
            &step,nullptr) || step==0U)return R::failure(os_error());
        written+=step;
      }
      remaining-=got;
    }
    if(!FlushFileBuffers(context->files_[i].get()))return R::failure(os_error());
    auto copied=observe_esp_bcd_member(context->files_[i].get(),i);
    if(!copied)return R::failure(copied.error());
    if(copied.value().identity.length!=held_source->members_[i]->identity.length ||
        copied.value().sha256!=held_source->members_[i]->sha256 ||
        same_object(copied.value().identity,held_source->members_[i]->identity))
      return R::failure(rejected(ERROR_CRC));
    UniqueHandle lookup(CreateFileW(work_file.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!lookup)return R::failure(os_error());
    auto readback=observe_esp_bcd_member(lookup.get(),i);
    if(!readback)return R::failure(readback.error());
    auto lookup_path=final_path(lookup.get());if(!lookup_path)return R::failure(lookup_path.error());
    if(!same_file(copied.value(),readback.value()) ||
        !equal_text(lookup_path.value(),work_file))
      return R::failure(rejected(ERROR_CRC));
    context->members_[i]=copied.take_value();
  }
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>
prepare_windows_esp_bcd_work_copy(
    const WindowsEspBcdWorkCopyRequest& request,
    IWinReRegistrationTargetGuard& scratch_guard,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>;
  if(&scratch_guard==&target_guard ||
      request.scratch.target.disk_number==request.target.target.disk_number ||
      equal_text(request.scratch.directory.volume_name,
          request.target.directory.volume_name) ||
      std::all_of(request.transaction_id.begin(),request.transaction_id.end(),
          [](std::byte value){return value==std::byte{};}))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto source=open_windows_fat32_bcd_scratch_members(
      request.scratch,scratch_guard);
  if(!source)return R::failure(source.error());
  auto prior=open_windows_fat32_bcd_members(
      request.target,target_guard,false,true);
  if(!prior)return R::failure(prior.error());
  return prepare_windows_esp_bcd_work_copy_held(
      request,scratch_guard,target_guard,source.take_value(),
      prior.take_value(),std::nullopt);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>
prepare_windows_target_recovery_bcd_work_copy(
    const WindowsTargetRecoveryBcdWorkCopyRequest& request,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>;
  auto proof=validate_windows_target_recovery_bcd_work_copy_request(request);
  if(!proof)return R::failure(proof.error());
  auto source=open_windows_target_recovery_bcd_scratch_members(
      request.scratch,target_guard);
  if(!source)return R::failure(source.error());
  auto prior=open_windows_fat32_bcd_members(
      request.target,target_guard,false,true);
  if(!prior)return R::failure(prior.error());
  const WindowsEspBcdWorkCopyRequest common{
      request.transaction_id,request.scratch.recovery,request.target};
  return prepare_windows_esp_bcd_work_copy_held(
      common,target_guard,target_guard,source.take_value(),
      prior.take_value(),request.scratch.reviewed_target);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdPrivateEdit>>
begin_windows_esp_bcd_private_edit(
    std::unique_ptr<IWindowsEspBcdWorkCopy> work_copy,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdPrivateEdit>>;
  auto* native=dynamic_cast<WindowsEspBcdWorkCopy*>(work_copy.get());
  if(!native || !native->owned_by_target_guard(target_guard))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=work_copy->revalidate();if(!proof)return R::failure(proof.error());
  const auto& request=work_copy->reviewed_request();
  if(std::any_of(work_copy->copied_members().begin(),
      work_copy->copied_members().end(),
      [](const auto& role){return !role;}))
    return R::failure(rejected(ERROR_FILE_NOT_FOUND));
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.target.target);if(!proof)return R::failure(proof.error());
  proof=verify_target_esp_partition(request.target.target,
      request.target.directory);if(!proof)return R::failure(proof.error());
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:request.transaction_id){
    const auto n=std::to_integer<unsigned>(value);
    suffix+=hex[n>>4U];suffix+=hex[n&15U];
  }
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.edit";
  HeldRole parent;parent.binding=request.target.directory;
  proof=acquire_directory(parent,false,true,true);
  if(!proof)return R::failure(proof.error());
  const std::wstring path=parent.parent_path+L"\\"+leaf;
  proof=work_copy->revalidate();if(!proof)return R::failure(proof.error());
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  if(!CreateDirectoryW(path.c_str(),nullptr))return R::failure(os_error());
  auto context=std::make_unique<WindowsEspBcdPrivateEdit>(
      std::move(work_copy),target_guard);
  context->role_.binding=request.target.directory;
  context->role_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->role_,false,true);
  if(!proof)return R::failure(proof.error());
  context->path_=context->role_.parent_path;
  if(!equal_text(context->path_,path))
    return R::failure(rejected(ERROR_INVALID_NAME));
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=context->source_->revalidate();if(!proof)return R::failure(proof.error());
    proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=verify_volume(context->role_);if(!proof)return R::failure(proof.error());
    const auto from=context->source_->work_directory()+L"\\"+
        std::wstring(esp_bcd_names[i]);
    const auto to=path+L"\\"+std::wstring(esp_bcd_names[i]);
    if(!CopyFileW(from.c_str(),to.c_str(),TRUE))
      return R::failure(os_error());
    UniqueHandle writer(CreateFileW(to.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!writer)return R::failure(os_error());
    if(!FlushFileBuffers(writer.get()))return R::failure(os_error());
    auto copied=observe_esp_bcd_member(writer.get(),i);
    if(!copied)return R::failure(copied.error());
    const auto& original=*context->source_->copied_members()[i];
    if(copied.value().identity.volume_serial_number!=
          request.target.directory.volume_serial_number ||
        copied.value().identity.length!=original.identity.length ||
        copied.value().sha256!=original.sha256 ||
        same_object(copied.value().identity,original.identity))
      return R::failure(rejected(ERROR_CRC));
    writer.reset();
    context->files_[i]=UniqueHandle(CreateFileW(to.c_str(),
        GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!context->files_[i])return R::failure(os_error());
    auto held=observe_esp_bcd_member(context->files_[i].get(),i);
    if(!held || !same_file(held.value(),copied.value()))
      return R::failure(rejected(ERROR_CRC));
    context->members_[i]=held.take_value();
  }
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  if(!FlushFileBuffers(context->role_.volume.get()))
    return R::failure(os_error());
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdRunCopy>>
prepare_windows_esp_bcd_run_copy(
    std::unique_ptr<IWindowsEspBcdPrivateEdit> private_edit,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdRunCopy>>;
  auto* native=dynamic_cast<WindowsEspBcdPrivateEdit*>(private_edit.get());
  if(!native || &native->guard_!=&target_guard || !native->roles_bound_ ||
      !native->target_roles_)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=private_edit->revalidate();if(!proof)return R::failure(proof.error());
  const auto& request=native->request_;
  if(std::any_of(private_edit->original_members().begin(),
      private_edit->original_members().end(),
      [](const auto& member){return !member;}))
    return R::failure(rejected(ERROR_FILE_NOT_FOUND));
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.target.target);if(!proof)return R::failure(proof.error());
  proof=verify_target_esp_partition(request.target.target,
      request.target.directory);if(!proof)return R::failure(proof.error());
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:request.transaction_id){
    const auto n=std::to_integer<unsigned>(value);
    suffix+=hex[n>>4U];suffix+=hex[n&15U];
  }
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.run";
  HeldRole parent;parent.binding=request.target.directory;
  proof=acquire_directory(parent,false,true,true);
  if(!proof)return R::failure(proof.error());
  const std::wstring path=parent.parent_path+L"\\"+leaf;
  proof=private_edit->revalidate();if(!proof)return R::failure(proof.error());
  if(!CreateDirectoryW(path.c_str(),nullptr))return R::failure(os_error());
  auto context=std::make_unique<WindowsEspBcdRunCopy>(
      std::unique_ptr<WindowsEspBcdPrivateEdit>(
          static_cast<WindowsEspBcdPrivateEdit*>(private_edit.release())),
      target_guard);
  context->role_.binding=request.target.directory;
  context->role_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->role_,false,true);
  if(!proof)return R::failure(proof.error());
  context->path_=context->role_.parent_path;
  if(!equal_text(context->path_,path))
    return R::failure(rejected(ERROR_INVALID_NAME));
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=context->source_->revalidate();if(!proof)return R::failure(proof.error());
    proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=verify_volume(context->role_);if(!proof)return R::failure(proof.error());
    const auto from=context->source_->edit_directory()+L"\\"+
        std::wstring(esp_bcd_names[i]);
    const auto to=path+L"\\"+std::wstring(esp_bcd_names[i]);
    if(!CopyFileW(from.c_str(),to.c_str(),TRUE))
      return R::failure(os_error());
    UniqueHandle writer(CreateFileW(to.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!writer)return R::failure(os_error());
    if(!FlushFileBuffers(writer.get()))return R::failure(os_error());
    auto copied=observe_esp_bcd_member(writer.get(),i);
    if(!copied)return R::failure(copied.error());
    const auto& original=*context->source_->original_members()[i];
    if(copied.value().identity.volume_serial_number!=
          request.target.directory.volume_serial_number ||
        copied.value().identity.length!=original.identity.length ||
        copied.value().sha256!=original.sha256 ||
        same_object(copied.value().identity,original.identity))
      return R::failure(rejected(ERROR_CRC));
    writer.reset();
    context->files_[i]=UniqueHandle(CreateFileW(to.c_str(),
        GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!context->files_[i])return R::failure(os_error());
    auto held=observe_esp_bcd_member(context->files_[i].get(),i);
    if(!held || !same_file(held.value(),copied.value()))
      return R::failure(rejected(ERROR_CRC));
    context->members_[i]=held.take_value();
  }
  proof=target_guard.revalidate_target();if(!proof)return R::failure(proof.error());
  if(!FlushFileBuffers(context->role_.volume.get()))
    return R::failure(os_error());
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

static clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store_impl(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsEspBcdExecutionRequest* separate_request,
    const WindowsTargetRecoveryBcdExecutionRequest* recovery_request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& runner) {
  using R=Result<std::unique_ptr<IWindowsEspBcdEditedStore>>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"FAT32 ESP BCD edit/"+std::wstring(phase)+L": "+
        error.operation;
    return R::failure(std::move(error));
  };
  if((separate_request==nullptr)==(recovery_request==nullptr))
    return fail(rejected(ERROR_INVALID_PARAMETER),L"request kind");
  auto* native=dynamic_cast<WindowsEspBcdRunCopy*>(run_copy.get());
  if(!native || &native->guard_!=&target_guard ||
      !native->source_ || !native->source_->roles_bound_)
    return fail(rejected(ERROR_INVALID_PARAMETER),L"owner");
  auto* work=dynamic_cast<WindowsEspBcdWorkCopy*>(
      native->source_->source_.get());
  if(!work || static_cast<bool>(work->target_recovery_)!=
      (recovery_request!=nullptr))
    return fail(rejected(ERROR_INVALID_PARAMETER),L"scratch owner kind");
  auto proof=run_copy->revalidate();if(!proof)return fail(proof.error(),L"preimage");
  const auto& owned=native->source_->request_;
  const auto& roles=native->target_roles();
  const auto windows=separate_request?separate_request->rebind.target_windows:
      recovery_request->scratch.target_windows;
  const auto esp=separate_request?separate_request->rebind.target_esp:
      recovery_request->scratch.target_esp;
  const auto& windows_volume=separate_request?
      separate_request->rebind.target_windows_native_volume:
      recovery_request->scratch.target_windows_native_volume;
  const auto& esp_volume=separate_request?
      separate_request->rebind.target_esp_native_volume:
      recovery_request->scratch.target_esp_native_volume;
  if(windows.disk_guid!=roles.target.disk_guid ||
      windows.partition_guid!=
          roles.target.partitions[1].partition_guid ||
      esp.disk_guid!=roles.target.disk_guid ||
      esp.partition_guid!=
          roles.target.partitions[0].partition_guid ||
      !equal_text(windows_volume,roles.native_volumes[1]) ||
      !equal_text(esp_volume,roles.native_volumes[0]))
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"target roles");
  if(recovery_request){
    if(!work->target_recovery_ ||
        !same_target_binding(*work->target_recovery_,roles.target) ||
        recovery_request->scratch.target_recovery.disk_guid!=
            roles.target.disk_guid ||
        recovery_request->scratch.target_recovery.partition_guid!=
            roles.target.partitions[2].partition_guid ||
        !equal_text(recovery_request->scratch.target_recovery_native_volume,
            roles.native_volumes[2]))
      return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"Recovery role");
    proof=verify_target_recovery_bcd_binding(
        {owned.scratch,*work->target_recovery_});
    if(!proof)return fail(proof.error(),L"Recovery physical hold");
  }else{
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto scratch=diskmodel::reidentify_read_only_physical_disk(
      owned.scratch.target,*inventory);
  if(!scratch)return fail(scratch.error(),L"scratch disk");
  const auto& disk=scratch.value().observed;
  GUID disk_guid{};
  if(disk.partition_style!=diskmodel::PartitionStyle::gpt ||
      disk.disk_identifier.size()!=38U ||
      FAILED(CLSIDFromString(disk.disk_identifier.c_str(),&disk_guid)) ||
      IsEqualGUID(disk_guid,GUID_NULL))
    return fail(rejected(ERROR_INVALID_DATA),L"scratch GPT");
  BcdDeviceGuid actual_disk{};
  std::memcpy(actual_disk.data(),&disk_guid,sizeof(disk_guid));
  std::optional<BcdDeviceGuid> actual_partition;
  for(const auto& part:disk.partitions){
    if(part.offset_bytes!=owned.scratch.directory.location.starting_offset ||
        part.size_bytes!=owned.scratch.directory.location.extent_length)
      continue;
    GUID parsed{};
    if(actual_partition || part.style!=diskmodel::PartitionStyle::gpt ||
        !equal_text(part.type,L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}") ||
        part.identifier.size()!=38U ||
        FAILED(CLSIDFromString(part.identifier.c_str(),&parsed)) ||
        IsEqualGUID(parsed,GUID_NULL))
      return fail(rejected(ERROR_INVALID_DATA),L"scratch partition");
    BcdDeviceGuid bytes{};
    std::memcpy(bytes.data(),&parsed,sizeof(parsed));
    actual_partition=bytes;
  }
  if(!actual_partition ||
      separate_request->rebind.scratch_esp.disk_guid!=actual_disk ||
      separate_request->rebind.scratch_esp.partition_guid!=*actual_partition ||
      actual_disk==roles.target.disk_guid)
    return fail(rejected(ERROR_DEVICE_NOT_CONNECTED),L"scratch role");
  }
  auto original=run_copy->bcd_snapshot();
  if(!original)return fail(original.error(),L"held scratch BCD");
  std::optional<UefiWindowsRebindPlan> rebind;
  std::optional<UefiTargetRecoveryScratchPlan> recovery_rebind;
  if(separate_request){
    auto planned=build_uefi_windows_rebind_plan(
        original.value(),separate_request->rebind);
    if(!planned)return fail(planned.error(),L"rebind plan");
    rebind=planned.take_value();
  }else{
    auto planned=build_uefi_target_recovery_scratch_plan(
        original.value(),recovery_request->scratch);
    if(!planned)return fail(planned.error(),L"Recovery rebind plan");
    recovery_rebind=planned.take_value();
  }
  std::vector<wchar_t> system(32768U);
  const UINT n=GetSystemDirectoryW(system.data(),
      static_cast<UINT>(system.size()));
  if(n==0U || n>=system.size())return fail(os_error(),L"System32");
  const std::wstring system_directory(system.data(),n);
  const auto executable=system_directory+L"\\bcdedit.exe";
  UniqueHandle executable_hold(CreateFileW(executable.c_str(),GENERIC_READ,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr));
  if(!executable_hold)return fail(os_error(),L"executable hold");
  FILE_ATTRIBUTE_TAG_INFO executable_kind{};
  if(!GetFileInformationByHandleEx(executable_hold.get(),
      FileAttributeTagInfo,&executable_kind,sizeof(executable_kind)))
    return fail(os_error(),L"executable kind");
  if((executable_kind.FileAttributes&
      (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U)
    return fail(rejected(ERROR_FILE_INVALID),L"executable kind");
  proof=trust.verify_microsoft_signed(executable);
  if(!proof)return fail(proof.error(),L"signature");
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring suffix;suffix.reserve(32U);
  for(auto value:owned.transaction_id){
    const auto k=std::to_integer<unsigned>(value);
    suffix+=hex[k>>4U];suffix+=hex[k&15U];
  }
  const std::wstring leaf=L".ytec-esp-"+suffix+L"-BCD.exec";
  HeldRole parent;parent.binding=owned.target.directory;
  proof=acquire_directory(parent,false,true,true);
  if(!proof)return fail(proof.error(),L"parent hold");
  const auto path=parent.parent_path+L"\\"+leaf;
  proof=run_copy->revalidate();if(!proof)return fail(proof.error(),L"create guard");
  if(!CreateDirectoryW(path.c_str(),nullptr))
    return fail(os_error(),L"fresh exec directory");
  auto context=std::make_unique<WindowsEspBcdEditedStore>(
      std::unique_ptr<WindowsEspBcdRunCopy>(
          static_cast<WindowsEspBcdRunCopy*>(run_copy.release())),
      target_guard);
  context->role_.binding=owned.target.directory;
  context->role_.binding.relative_directory+=L"\\"+leaf;
  proof=acquire_directory(context->role_,false,true);
  if(!proof)return fail(proof.error(),L"exec directory hold");
  context->path_=context->role_.parent_path;
  if(!equal_text(context->path_,path))
    return fail(rejected(ERROR_INVALID_NAME),L"exec path");
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=context->source_->revalidate();
    if(!proof)return fail(proof.error(),L"copy guard");
    const auto from=context->source_->run_directory()+L"\\"+
        std::wstring(esp_bcd_names[i]);
    const auto to=path+L"\\"+std::wstring(esp_bcd_names[i]);
    if(!CopyFileW(from.c_str(),to.c_str(),TRUE))
      return fail(os_error(),L"copy role");
    UniqueHandle writer(CreateFileW(to.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!writer)return fail(os_error(),L"copy writer");
    if(!FlushFileBuffers(writer.get()))return fail(os_error(),L"copy flush");
    auto copied=observe_esp_bcd_member(writer.get(),i);
    if(!copied)return fail(copied.error(),L"copy readback");
    const auto& original_role=*context->source_->copied_members()[i];
    if(copied.value().identity.length!=original_role.identity.length ||
        copied.value().sha256!=original_role.sha256 ||
        same_object(copied.value().identity,original_role.identity))
      return fail(rejected(ERROR_CRC),L"copy comparison");
    writer.reset();
    context->files_[i]=UniqueHandle(CreateFileW(to.c_str(),
        FILE_READ_ATTRIBUTES|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!context->files_[i])return fail(os_error(),L"editable identity hold");
    auto held=fat32_file_identity(context->files_[i].get());
    if(!held || !same_object(held.value(),copied.value().identity))
      return fail(rejected(ERROR_FILE_INVALID),L"editable identity");
    context->initial_[i]=held.take_value();
    context->members_[i]=copied.take_value();
  }
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"initial exec");
  const auto execute=[&](const std::vector<std::vector<std::wstring>>& tails,
      std::wstring_view phase)->Status {
    std::size_t step{};
    for(const auto& tail:tails){
      auto current=context->revalidate();if(!current)return current;
      std::vector<std::wstring> args{L"/store",context->path_+L"\\BCD"};
      args.insert(args.end(),tail.begin(),tail.end());
      auto child=runner.run(executable,args,system_directory);++step;
      current=context->refresh_after_child();if(!current)return current;
      if(!child)return Status::failure(child.error());
      if(child.value().exit_code!=0U)return Status::failure(
          rejected(child.value().exit_code));
      current=context->revalidate();if(!current)return current;
    }
    (void)phase;
    return clonecore::success_status();
  };
  proof=execute(separate_request?rebind->command_tails:
      recovery_rebind->command_tails,L"rebind");
  if(!proof)return fail(proof.error(),L"rebind child");
  auto rebound=context->stage_bytes();
  if(!rebound)return fail(rebound.error(),L"rebound BCD");
  WinReBcdStageRequest logical;
  logical.windows_partition=windows;
  logical.recovery_partition=BcdGptPartitionReference{
      roles.target.disk_guid,roles.target.partitions[2].partition_guid};
  logical.system_partition=esp;
  logical.firmware=BcdBootFirmware::uefi;
  logical.recovery_directory=separate_request?
      separate_request->recovery_directory:recovery_request->recovery_directory;
  logical.new_recovery_guid=separate_request?
      separate_request->new_recovery_guid:recovery_request->new_recovery_guid;
  logical.new_options_guid=separate_request?
      separate_request->new_options_guid:recovery_request->new_options_guid;
  logical.windows_native_volume=roles.native_volumes[1];
  logical.recovery_native_volume=roles.native_volumes[2];
  logical.system_native_volume=roles.native_volumes[0];
  auto winre=build_winre_bcd_stage_plan(rebound.value(),logical);
  if(!winre)return fail(winre.error(),L"WinRE plan");
  if(separate_request){
    proof=validate_uefi_bcd_rebind_stage_handoff(original.value(),
        separate_request->rebind,*rebind,winre.value(),roles.target);
  }else{
    proof=validate_uefi_target_recovery_stage_handoff(original.value(),
        recovery_request->scratch,*recovery_rebind,winre.value(),roles.target);
  }
  if(!proof)return fail(proof.error(),L"WinRE handoff");
  context->winre_plan_=winre.take_value();
  proof=execute(context->winre_plan_.command_tails,L"WinRE");
  if(!proof)return fail(proof.error(),L"WinRE child");
  auto final_bytes=context->stage_bytes();
  if(!final_bytes)return fail(final_bytes.error(),L"final BCD");
  proof=validate_prepared_uefi_bcd_target_binding(
      final_bytes.value(),context->winre_plan_,roles.target);
  if(!proof)return fail(proof.error(),L"final target graph");
  for(std::size_t i=0;i<esp_bcd_names.size();++i){
    proof=context->revalidate();if(!proof)return fail(proof.error(),L"seal guard");
    const auto file=context->path_+L"\\"+std::wstring(esp_bcd_names[i]);
    UniqueHandle writer(CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!writer)return fail(os_error(),L"seal writer");
    auto identity=fat32_file_identity(writer.get());
    if(!identity || !same_object(identity.value(),context->initial_[i]))
      return fail(rejected(ERROR_FILE_INVALID),L"seal identity");
    if(!FlushFileBuffers(writer.get()))return fail(os_error(),L"seal file flush");
  }
  if(!FlushFileBuffers(context->role_.volume.get()))
    return fail(os_error(),L"seal volume flush");
  proof=context->refresh_after_child();if(!proof)return fail(proof.error(),L"seal readback");
  final_bytes=context->stage_bytes();
  if(!final_bytes)return fail(final_bytes.error(),L"sealed BCD");
  proof=validate_prepared_uefi_bcd_target_binding(
      final_bytes.value(),context->winre_plan_,roles.target);
  if(!proof)return fail(proof.error(),L"sealed graph");
  context->sealed_=true;
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"return seal");
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsEspBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& runner) {
  return prepare_windows_esp_bcd_edited_store_impl(std::move(run_copy),
      &request,nullptr,target_guard,trust,runner);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsEspBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard) {
  auto trust=make_windows_authenticode_verifier();
  auto runner=make_windows_servicing_process_runner();
  return prepare_windows_esp_bcd_edited_store(
      std::move(run_copy),request,target_guard,*trust,*runner);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsTargetRecoveryBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& runner) {
  return prepare_windows_esp_bcd_edited_store_impl(std::move(run_copy),
      nullptr,&request,target_guard,trust,runner);
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsTargetRecoveryBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard) {
  auto trust=make_windows_authenticode_verifier();
  auto runner=make_windows_servicing_process_runner();
  return prepare_windows_esp_bcd_edited_store(
      std::move(run_copy),request,target_guard,*trust,*runner);
}

static Result<std::unique_ptr<WindowsEspBcdXmlRecordStore>> open_esp_journal_context(
    const EspBcdXmlPreparation& plan,const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& directory,IWinReRegistrationTargetGuard& guard,
    bool writable) {
  using R=Result<std::unique_ptr<WindowsEspBcdXmlRecordStore>>;
  const auto& range=directory.location;
  if(!validate_esp_bcd_xml_preparation(plan) || target.is_system_disk ||
      !equal_text(directory.relative_directory,L"EFI\\Microsoft\\Boot") ||
      !equal_text(range.file_system,L"FAT32") || !valid_volume(directory.volume_name) ||
      directory.volume_serial_number==0U || range.disk_number!=target.disk_number ||
      range.starting_offset!=plan.target.partitions[0].offset_bytes ||
      range.extent_length!=plan.target.partitions[0].length_bytes ||
      target.size_bytes!=plan.target.disk_size_bytes ||
      !plan.prior_bcd[0] ||
      directory.volume_serial_number!=plan.prior_bcd[0]->identity.volume_serial_number)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto encoded=serialize_esp_bcd_xml_record({plan,EspBcdXmlRecordState::prepared,false});
  if(!encoded)return R::failure(encoded.error());
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(target);if(!proof)return R::failure(proof.error());
  proof=verify_target_esp_partition(target,directory);if(!proof)return R::failure(proof.error());
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto identified=diskmodel::reidentify_read_only_physical_disk(target,*inventory);
  if(!identified)return R::failure(identified.error());
  proof=verify_esp_bcd_xml_target_binding(plan,target,identified.value().observed);
  if(!proof)return R::failure(proof.error());
  HeldRole role;role.binding=directory;
  proof=acquire_directory(role,false,writable);if(!proof)return R::failure(proof.error());
  return R::success(std::make_unique<WindowsEspBcdXmlRecordStore>(
      plan,target,std::move(role),guard,encoded.take_value()));
}

clonecore::Result<std::unique_ptr<IEspBcdXmlRecordStore>>
open_windows_esp_bcd_xml_record_store(
    const EspBcdXmlPreparation& plan,const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& directory,IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<IEspBcdXmlRecordStore>>;
  auto context=open_esp_journal_context(plan,target,directory,guard,true);
  if(!context)return R::failure(context.error());
  auto initial=context.value()->read();if(!initial)return R::failure(initial.error());
  if(initial.value())return R::failure(rejected(ERROR_FILE_EXISTS));
  return R::success(context.take_value());
}

clonecore::Result<EspBcdXmlRecordState> inspect_windows_esp_bcd_xml_journal(
    const EspBcdXmlPreparation& expected,const std::array<std::byte,16>& recorded_journal_id,
    const clonecore::StableDiskIdentity& target,const WinReMetadataDirectoryBinding& directory,
    IWinReRegistrationTargetGuard& guard) {
  auto context=open_esp_journal_context(expected,target,directory,guard,false);
  if(!context)return Result<EspBcdXmlRecordState>::failure(context.error());
  return context.value()->inspect_closed(recorded_journal_id);
}

static clonecore::Result<std::unique_ptr<IEspBcdXmlSession>>
open_bound_esp_bcd_xml_session(
    const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    std::span<const WinReMetadataDirectoryBinding> directories,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<IEspBcdXmlSession>>;
  if(directories.size()!=(plan.recovery_xml?3U:2U))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  const auto& esp=directories[0];
  const auto& xml=directories[1];
  const auto& esp_range=plan.target.partitions[0];
  const auto& win_range=plan.target.partitions[1];
  const auto& recovery_range=plan.target.partitions[2];
  const auto xml_on_windows=xml.location.starting_offset==win_range.offset_bytes &&
      xml.location.extent_length==win_range.length_bytes;
  const auto xml_on_recovery=xml.location.starting_offset==recovery_range.offset_bytes &&
      xml.location.extent_length==recovery_range.length_bytes;
  if(plan.recovery_xml){
    const auto& recovery=directories[2];
    if(!xml_on_windows || !equal_text(xml.relative_directory,L"Windows\\System32\\Recovery") ||
        !valid_volume(recovery.volume_name) || equal_text(recovery.volume_name,xml.volume_name) ||
        equal_text(recovery.volume_name,esp.volume_name) ||
        !equal_text(recovery.relative_directory,L"Recovery\\WindowsRE") ||
        !equal_text(recovery.location.file_system,L"NTFS") ||
        recovery.location.disk_number!=target.disk_number ||
        recovery.location.starting_offset!=recovery_range.offset_bytes ||
        recovery.location.extent_length!=recovery_range.length_bytes ||
        recovery.volume_serial_number!=plan.recovery_xml->prior.identity.volume_serial_number)
      return R::failure(rejected(ERROR_INVALID_PARAMETER));
  }
  if(!validate_esp_bcd_xml_preparation(plan) || target.is_system_disk ||
      target.size_bytes!=plan.target.disk_size_bytes ||
      esp.location.disk_number!=target.disk_number ||
      xml.location.disk_number!=target.disk_number ||
      !valid_volume(esp.volume_name) || !valid_volume(xml.volume_name) ||
      equal_text(esp.volume_name,xml.volume_name) ||
      !equal_text(esp.location.file_system,L"FAT32") ||
      !equal_text(xml.location.file_system,L"NTFS") ||
      !equal_text(esp.relative_directory,L"EFI\\Microsoft\\Boot") ||
      (!equal_text(xml.relative_directory,L"Recovery\\WindowsRE") &&
       !equal_text(xml.relative_directory,L"Windows\\System32\\Recovery")) ||
      esp.location.starting_offset!=esp_range.offset_bytes ||
      esp.location.extent_length!=esp_range.length_bytes ||
      (!xml_on_windows && !xml_on_recovery) ||
      esp.volume_serial_number==0U || xml.volume_serial_number==0U ||
      esp.volume_serial_number!=plan.prior_bcd[0]->identity.volume_serial_number ||
      xml.volume_serial_number!=plan.prior_xml.identity.volume_serial_number)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(target);if(!proof)return R::failure(proof.error());
  proof=verify_target_esp_partition(target,esp);if(!proof)return R::failure(proof.error());
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  auto identified=diskmodel::reidentify_read_only_physical_disk(target,*inventory);
  if(!identified)return R::failure(identified.error());
  proof=verify_esp_bcd_xml_target_binding(plan,target,identified.value().observed);
  if(!proof)return R::failure(proof.error());
  auto session=std::make_unique<WindowsEspBcdXmlSession>(plan,target,guard);
  for(std::size_t i=0;i<directories.size();++i){
    session->roles_[i].binding=directories[i];
    proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=acquire_directory(session->roles_[i]);if(!proof)return R::failure(proof.error());
  }
  proof=session->preflight();if(!proof)return R::failure(proof.error());
  return R::success(std::move(session));
}

clonecore::Result<std::unique_ptr<IEspBcdXmlSession>>
open_windows_esp_bcd_xml_session(const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard) {
  return open_bound_esp_bcd_xml_session(plan,target,directories,guard);
}

clonecore::Result<std::unique_ptr<IEspBcdXmlSession>>
open_windows_esp_bcd_xml_session(const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,3>& directories,
    IWinReRegistrationTargetGuard& guard) {
  return open_bound_esp_bcd_xml_session(plan,target,directories,guard);
}

static Result<std::unique_ptr<WindowsWinReRecoveryInputs>>
hold_recovery_inputs(const WindowsWinReRecoveryInputsRequest& request,
    IWinReRegistrationTargetGuard& guard,const CloneSourceWinReSnapshotContent* source) {
  using R=Result<std::unique_ptr<WindowsWinReRecoveryInputs>>;
  if(request.target.is_system_disk)return R::failure(rejected(ERROR_ACCESS_DENIED));
  for(const auto& binding:request.directories){const auto& range=binding.location;
    if(range.disk_number!=request.target.disk_number||!equal_text(range.file_system,L"NTFS")||
        range.starting_offset>request.target.size_bytes||range.extent_length>request.target.size_bytes-range.starting_offset)
      return R::failure(rejected(ERROR_INVALID_PARAMETER));
  }
  if(!source){
    for(std::size_t i=0;i<request.reviewed.size();++i){
      const auto& expected=request.reviewed[i];
      if(expected.identity.length==0U||expected.identity.length>recovery_input_limits[i]||
          expected.identity.volume_serial_number!=request.directories[i==0U?0U:1U].volume_serial_number)
        return R::failure(rejected(ERROR_FILE_INVALID));
      for(std::size_t j=0;j<i;++j)if(same_object(expected.identity,request.reviewed[j].identity))
        return R::failure(rejected(ERROR_FILE_INVALID));
    }
  }
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(request.target);if(!proof)return R::failure(proof.error());
  auto context=std::make_unique<WindowsWinReRecoveryInputs>(request,guard);
  for(std::size_t i=0;i<2U;++i){
    context->roles_[i].binding=request.directories[i];
    proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
    proof=acquire_directory(context->roles_[i],false,false);if(!proof)return R::failure(proof.error());
  }
  for(std::size_t i=0;i<3U;++i){
    proof=context->revalidate();if(!proof)return R::failure(proof.error());
    const auto path=context->roles_[i==0U?0U:1U].parent_path+L"\\"+std::wstring(recovery_input_names[i]);
    context->files_[i]=UniqueHandle(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,
        i==0U && request.publication_handoff?
            (FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE):FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!context->files_[i])return R::failure(os_error());
    auto observed=observe_file(context->files_[i].get(),recovery_input_limits[i]);if(!observed)return R::failure(observed.error());
    if(source){
      const auto& actual=observed.value();
      if(actual.identity.volume_serial_number!=context->roles_[i==0U?0U:1U].binding.volume_serial_number ||
          actual.identity.length!=source->files[i].length || actual.sha256!=source->files[i].sha256)
        return R::failure(rejected(ERROR_CRC));
      for(std::size_t j=0;j<i;++j)if(same_object(actual.identity,context->request_.reviewed[j].identity))
        return R::failure(rejected(ERROR_FILE_INVALID));
      context->request_.reviewed[i]=actual;
    }else if(!same_file(observed.value(),request.reviewed[i])||
        !equivalent_bcd_store_file_identity(observed.value().identity,request.reviewed[i].identity)){
      return R::failure(rejected(ERROR_FILE_INVALID));
    }
  }
  proof=context->revalidate();if(!proof)return R::failure(proof.error());
  // The bounded XML snapshot is read from the same retained and hashed object.
  auto xml=read_held_xml(context->files_[0].get(),context->request_.reviewed[0]);
  if(!xml)return R::failure(xml.error());
  context->xml_=xml.take_value();
  proof=source?context->bind_partition_xml(source->recovery_xml):context->revalidate();
  if(!proof)return R::failure(proof.error());
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWindowsWinReRecoveryInputs>>
open_windows_winre_recovery_inputs(const WindowsWinReRecoveryInputsRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<IWindowsWinReRecoveryInputs>>;
  auto held=hold_recovery_inputs(request,guard,nullptr);
  return held?R::success(held.take_value()):R::failure(held.error());
}

namespace {
Result<UniqueHandle> hold_boot_input(const std::wstring& path,
    const WinReMetadataDirectoryBinding* expected_volume=nullptr) {
  using R=Result<UniqueHandle>;
  UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!file)return R::failure(os_error());
  FILE_ATTRIBUTE_TAG_INFO attributes{};
  FILE_STANDARD_INFO standard{};
  if(!GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)) ||
      !GetFileInformationByHandleEx(file.get(),FileStandardInfo,&standard,sizeof(standard)))return R::failure(os_error());
  if((attributes.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
      standard.DeletePending || standard.EndOfFile.QuadPart<=0)return R::failure(rejected(ERROR_FILE_INVALID));
  if(expected_volume){
    FILE_ID_INFO id{};
    if(!GetFileInformationByHandleEx(file.get(),FileIdInfo,&id,sizeof(id)))return R::failure(os_error());
    auto resolved=final_path(file.get());
    if(!resolved)return R::failure(resolved.error());
    if(id.VolumeSerialNumber!=expected_volume->volume_serial_number || !equal_text(resolved.value(),path))
      return R::failure(rejected(ERROR_FILE_INVALID));
  }
  return R::success(std::move(file));
}
}  // namespace

Result<std::unique_ptr<IWindowsEspBcdStoreMembers>> provision_windows_recovery_boot_workspace(
    const clonecore::StableDiskIdentity& target,const EspBcdXmlTargetBinding& layout,
    const std::wstring& windows_volume,const std::wstring& recovery_volume,
    const CloneSourceWinReSnapshotContent& source,IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>;
  auto proof=validate_clone_source_winre_snapshot_content(source);
  if(!proof)return R::failure(proof.error());
  proof=verify_windows_recovery_boot_workspace(target,layout,windows_volume,recovery_volume,guard);
  if(!proof)return R::failure(proof.error());
  // A drive letter can change between an ownership check and BCDBoot's open.
  // Admit only the reviewed Volume GUIDs, before requesting any write access.
  const BcdBootRequest command{windows_volume+L"Windows",recovery_volume,
      BcdBootFirmware::uefi,BcdBootStorePolicy::rebuild_fresh};
  if(!build_bcdboot_arguments(command))
    return R::failure({clonecore::ErrorCode::unsupported_layout,ERROR_NOT_SUPPORTED,
        L"Recovery BCDBoot fixed volumes",
        L"BCDBoot の書込み先を固定できないため、回復区画の変更前に停止しました。 / "
        L"BCDBoot cannot use the verified volume identities. Recovery boot files were left untouched."});
  RecoveryRoots roots;
  proof=hold_recovery_roots(roots,target,layout,windows_volume,recovery_volume,guard,true);
  if(!proof)return R::failure(proof.error());

  WindowsWinReRecoveryInputsRequest recovery;
  recovery.target=target;
  recovery.directories={roots[0].binding,roots[1].binding};
  recovery.directories[0].relative_directory=L"Windows\\System32\\Recovery";
  recovery.directories[1].relative_directory=L"Recovery\\WindowsRE";
  // Hold both XMLs (or the reviewed absence), WIM and SDI read-only during servicing.
  auto inputs=hold_recovery_inputs(recovery,guard,&source);
  if(!inputs)return R::failure(inputs.error());
  HeldRole config;
  config.binding=roots[0].binding;
  config.binding.relative_directory=L"Windows\\System32\\Config";
  proof=acquire_directory(config,false,false);
  if(!proof)return R::failure(proof.error());
  auto copied_template=hold_boot_input(config.parent_path+L"\\BCD-Template",&config.binding);
  if(!copied_template)return R::failure(copied_template.error());
  auto loader=hold_boot_input(windows_volume+L"Windows\\System32\\winload.efi",&config.binding);
  if(!loader)return R::failure(loader.error());

  wchar_t sys[MAX_PATH]{};
  const auto n=GetSystemDirectoryW(sys,MAX_PATH);
  if(!n || n>=MAX_PATH)return R::failure(rejected(ERROR_INVALID_NAME));
  const std::wstring system_directory(sys,n);
  auto live_template=hold_boot_input(system_directory+L"\\Config\\BCD-Template");
  if(!live_template)return R::failure(live_template.error());
  const auto binary=system_directory+L"\\bcdboot.exe";
  auto executable=hold_boot_input(binary);
  if(!executable)return R::failure(executable.error());
  auto trust=make_windows_authenticode_verifier();
  proof=trust->verify_microsoft_signed(binary);
  if(!proof)return R::failure(proof.error());

  const auto root=roots[1].directories.front().get();
  StageSecurity acl;
  proof=acl.create(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)");
  if(proof)proof=verify_held_recovery_roots(roots);
  if(proof)proof=detail::verify_fresh_recovery_boot_root(root);
  if(proof)proof=verify_recovery_layout(target,layout,guard);
  if(!proof)return R::failure(proof.error());
  auto created=detail::create_private_recovery_efi(root,acl.descriptor);
  if(!created)return R::failure(created.error());
  UniqueHandle efi=created.take_value();
  const auto generate=[&]() -> R {
    const auto check_owner=[&]() -> Status {
      auto status=verify_recovery_layout(target,layout,guard);
      if(status)status=inputs.value()->revalidate();
      if(status)status=verify_held_recovery_roots(roots);
      if(status)status=detail::verify_recovery_boot_names(root,efi.get());
      return status;
    };
    // An immediate protective offline transition can discard cached NTFS names.
    // Flush while ownership is still valid, through the exact reviewed handle.
    const auto flush_recovery=[&]() -> Status {
      auto status=check_owner();
      if(!status)return status;
      if(!FlushFileBuffers(roots[1].volume.get()))return Status::failure(clonecore::make_win32_error(
          clonecore::ErrorCode::io_failed,L"Flush held Recovery boot workspace",GetLastError()));
      return check_owner();
    };
    const auto before_launch=[&]() -> Status {
      auto status=flush_recovery();
      return status?detail::verify_empty_recovery_efi(efi.get()):status;
    };
    auto runner=detail::make_recovery_boot_process_runner(binary,before_launch,check_owner);
    const auto generated=execute_bcdboot(command,system_directory,*trust,*runner);
    if(!generated){
      auto error=generated.error();
      if(error.code==clonecore::ErrorCode::verification_failed && error.native_code==ERROR_SHARING_VIOLATION)
        error.message=L"BCDBootが保護中のファイルにアクセスできなかったため、起動設定の確定前に停止しました。 / "
                      L"BCDBoot encountered a sharing violation while its inputs were protected. Boot settings were not committed.";
      return R::failure(std::move(error));
    }
    auto checked=flush_recovery();
    if(!checked)return R::failure(checked.error());
    WindowsTargetRecoveryBcdScratchRequest request{{target,roots[1].binding},layout};
    request.recovery.directory.relative_directory=L"EFI\\Microsoft\\Boot";
    auto held=open_windows_target_recovery_bcd_scratch_members(request,guard);
    if(!held)return R::failure(held.error());
    checked=check_owner();
    if(!checked)return R::failure(checked.error());
    auto& generated_store=static_cast<WindowsEspBcdStoreMembers&>(*held.value());
    generated_store.generated_root_=std::move(roots[1].directories.front());
    generated_store.generated_efi_=std::move(efi);
    return held;
  };
  auto result=generate();
  if(!result){
    auto error=result.error();
    error.message=L"回復区画に残った作業ファイルを確認してください。 / Inspect any remaining Recovery boot files. "+error.message;
    return R::failure(std::move(error));
  }
  return result;
}

clonecore::Result<std::vector<std::byte>>
prepare_windows_esp_bcd_xml_from_owned_snapshot(
    IWindowsEspBcdEditedStore& stage,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWindowsWinReRecoveryInputs& target_recovery,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::vector<std::byte>>;
  if(source_content.recovery_xml)return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto docs=prepare_windows_esp_bcd_xml_documents(stage,source,source_content,
      active_snapshot_set_id,source_guard,target_recovery,target_guard);
  if(!docs)return R::failure(docs.error());
  return R::success(std::move(docs.value().windows_xml));
}

clonecore::Result<PreparedWinReXmlDocuments>
prepare_windows_esp_bcd_xml_documents(
    IWindowsEspBcdEditedStore& stage,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWindowsWinReRecoveryInputs& target_recovery,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<PreparedWinReXmlDocuments>;
  auto* native_stage=dynamic_cast<WindowsEspBcdEditedStore*>(&stage);
  auto* template_stage=dynamic_cast<WindowsEspBcdTemplateBoundStore*>(&stage);
  auto* native_target=dynamic_cast<WindowsWinReRecoveryInputs*>(&target_recovery);
  const bool owned=(native_stage && native_stage->sealed_ &&
      &native_stage->guard_==&target_guard) ||
      (template_stage && template_stage->winre_sealed_ &&
      &template_stage->guard_==&target_guard);
  if(!owned || !native_target ||
      &native_target->guard_!=&target_guard || !source_guard ||
      std::any_of(native_target->files_.begin(),native_target->files_.end(),
          [](const auto& file){return !file;}))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  const auto& roles=stage.target_roles().target;
  const auto& request=native_target->request_;
  auto digest=reviewed_target_identity_sha256(request.target);
  if(!digest)return R::failure(digest.error());
  if(request.target.size_bytes!=roles.disk_size_bytes ||
      digest.value()!=roles.stable_identity_sha256 ||
      stage.winre_plan().binding.recovery_directory.empty() ||
      !equal_text(request.directories[0].location.file_system,L"NTFS") ||
      !equal_text(request.directories[1].location.file_system,L"NTFS") ||
      !equal_text(request.directories[0].relative_directory,
          L"Windows\\System32\\Recovery") ||
      !equal_text(request.directories[1].relative_directory,
          stage.winre_plan().binding.recovery_directory.substr(1U)) ||
      request.directories[0].location.disk_number!=request.target.disk_number ||
      request.directories[1].location.disk_number!=request.target.disk_number ||
      request.directories[0].location.starting_offset!=roles.partitions[1].offset_bytes ||
      request.directories[0].location.extent_length!=roles.partitions[1].length_bytes ||
      request.directories[1].location.starting_offset!=roles.partitions[2].offset_bytes ||
      request.directories[1].location.extent_length!=roles.partitions[2].length_bytes)
    return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  const auto revalidate=[&]()->Status {
    auto proof=source_guard();if(!proof)return proof;
    proof=source.revalidate();if(!proof)return proof;
    proof=target_guard.revalidate_target();if(!proof)return proof;
    proof=stage.revalidate();if(!proof)return proof;
    proof=target_recovery.revalidate();if(!proof)return proof;
    return source_guard();
  };
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  proof=verify_held_clone_source_winre_snapshot_content(source_content,source);
  if(!proof)return R::failure(proof.error());
  auto bcd=stage.bcd_snapshot();if(!bcd)return R::failure(bcd.error());
  proof=native_target->bind_partition_xml(source_content.recovery_xml);
  if(!proof)return R::failure(proof.error());
  auto prepared=prepare_uefi_bcd_xml_documents(
      bcd.value(),stage.winre_plan(),roles,source_content,
      active_snapshot_set_id,source.xml_snapshot(),
      target_recovery.xml_snapshot(),request.reviewed,source.recovery_xml(),
      native_target->partition_xml_?&*native_target->partition_xml_:nullptr);
  if(!prepared)return R::failure(prepared.error());
  proof=revalidate();if(!proof)return R::failure(proof.error());
  return prepared;
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlStagedPair>>
prepare_windows_esp_bcd_xml_staged_pair(
    std::unique_ptr<IWindowsEspBcdEditedStore> stage,
    std::unique_ptr<IWindowsWinReRecoveryInputs> target_recovery,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdXmlStagedPair>>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"GPT BCD/XML private stage/"+std::wstring(phase)+L": "+error.operation;
    return R::failure(std::move(error));};
  auto* native_stage=dynamic_cast<WindowsEspBcdEditedStore*>(stage.get());
  auto* template_stage=dynamic_cast<WindowsEspBcdTemplateBoundStore*>(stage.get());
  auto* native_target=dynamic_cast<WindowsWinReRecoveryInputs*>(target_recovery.get());
  const bool scratch_owned=native_stage && native_stage->source_ &&
      native_stage->source_->source_ && native_stage->sealed_ &&
      &native_stage->guard_==&target_guard;
  const bool template_owned=template_stage && template_stage->source_ &&
      template_stage->source_->prior_ && template_stage->winre_sealed_ &&
      &template_stage->guard_==&target_guard;
  if((!scratch_owned && !template_owned) || !native_target ||
      &native_target->guard_!=&target_guard || !source_guard)
    return fail(rejected(ERROR_INVALID_PARAMETER),L"native owner");
  std::array<std::byte,16> transaction_id{};
  BcdStoreMemberSet prior_bcd{};
  WinReMetadataDirectoryBinding esp_binding;
  if(scratch_owned){
    auto* work=dynamic_cast<WindowsEspBcdWorkCopy*>(
        native_stage->source_->source_->source_.get());
    if(!work || !work->prior_)
      return fail(rejected(ERROR_INVALID_HANDLE),L"prior owner");
    transaction_id=work->request_.transaction_id;
    prior_bcd=work->prior_->members();
    esp_binding=work->request_.target.directory;
  }else{
    transaction_id=template_stage->source_->request_.transaction_id;
    prior_bcd=template_stage->source_->prior_->members();
    esp_binding=template_stage->source_->request_.target.directory;
  }
  auto xml=prepare_windows_esp_bcd_xml_documents(
      *stage,source,source_content,active_snapshot_set_id,
      source_guard,*target_recovery,target_guard);
  if(!xml)return fail(xml.error(),L"coherent bytes");
  auto result=std::make_unique<WindowsEspBcdXmlStagedPair>(
      std::move(stage),std::move(target_recovery),source,source_content,
      std::wstring(active_snapshot_set_id),source_guard,target_guard);
  const auto documents=xml.take_value();
  result->plan_.transaction_id=transaction_id;
  result->plan_.target=result->stage_->target_roles().target;
  result->plan_.prior_bcd=prior_bcd;
  result->plan_.prior_xml=native_target->request_.reviewed[0];
  result->roots_[0].binding=esp_binding;
  result->roots_[1].binding=native_target->request_.directories[0];
  if(documents.recovery_xml){
    result->plan_.recovery_xml.emplace().prior=native_target->partition_xml_->file;
    result->roots_[2].binding=native_target->request_.directories[1];
  }
  for(auto& root:result->roots_){
    auto proof=source_guard();if(!proof)return fail(proof.error(),L"parent guard");
    proof=acquire_directory(root);if(!proof)return fail(proof.error(),L"parent hold");
  }
  for(std::size_t i=0;i<result->files_.size();++i){
    const auto names=esp_bcd_xml_names(result->plan_,i);
    auto& root=result->roots_[i<4U?0U:i-3U];
    result->paths_[i]=root.parent_path+L"\\"+names[1];
    for(std::size_t position=1U;position<3U;++position){
      const auto path=root.parent_path+L"\\"+names[position];
      UniqueHandle foreign(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
          FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
          OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(foreign)return fail(rejected(ERROR_FILE_EXISTS),L"occupied stage or backup");
      if(GetLastError()!=ERROR_FILE_NOT_FOUND)
        return fail(os_error(),L"stage absence");
    }
  }
  for(std::size_t i=0;i<4U;++i){
    auto proof=source_guard();if(!proof)return fail(proof.error(),L"BCD source guard");
    proof=result->stage_->revalidate();if(!proof)return fail(proof.error(),L"BCD stage guard");
    proof=result->target_->revalidate();if(!proof)return fail(proof.error(),L"target recovery guard");
    const auto from=result->stage_->edit_directory()+L"\\"+
        std::wstring(esp_bcd_names[i]);
    const auto& to=result->paths_[i];
    if(!CopyFileW(from.c_str(),to.c_str(),TRUE))
      return fail(os_error(),L"fresh BCD member copy");
    UniqueHandle writer(CreateFileW(to.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!writer)return fail(os_error(),L"BCD stage writer");
    if(!FlushFileBuffers(writer.get()))return fail(os_error(),L"BCD stage flush");
    auto observed=observe_esp_bcd_member(writer.get(),i);
    if(!observed)return fail(observed.error(),L"BCD stage readback");
    const auto& expected=result->stage_->members()[i];
    if(!expected || observed.value().identity.length!=expected->identity.length ||
        observed.value().sha256!=expected->sha256 ||
        same_object(observed.value().identity,expected->identity))
      return fail(rejected(ERROR_CRC),L"BCD stage content or identity");
    writer.reset();
    result->files_[i]=UniqueHandle(CreateFileW(to.c_str(),
        GENERIC_READ|SYNCHRONIZE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!result->files_[i])return fail(os_error(),L"BCD stage hold");
    auto held=observe_esp_bcd_member(result->files_[i].get(),i);
    if(!held || !same_file(held.value(),observed.value()))
      return fail(rejected(ERROR_CRC),L"BCD held readback");
    result->plan_.staged_bcd[i]=held.take_value();
  }
  if(!FlushFileBuffers(result->roots_[0].volume.get()))
    return fail(os_error(),L"ESP stage volume flush");
  StageSecurity security;
  auto proof=security.create(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");
  if(!proof)return fail(proof.error(),L"XML security");
  auto bcd=result->stage_->bcd_snapshot();
  if(!bcd)return fail(bcd.error(),L"sealed BCD readback");
  for(std::size_t i=4U;i<result->files_.size();++i){
    const auto& bytes=i==4U?documents.windows_xml:*documents.recovery_xml;
    proof=source_guard();if(!proof)return fail(proof.error(),L"XML source guard");
    proof=result->stage_->revalidate();if(!proof)return fail(proof.error(),L"XML BCD guard");
    proof=result->target_->revalidate();if(!proof)return fail(proof.error(),L"XML target guard");
    const auto& xml_path=result->paths_[i];
    UniqueHandle writer(CreateFileW(xml_path.c_str(),
        GENERIC_READ|GENERIC_WRITE|SYNCHRONIZE,FILE_SHARE_READ,
        &security.attributes,CREATE_NEW,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
    if(!writer)return fail(os_error(),L"fresh XML stage");
    DWORD written{};
    if(!WriteFile(writer.get(),bytes.data(),
        static_cast<DWORD>(bytes.size()),&written,nullptr) ||
        written!=bytes.size())
      return fail(rejected(ERROR_WRITE_FAULT),L"XML stage write");
    if(!FlushFileBuffers(writer.get()) ||
        !FlushFileBuffers(result->roots_[i-3U].volume.get()))
      return fail(os_error(),L"XML stage flush");
    LARGE_INTEGER zero{};
    if(!SetFilePointerEx(writer.get(),zero,nullptr,FILE_BEGIN))
      return fail(os_error(),L"XML readback seek");
    std::vector<std::byte> readback(bytes.size());DWORD read{};
    if(!ReadFile(writer.get(),readback.data(),static_cast<DWORD>(readback.size()),
        &read,nullptr) || read!=readback.size() || readback!=bytes)
      return fail(rejected(ERROR_CRC),L"XML exact readback");
    auto observed=observe_file(writer.get(),256U*1024U);
    if(!observed)return fail(observed.error(),L"XML stage identity");
    writer.reset();
    result->files_[i]=UniqueHandle(CreateFileW(xml_path.c_str(),
        GENERIC_READ|SYNCHRONIZE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!result->files_[i])return fail(os_error(),L"XML stage hold");
    auto held=observe_file(result->files_[i].get(),256U*1024U);
    if(!held || !same_file(held.value(),observed.value()))
      return fail(rejected(ERROR_CRC),L"XML held readback");
    if(i==4U)result->plan_.staged_xml=held.take_value();
    else result->plan_.recovery_xml->staged=held.take_value();
    proof=validate_prepared_uefi_bcd_xml_target_binding(
        bcd.value(),readback,result->stage_->winre_plan(),result->plan_.target);
    if(!proof)return fail(proof.error(),L"sealed registration graph");
  }
  proof=validate_esp_bcd_xml_preparation(result->plan_);
  if(!proof)return fail(proof.error(),L"BCD/XML plan");
  proof=result->revalidate();if(!proof)return fail(proof.error(),L"return hold");
  return R::success(std::move(result));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>
open_windows_esp_bcd_xml_owned_publication(
    std::unique_ptr<IWindowsEspBcdXmlStagedPair> staged,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>;
  auto* native=dynamic_cast<WindowsEspBcdXmlStagedPair*>(staged.get());
  auto* target_native=native?dynamic_cast<WindowsWinReRecoveryInputs*>(
      native->target_.get()):nullptr;
  if(!native || &native->guard_!=&target_guard || !target_native ||
      !target_native->request_.publication_handoff)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=native->revalidate();if(!proof)return R::failure(proof.error());
  auto result=std::make_unique<WindowsEspBcdXmlOwnedPublication>(
      native->source_,native->content_,native->active_set_,
      native->source_guard_,*target_native,native->plan_);
  const auto& target=target_native->request_.target;
  std::vector<WinReMetadataDirectoryBinding> directories;
  for(const auto& root:native->roots_)directories.push_back(root.binding);
  auto session=open_bound_esp_bcd_xml_session(
      result->plan_,target,directories,result->guard_);
  if(!session)return R::failure(session.error());
  result->session_=session.take_value();
  auto record=open_windows_esp_bcd_xml_record_store(
      result->plan_,target,directories[0],result->guard_);
  if(!record)return R::failure(record.error());
  result->record_=record.take_value();
  proof=result->revalidate();if(!proof)return R::failure(proof.error());
  // Keep original recovery WIM/SDI and the source/target stage chain held
  // alongside the publication session through commit or rollback.
  result->staged_=std::move(staged);
  proof=result->revalidate();if(!proof)return R::failure(proof.error());
  return R::success(std::move(result));
}

clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>
open_windows_target_recovery_boot_publication(
    std::unique_ptr<IWindowsEspBcdXmlStagedPair> staged,
    ICloneSourceWinReSnapshot& source, std::wstring_view active_set,
    const EspBcdXmlTargetBinding& target,
    const std::array<std::wstring,3>& volume_names,
    IWinReRegistrationTargetGuard& target_guard) {
  using R=Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>;
  const auto* pair=dynamic_cast<const WindowsEspBcdXmlStagedPair*>(staged.get());
  if(!pair || &pair->source_!=&source || &pair->guard_!=&target_guard ||
      active_set.empty() || !equal_text(pair->active_set_,active_set) ||
      !equal_text(pair->content_.snapshot_set_id,active_set) ||
      static_cast<bool>(source.recovery_xml())!=pair->plan_.recovery_xml.has_value())
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  const auto* edit=dynamic_cast<const WindowsEspBcdEditedStore*>(pair->stage_.get());
  const auto* inputs=dynamic_cast<const WindowsWinReRecoveryInputs*>(pair->target_.get());
  if(!edit || !inputs || !same_target_binding(pair->plan_.target,target) ||
      !same_target_binding(edit->roles_.target,target))
    return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  const auto* work=dynamic_cast<const WindowsEspBcdWorkCopy*>(edit->source_->source_->source_.get());
  if(!work || !work->target_recovery_ || !same_target_binding(*work->target_recovery_,target) ||
      !work->owned_by_target_guard(target_guard) || &work->scratch_guard_!=&target_guard ||
      !equal_text(work->request_.target.directory.volume_name,volume_names[0]) ||
      !equal_text(work->request_.scratch.directory.volume_name,volume_names[2]) ||
      !equal_text(inputs->request_.directories[0].volume_name,volume_names[1]) ||
      !equal_text(inputs->request_.directories[1].volume_name,volume_names[2]))
    return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  return open_windows_esp_bcd_xml_owned_publication(std::move(staged),target_guard);
}

clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_metadata(const WindowsClonedWinRePreparationRequest& request,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<WindowsWinRePreparedMetadata>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase) {
    error.operation=L"WinRE cloned preparation/"+std::wstring(phase)+L": "+error.operation;
    return R::failure(std::move(error));
  };
  const auto& source=request.source;
  if(source.enablement!=WinReEnablement::enabled || !source.source.is_system_disk ||
      !source.registered_partition_offset || !source.registered_path_kind ||
      source.windows_partition_offset!=request.directories[1].location.starting_offset ||
      *source.registered_partition_offset!=request.directories[2].location.starting_offset ||
      std::none_of(request.transaction_id.begin(),request.transaction_id.end(),[](auto b){return b!=std::byte{};}) ||
      !request.directories[1].relative_directory.empty() || !request.directories[2].relative_directory.empty())
    return fail(rejected(ERROR_INVALID_PARAMETER),L"source policy");
  const auto selection=clonecore::validate_clone_selection(source.source,source.source,request.target,request.target);
  if(!selection)return fail(selection.error(),L"source and target separation");
  const auto path_kind=*source.registered_path_kind;
  if((path_kind!=WinReRegisteredPathKind::recovery_windows_re &&
      path_kind!=WinReRegisteredPathKind::windows_system32_recovery) ||
      !equal_text(request.logical.recovery_directory,path_kind==WinReRegisteredPathKind::recovery_windows_re?
          L"\\Recovery\\WindowsRE":L"\\Windows\\System32\\Recovery") ||
      (path_kind==WinReRegisteredPathKind::windows_system32_recovery &&
       !same_volume_binding(request.directories[1],request.directories[2])))
    return fail(rejected(ERROR_INVALID_PARAMETER),L"registered placement");
  for(const auto& binding:request.directories) {
    const auto& range=binding.location;
    if(!valid_volume(binding.volume_name) || binding.volume_serial_number==0U ||
        range.disk_number!=request.target.disk_number || !equal_text(range.file_system,L"NTFS") ||
        range.starting_offset==0U || range.extent_length==0U ||
        range.starting_offset>request.target.size_bytes || range.extent_length>request.target.size_bytes-range.starting_offset)
      return fail(rejected(ERROR_INVALID_PARAMETER),L"target volume arguments");
  }
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  // This bounded review grants no write/restart authority. Every consumer below
  // must reacquire exact identity/hash and retain its own verified file handles.
  const auto review=[&](const WinReMetadataDirectoryBinding& binding,
      std::wstring_view leaf,std::uint64_t maximum)->Result<WinReMetadataFile> {
    using F=Result<WinReMetadataFile>;
    auto checked=guard.revalidate_target();if(!checked)return F::failure(checked.error());
    checked=verify_target(request.target);if(!checked)return F::failure(checked.error());
    HeldRole role;role.binding=binding;
    checked=acquire_directory(role,false,false);if(!checked)return F::failure(checked.error());
    checked=guard.revalidate_target();if(!checked)return F::failure(checked.error());
    const auto path=role.parent_path+L"\\"+std::wstring(leaf);
    UniqueHandle file(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!file)return F::failure(os_error());
    auto observed=observe_file(file.get(),maximum);if(!observed)return F::failure(observed.error());
    const auto actual_path=final_path(file.get());if(!actual_path)return F::failure(actual_path.error());
    if(observed.value().identity.length==0U || observed.value().identity.volume_serial_number!=binding.volume_serial_number ||
        !equal_text(actual_path.value(),path))return F::failure(rejected(ERROR_FILE_INVALID));
    checked=guard.revalidate_target();if(!checked)return F::failure(checked.error());
    checked=verify_target(request.target);if(!checked)return F::failure(checked.error());
    checked=verify_volume(role);if(!checked)return F::failure(checked.error());
    for(std::size_t i=0;i<role.directories.size();++i) {
      checked=verify_directory(role.directories[i].get(),role.directory_paths[i],binding.volume_serial_number);
      if(!checked)return F::failure(checked.error());
    }
    checked=guard.revalidate_target();if(!checked)return F::failure(checked.error());
    return observed;
  };
  WindowsWinReRecoveryInputsRequest recovery;
  recovery.target=request.target;
  recovery.directories={request.directories[1],request.directories[2]};
  recovery.directories[0].relative_directory=L"Windows\\System32\\Recovery";
  recovery.directories[1].relative_directory=request.logical.recovery_directory.substr(1U);
  for(std::size_t i=0;i<3U;++i) {
    auto file=review(recovery.directories[i==0U?0U:1U],recovery_input_names[i],recovery_input_limits[i]);
    if(!file)return fail(file.error(),L"fixed recovery input review");
    recovery.reviewed[i]=file.take_value();
  }
  auto inputs=open_windows_winre_recovery_inputs(recovery,guard);
  if(!inputs)return fail(inputs.error(),L"recovery ownership");
  // Legacy preparation-only diagnostics may omit source content. The product
  // finalizer requires it before mounting; compare only physically held target
  // inputs here, before any BCD/XML stage or process can be created.
  if(source.snapshot_content) {
    proof=verify_clone_source_winre_snapshot_content(*source.snapshot_content,recovery.reviewed);
    if(!proof)return fail(proof.error(),L"source snapshot content mismatch");
  }
  const auto before=inspect_winre_xml_binding(inputs.value()->xml_snapshot());
  if(!before)return fail(before.error(),L"held prior XML");
  const auto bcd=review(request.directories[0],L"BCD",16ULL*1024ULL*1024ULL);
  if(!bcd)return fail(bcd.error(),L"fixed BCD review");
  WindowsWinReBcdStageRequest stage_request{request.transaction_id,request.target,
      request.directories,bcd.value(),request.logical};
  auto stage=prepare_windows_winre_bcd_stage(stage_request,guard);
  if(!stage)return fail(stage.error(),L"owned BCD stage");
  auto prepared=prepare_windows_winre_metadata_pair(stage.take_value(),inputs.take_value(),before.value(),guard);
  if(!prepared)return fail(prepared.error(),L"coherent held preparation");
  return prepared;
}

namespace {
Result<std::unique_ptr<WindowsWinReMetadataSession>> open_context(
    const WinReMetadataPlan& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding, 2>& directories,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<WindowsWinReMetadataSession>>;
  const auto prepared=serialize_winre_metadata_record({plan,WinReMetadataRecordState::prepared,false});
  if(!prepared)return R::failure(prepared.error());
  if(directories[0].location.disk_number!=target.disk_number ||
      directories[1].location.disk_number!=target.disk_number ||
      std::none_of(plan.transaction_id.begin(),plan.transaction_id.end(),[](auto b){return b!=std::byte{};}))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  auto proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
  proof=verify_target(target);if(!proof)return R::failure(proof.error());
  std::array<HeldRole,2> roles;
  for(std::size_t i=0;i<2U;++i){roles[i].binding=directories[i];
    const auto& range=directories[i].location;
    if(range.starting_offset>target.size_bytes || range.extent_length>target.size_bytes-range.starting_offset)
      return R::failure(rejected(ERROR_INVALID_PARAMETER));
    proof=guard.revalidate_target();if(!proof)return R::failure(proof.error());
    auto held=acquire_role(roles[i],plan,i);if(!held)return R::failure(held.error());}
  auto session=std::make_unique<WindowsWinReMetadataSession>(std::move(roles),target,guard,prepared.value());
  auto observed=session->observe();if(!observed)return R::failure(observed.error());
  return R::success(std::move(session));
}
}  // namespace
clonecore::Result<std::unique_ptr<IWindowsWinReBcdStage>>
prepare_windows_winre_bcd_stage(const WindowsWinReBcdStageRequest& request,
    IWinReRegistrationTargetGuard& guard,IExecutableTrustVerifier& trust,IProcessRunner& runner) {
  using R=Result<std::unique_ptr<IWindowsWinReBcdStage>>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"WinRE BCD stage/"+std::wstring(phase)+L": "+error.operation;return R::failure(std::move(error));};
  if(request.target.is_system_disk||request.reviewed_bcd.identity.length<4096U||request.reviewed_bcd.identity.length>16U*1024U*1024U||
      std::none_of(request.transaction_id.begin(),request.transaction_id.end(),[](auto b){return b!=std::byte{};})||
      !request.directories[1].relative_directory.empty()||!request.directories[2].relative_directory.empty())return fail(rejected(ERROR_INVALID_PARAMETER),L"arguments");
  // This native stage owns NTFS directory transactions only. A GPT/UEFI ESP
  // needs a separate FAT32 owner before any private BCD work is created.
  if(request.logical.firmware==BcdBootFirmware::uefi)
    return fail(rejected(ERROR_NOT_SUPPORTED),L"UEFI ESP stage ownership");
  for(const auto& binding:request.directories){const auto& range=binding.location;
    if(range.disk_number!=request.target.disk_number||!equal_text(range.file_system,L"NTFS")||
        range.starting_offset>request.target.size_bytes||range.extent_length>request.target.size_bytes-range.starting_offset)
      return fail(rejected(ERROR_INVALID_PARAMETER),L"volume arguments");}
  auto proof=guard.revalidate_target();if(!proof)return fail(proof.error(),L"initial guard");
  proof=stage_physical_binding(request);if(!proof)return fail(proof.error(),L"initial target");
  auto context=std::make_unique<WindowsWinReBcdStage>(request,guard);
  for(std::size_t i=0;i<3U;++i){context->roles_[i].binding=request.directories[i];
    proof=guard.revalidate_target();if(!proof)return fail(proof.error(),L"directory guard");
    proof=acquire_directory(context->roles_[i],i!=0U,i==0U,i==0U);if(!proof)return fail(proof.error(),L"directory hold");}
  auto& role=context->roles_[0];WinReMetadataPlan names;names.transaction_id=request.transaction_id;
  role.names=file_names(names,0U);context->final_stage_path_=role.parent_path+L"\\"+role.names[1];
  context->work_path_=role.parent_path+L"\\"+role.names[1].substr(0U,role.names[1].size()-4U)+L".work";
  context->logical_=request.logical;
  for(std::size_t i=1U;i<3U;++i){auto native=native_volume_name(context->roles_[i].binding);if(!native)return fail(native.error(),L"native volume");
    (i==1U?context->logical_.windows_native_volume:context->logical_.recovery_native_volume)=native.take_value();}
  proof=context->physical();if(!proof)return fail(proof.error(),L"held target");
  const auto live_path=role.parent_path+L"\\BCD";
  context->live_=UniqueHandle(CreateFileW(live_path.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->live_)return fail(os_error(),L"live hold");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"reviewed live");
  auto original=bcd_bytes(context->live_.get());if(!original)return fail(original.error(),L"live bytes");
  auto planned=build_winre_bcd_stage_plan(original.value(),context->logical_);if(!planned)return fail(planned.error(),L"logical plan");
  context->plan_=planned.take_value();
  std::vector<wchar_t> system(32768U);const UINT system_size=GetSystemDirectoryW(system.data(),static_cast<UINT>(system.size()));
  if(system_size==0U||system_size>=system.size())return fail(os_error(),L"current System32");
  const std::wstring system_directory(system.data(),system_size),executable=system_directory+L"\\bcdedit.exe";
  UniqueHandle executable_hold(CreateFileW(executable.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!executable_hold)return fail(os_error(),L"executable hold");
  FILE_ATTRIBUTE_TAG_INFO exe_attributes{};
  if(!GetFileInformationByHandleEx(executable_hold.get(),FileAttributeTagInfo,&exe_attributes,sizeof(exe_attributes)))return fail(os_error(),L"executable attributes");
  if((exe_attributes.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0U)return fail(rejected(ERROR_FILE_INVALID),L"executable kind");
  proof=trust.verify_microsoft_signed(executable);if(!proof)return fail(proof.error(),L"signature");
  for(const auto& name:{role.names[1],role.names[2]}){
    const auto path=role.parent_path+L"\\"+name;
    UniqueHandle existing(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(existing)return fail(rejected(ERROR_FILE_EXISTS),L"foreign stage or backup");
    const auto code=GetLastError();if(code!=ERROR_FILE_NOT_FOUND)return fail(rejected(code),L"stage absence");
  }
  StageSecurity directory_security,file_security;
  proof=directory_security.create(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)");if(!proof)return fail(proof.error(),L"directory ACL");
  proof=file_security.create(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");if(!proof)return fail(proof.error(),L"file ACL");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"create guard");
  if(!CreateDirectoryW(context->work_path_.c_str(),&directory_security.attributes))return fail(os_error(),L"create private directory");
  context->private_=UniqueHandle(CreateFileW(context->work_path_.c_str(),FILE_READ_ATTRIBUTES|FILE_TRAVERSE|FILE_ADD_FILE|READ_CONTROL|SYNCHRONIZE,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->private_)return fail(os_error(),L"private directory hold");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"private directory proof");
  context->current_stage_path_=context->work_path_+L"\\BCD";
  UniqueHandle writer(CreateFileW(context->current_stage_path_.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,
      &file_security.attributes,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
  if(!writer)return fail(os_error(),L"create working BCD");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"copy guard");
  DWORD written{};
  if(!WriteFile(writer.get(),original.value().data(),static_cast<DWORD>(original.value().size()),&written,nullptr))return fail(os_error(),L"copy");
  if(written!=original.value().size())return fail(rejected(ERROR_WRITE_FAULT),L"short copy");
  if(!FlushFileBuffers(writer.get()))return fail(os_error(),L"copy flush");
  auto copied=bcd_bytes(writer.get());if(!copied)return fail(copied.error(),L"copy readback");
  if(copied.value()!=original.value())return fail(rejected(ERROR_CRC),L"copy comparison");
  auto created=detail::metadata_file_identity(writer.get());if(!created)return fail(created.error(),L"created identity");context->created_=created.value();
  context->working_hold_=UniqueHandle(CreateFileW(context->current_stage_path_.c_str(),FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->working_hold_)return fail(os_error(),L"working continuity");
  writer.reset();proof=context->revalidate();if(!proof)return fail(proof.error(),L"working proof");
  std::size_t step{};
  for(const auto& tail:context->plan_.command_tails){
    proof=context->revalidate();if(!proof)return fail(proof.error(),L"before child");
    std::vector<std::wstring> arguments{L"/store",context->current_stage_path_};arguments.insert(arguments.end(),tail.begin(),tail.end());
    auto child=runner.run(executable,arguments,system_directory);++step;
    if(!child)return fail(child.error(),L"terminal child "+std::to_wstring(step));
    proof=context->revalidate();if(!proof)return fail(proof.error(),L"after child");
    if(child.value().exit_code!=0U)return fail(rejected(child.value().exit_code),L"child exit "+std::to_wstring(step));
  }
  UniqueHandle continuity(CreateFileW(context->current_stage_path_.c_str(),FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!continuity)return fail(os_error(),L"seal continuity");
  auto continuity_id=detail::metadata_file_identity(continuity.get());if(!continuity_id)return fail(continuity_id.error(),L"seal continuity identity");
  if(!same_object(continuity_id.value(),context->created_))return fail(rejected(ERROR_FILE_INVALID),L"seal continuity object");
  context->working_hold_.reset();
  context->stage_=UniqueHandle(CreateFileW(context->current_stage_path_.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!context->stage_)return fail(os_error(),L"exclusive seal");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"sealed identity");
  auto final_bytes=bcd_bytes(context->stage_.get());if(!final_bytes)return fail(final_bytes.error(),L"sealed bytes");
  proof=validate_prepared_winre_bcd_stage(final_bytes.value(),context->plan_);if(!proof)return fail(proof.error(),L"generated profile readback");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"flush guard");
  if(!FlushFileBuffers(context->stage_.get())||!FlushFileBuffers(role.volume.get()))return fail(os_error(),L"target file and volume flush");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"transfer guard");
  proof=detail::metadata_rename_no_replace(context->stage_.get(),role.directories.back().get(),role.names[1]);
  if(!proof)return fail(proof.error(),L"no-replace stage transfer");
  context->current_stage_path_=context->final_stage_path_;
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"transferred target guard");
  if(!FlushFileBuffers(context->stage_.get())||!FlushFileBuffers(role.volume.get()))return fail(os_error(),L"transferred file and volume flush");
  auto sealed=observe_file(context->stage_.get(),16U*1024U*1024U);if(!sealed)return fail(sealed.error(),L"sealed observation");
  context->replacement_=sealed.take_value();context->sealed_=true;
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"final target and identities");
  UniqueHandle independent(CreateFileW(context->final_stage_path_.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!independent)return fail(os_error(),L"independent readback");
  auto reread=observe_file(independent.get(),16U*1024U*1024U);if(!reread)return fail(reread.error(),L"independent hash");
  if(!same_file(reread.value(),context->replacement_)||!equivalent_bcd_store_file_identity(reread.value().identity,context->replacement_.identity))return fail(rejected(ERROR_FILE_INVALID),L"independent exact object");
  proof=context->revalidate();if(!proof)return fail(proof.error(),L"return guard");
  return R::success(std::move(context));
}

clonecore::Result<std::unique_ptr<IWinReMetadataSession>>
open_windows_winre_metadata_session(const WinReMetadataPlan& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard) {
  auto context=open_context(plan,target,directories,guard);
  if(!context)return Result<std::unique_ptr<IWinReMetadataSession>>::failure(context.error());
  return Result<std::unique_ptr<IWinReMetadataSession>>::success(context.take_value());
}
clonecore::Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>
handoff_windows_winre_bcd_stage(std::unique_ptr<IWindowsWinReBcdStage> stage,
    const WinReMetadataPlan& plan,const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>;
  auto* native=dynamic_cast<WindowsWinReBcdStage*>(stage.get());
  if(!native||!native->sealed_||!native->live_||!native->stage_||
      &guard!=&native->guard_||plan.transaction_id!=native->request_.transaction_id||
      !plan.files[0].prior||!same_file(*plan.files[0].prior,native->prior())||
      !equivalent_bcd_store_file_identity(plan.files[0].prior->identity,native->prior().identity)||
      !same_file(plan.files[0].replacement,native->replacement())||
      !equivalent_bcd_store_file_identity(plan.files[0].replacement.identity,native->replacement().identity))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  const auto& retained=native->request_.target;
  auto proof=clonecore::validate_stable_identity(retained,target,L"WinRE BCD handoff target");
  if(!proof)return R::failure(proof.error());
  if(target.disk_number!=retained.disk_number||target.is_system_disk!=retained.is_system_disk)
    return R::failure(rejected(ERROR_DEVICE_NOT_CONNECTED));
  const auto& bcd=native->roles_[0].binding;const auto& supplied=directories[0];
  if(!equal_text(bcd.volume_name,supplied.volume_name)||bcd.volume_serial_number!=supplied.volume_serial_number||
      !equal_text(bcd.relative_directory,supplied.relative_directory)||
      bcd.location.disk_number!=supplied.location.disk_number||
      bcd.location.starting_offset!=supplied.location.starting_offset||
      bcd.location.extent_length!=supplied.location.extent_length||
      !equal_text(bcd.location.file_system,supplied.location.file_system))
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  const auto encoded=serialize_winre_metadata_record({plan,WinReMetadataRecordState::prepared,false});
  if(!encoded)return R::failure(encoded.error());
  const auto& xml_range=directories[1].location;
  if(xml_range.disk_number!=target.disk_number||xml_range.starting_offset>target.size_bytes||
      xml_range.extent_length>target.size_bytes-xml_range.starting_offset)
    return R::failure(rejected(ERROR_INVALID_PARAMETER));
  proof=native->revalidate();if(!proof)return R::failure(proof.error());
  std::array<HeldRole,2> roles;roles[0].binding=bcd;
  roles[0].parent_path=native->roles_[0].parent_path;roles[0].names=native->roles_[0].names;
  const auto duplicate=[](HANDLE original)->Result<UniqueHandle>{
    HANDLE copy=INVALID_HANDLE_VALUE;
    if(!DuplicateHandle(GetCurrentProcess(),original,GetCurrentProcess(),&copy,0U,FALSE,DUPLICATE_SAME_ACCESS))
      return Result<UniqueHandle>::failure(os_error());
    return Result<UniqueHandle>::success(UniqueHandle(copy));
  };
  auto volume=duplicate(native->roles_[0].volume.get());if(!volume)return R::failure(volume.error());
  roles[0].volume=volume.take_value();
  for(const auto& directory:native->roles_[0].directories){
    auto copy=duplicate(directory.get());if(!copy)return R::failure(copy.error());
    roles[0].directories.push_back(copy.take_value());
  }
  roles[1].binding=directories[1];
  proof=acquire_role(roles[1],plan,1U);if(!proof)return R::failure(proof.error());
  proof=native->revalidate();if(!proof)return R::failure(proof.error());
  // No BCD CreateFile/open/close operation occurs at this ownership boundary.
  // The same kernel file objects protect both live and stage throughout.
  roles[0].files.push_back({std::move(native->live_),native->prior()});
  roles[0].files.push_back({std::move(native->stage_),native->replacement()});
  std::unique_ptr<WindowsWinReBcdStage> keeper(static_cast<WindowsWinReBcdStage*>(stage.release()));
  auto session=std::make_unique<WindowsWinReMetadataSession>(std::move(roles),target,guard,encoded.value(),std::move(keeper));
  auto observed=session->observe();if(!observed)return R::failure(observed.error());
  return R::success(std::move(session));
}
clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_winre_metadata_pair(std::unique_ptr<IWindowsWinReBcdStage> stage,
    std::unique_ptr<IWindowsWinReRecoveryInputs> inputs,const WinReXmlBinding& expected_before,
    IWinReRegistrationTargetGuard& guard) {
  using R=Result<WindowsWinRePreparedMetadata>;
  const auto fail=[](clonecore::Error error,std::wstring_view phase){
    error.operation=L"WinRE coherent preparation/"+std::wstring(phase)+L": "+error.operation;
    return R::failure(std::move(error));};
  auto* bcd=dynamic_cast<WindowsWinReBcdStage*>(stage.get());
  auto* recovery=dynamic_cast<WindowsWinReRecoveryInputs*>(inputs.get());
  if(!bcd||!recovery||!bcd->sealed_||!bcd->live_||!bcd->stage_||
      &bcd->guard_!=&guard||&recovery->guard_!=&guard||
      std::any_of(recovery->files_.begin(),recovery->files_.end(),[](const auto& file){return !file;}))
    return fail(rejected(ERROR_INVALID_PARAMETER),L"native ownership");
  auto proof=clonecore::validate_stable_identity(bcd->request_.target,recovery->request_.target,L"WinRE coherent target");
  if(!proof)return fail(proof.error(),L"target identity");
  if(bcd->request_.target.disk_number!=recovery->request_.target.disk_number||
      bcd->request_.target.is_system_disk!=recovery->request_.target.is_system_disk||
      !same_volume_binding(bcd->roles_[1].binding,recovery->roles_[0].binding)||
      !same_volume_binding(bcd->roles_[2].binding,recovery->roles_[1].binding)||
      !equal_text(recovery->roles_[0].binding.relative_directory,L"Windows\\System32\\Recovery")||
      bcd->plan_.binding.recovery_directory.empty()||
      !equal_text(recovery->roles_[1].binding.relative_directory,bcd->plan_.binding.recovery_directory.substr(1U)))
    return fail(rejected(ERROR_INVALID_PARAMETER),L"Windows and payload placement");
  const auto revalidate=[&]()->Status{auto result=bcd->revalidate();return result?recovery->revalidate():result;};
  proof=revalidate();if(!proof)return fail(proof.error(),L"held target");
  auto target_xml=build_winre_xml_target_binding(bcd->plan_.binding,bcd->roles_[2].binding.location.starting_offset);
  if(!target_xml)return fail(target_xml.error(),L"target XML fields");
  auto xml=rewrite_winre_xml_for_target(recovery->xml_snapshot(),expected_before,target_xml.value());
  if(!xml)return fail(xml.error(),L"reviewed XML adaptation");
  WinReMetadataPlan plan;plan.transaction_id=bcd->request_.transaction_id;
  plan.files[0]={bcd->prior(),bcd->replacement()};
  std::array<HeldRole,2> roles;
  auto bcd_role=duplicate_physical_role(bcd->roles_[0]);if(!bcd_role)return fail(bcd_role.error(),L"BCD physical transfer");
  roles[0]=bcd_role.take_value();roles[1].binding=recovery->roles_[0].binding;
  proof=acquire_directory(roles[1]);if(!proof)return fail(proof.error(),L"XML parent capability");
  roles[1].names=file_names(plan,1U);
  const auto live_path=roles[1].parent_path+L"\\"+roles[1].names[0];
  const auto new_path=roles[1].parent_path+L"\\"+roles[1].names[1];
  const auto journal=roles[0].parent_path+L"\\"+roles[0].names[1].substr(0U,roles[0].names[1].size()-4U)+L".journal";
  for(const auto& path:{new_path,roles[1].parent_path+L"\\"+roles[1].names[2],journal}){
    proof=revalidate();if(!proof)return fail(proof.error(),L"absence guard");
    UniqueHandle existing(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(existing)return fail(rejected(ERROR_FILE_EXISTS),L"foreign XML stage backup or journal");
    const auto code=GetLastError();if(code!=ERROR_FILE_NOT_FOUND)return fail(rejected(code),L"absence proof");
  }
  StageSecurity security;proof=security.create(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");
  if(!proof)return fail(proof.error(),L"XML security");
  proof=revalidate();if(!proof)return fail(proof.error(),L"XML create guard");
  UniqueHandle staged(CreateFileW(new_path.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
      FILE_SHARE_READ,&security.attributes,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
  if(!staged)return fail(os_error(),L"XML create new");
  proof=revalidate();if(!proof)return fail(proof.error(),L"XML write guard");
  DWORD n{};
  if(!WriteFile(staged.get(),xml.value().data(),static_cast<DWORD>(xml.value().size()),&n,nullptr))return fail(os_error(),L"XML write");
  if(n!=xml.value().size())return fail(rejected(ERROR_WRITE_FAULT),L"XML short write");
  proof=revalidate();if(!proof)return fail(proof.error(),L"XML flush guard");
  if(!FlushFileBuffers(staged.get())||!FlushFileBuffers(roles[1].volume.get()))return fail(os_error(),L"XML file and target volume flush");
  LARGE_INTEGER zero{};
  if(!SetFilePointerEx(staged.get(),zero,nullptr,FILE_BEGIN))return fail(os_error(),L"XML readback seek");
  std::vector<std::byte> readback(xml.value().size());
  if(!ReadFile(staged.get(),readback.data(),static_cast<DWORD>(readback.size()),&n,nullptr))return fail(os_error(),L"XML readback");
  if(n!=readback.size()||readback!=xml.value())return fail(rejected(ERROR_CRC),L"XML exact readback");
  auto replacement=observe_file(staged.get(),256U*1024U);if(!replacement)return fail(replacement.error(),L"XML sealed identity");
  auto path=final_path(staged.get());if(!path)return fail(path.error(),L"XML stage path");
  if(replacement.value().identity.volume_serial_number!=roles[1].binding.volume_serial_number||!equal_text(path.value(),new_path))
    return fail(rejected(ERROR_FILE_INVALID),L"XML sealed binding");
  plan.files[1]={recovery->request_.reviewed[0],replacement.take_value()};
  const auto encoded=serialize_winre_metadata_record({plan,WinReMetadataRecordState::prepared,false});
  if(!encoded)return fail(encoded.error(),L"complete metadata plan");
  proof=revalidate();if(!proof)return fail(proof.error(),L"XML continuity guard");
  // Retain the original kernel object across the rights transition. A foreign
  // mutation, rename or writer in this interval cannot be adopted: the sealed
  // handle must match the still-live object AND every reviewed identity/hash.
  UniqueHandle continuity(CreateFileW(live_path.c_str(),FILE_READ_ATTRIBUTES|SYNCHRONIZE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!continuity)return fail(os_error(),L"XML continuity hold");
  auto continuity_id=detail::metadata_file_identity(continuity.get());if(!continuity_id)return fail(continuity_id.error(),L"XML continuity identity");
  if(!equivalent_bcd_store_file_identity(continuity_id.value(),recovery->request_.reviewed[0].identity))
    return fail(rejected(ERROR_FILE_INVALID),L"XML continuity match");
  recovery->files_[0].reset();
  UniqueHandle prior(CreateFileW(live_path.c_str(),GENERIC_READ|GENERIC_WRITE|DELETE|SYNCHRONIZE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!prior)return fail(os_error(),L"XML publication capability");
  auto observed=observe_file(prior.get(),64U*1024U);if(!observed)return fail(observed.error(),L"XML reseal hash");
  path=final_path(prior.get());if(!path)return fail(path.error(),L"XML reseal path");
  if(!same_object(observed.value().identity,continuity_id.value())||
      !same_file(observed.value(),*plan.files[1].prior)||
      !equivalent_bcd_store_file_identity(observed.value().identity,plan.files[1].prior->identity)||!equal_text(path.value(),live_path))
    return fail(rejected(ERROR_FILE_INVALID),L"XML same reviewed object after transition");
  proof=revalidate();if(!proof)return fail(proof.error(),L"final held proof");
  roles[0].files.push_back({std::move(bcd->live_),bcd->prior()});
  roles[0].files.push_back({std::move(bcd->stage_),bcd->replacement()});
  roles[1].files.push_back({std::move(prior),*plan.files[1].prior});
  roles[1].files.push_back({std::move(staged),plan.files[1].replacement});
  const auto target=bcd->request_.target;
  std::unique_ptr<WindowsWinReBcdStage> bcd_keeper(static_cast<WindowsWinReBcdStage*>(stage.release()));
  std::unique_ptr<WindowsWinReRecoveryInputs> inputs_keeper(static_cast<WindowsWinReRecoveryInputs*>(inputs.release()));
  auto session=std::make_unique<WindowsWinReMetadataSession>(std::move(roles),target,guard,encoded.value(),std::move(bcd_keeper),std::move(inputs_keeper));
  auto snapshot=session->observe();if(!snapshot)return fail(snapshot.error(),L"transferred namespace and files");
  return R::success(WindowsWinRePreparedMetadata{std::move(plan),std::move(session)});
}

clonecore::Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>
open_windows_winre_metadata_transaction(const WinReMetadataPlan& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard) {
  auto context=open_context(plan,target,directories,guard);
  if(!context)return Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>::failure(context.error());
  return Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>::success(context.take_value());
}
}  // namespace ytec::bootrepair
