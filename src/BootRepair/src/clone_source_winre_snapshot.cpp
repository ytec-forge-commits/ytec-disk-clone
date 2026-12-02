#include "ytec/bootrepair/clone_source_winre_snapshot.h"
#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include "ytec/clonecore/unique_handle.h"
#include "windows_metadata_primitives.h"

#include <Windows.h>
#include <objbase.h>
#include <winioctl.h>
#include <algorithm>
#include <cwctype>
#include <cstring>

namespace ytec::bootrepair {
namespace {
clonecore::Error unavailable() {
  return {.code=clonecore::ErrorCode::verification_failed,.native_code=ERROR_INVALID_DATA,
      .operation=L"Source WinRE snapshot",
      .message=L"コピー元とSnapshot回復入力の対応を確認できません。 / Source and snapshot recovery inputs are not verified."};
}
bool equal(std::wstring_view a,std::wstring_view b) {
  return a.size()==b.size() && _wcsnicmp(a.data(),b.data(),a.size())==0;
}
bool nonzero_guid(std::wstring_view text) {
  if(text.size()!=38U || text.front()!=L'{' || text.back()!=L'}')return false;
  for(std::size_t i=1U;i<37U;++i) {
    if(i==9U || i==14U || i==19U || i==24U){if(text[i]!=L'-')return false;}
    else if(std::wstring_view(L"0123456789abcdefABCDEF").find(text[i])==std::wstring_view::npos)return false;
  }
  GUID id{};const std::wstring value(text);
  return SUCCEEDED(CLSIDFromString(value.c_str(),&id)) && !IsEqualGUID(id,GUID_NULL);
}
bool original_volume(std::wstring_view value) {
  return value.size()==49U && value.starts_with(L"\\\\?\\Volume") && value.back()==L'\\' &&
      nonzero_guid(value.substr(10U,38U));
}
bool snapshot_device(std::wstring_view value) {
  constexpr std::wstring_view prefix=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy";
  if(!value.starts_with(prefix) || value.size()<=prefix.size() || value.size()>prefix.size()+20U)return false;
  const auto digits=value.substr(prefix.size());
  return digits.front()!=L'0' && std::all_of(digits.begin(),digits.end(),[](auto c){return c>=L'0' && c<=L'9';});
}
std::optional<std::uint32_t> mbr_signature(std::wstring_view value) {
  if(value.size()!=10U || !equal(value.substr(0U,2U),L"0x"))return {};
  std::uint32_t result{};
  for(auto c:value.substr(2U)) {
    const auto position=std::wstring_view(L"0123456789abcdef").find(static_cast<wchar_t>(std::towlower(c)));
    if(position==std::wstring_view::npos)return {};
    result=(result<<4U)|static_cast<std::uint32_t>(position);
  }
  return result?std::optional(result):std::nullopt;
}
}
clonecore::Status validate_clone_source_winre_snapshot_content(const CloneSourceWinReSnapshotContent& source) {
  if(!nonzero_guid(source.snapshot_set_id))return clonecore::Status::failure(unavailable());
  constexpr std::array<std::uint64_t,3> limits{65536U,32ULL*1024U*1024U*1024U,64ULL*1024U*1024U};
  for(std::size_t i=0;i<source.files.size();++i) {
    const auto& file=source.files[i];
    if(file.length==0U || file.length>limits[i] ||
        std::all_of(file.sha256.begin(),file.sha256.end(),[](auto b){return b==std::byte{};}))
      return clonecore::Status::failure(unavailable());
  }
  return clonecore::success_status();
}
clonecore::Status verify_clone_source_winre_snapshot_content(
    const CloneSourceWinReSnapshotContent& source,
    const std::array<WinReMetadataFile, 3>& target) {
  const auto valid=validate_clone_source_winre_snapshot_content(source);if(!valid)return valid;
  for(std::size_t i=0;i<source.files.size();++i)
    if(source.files[i].length!=target[i].identity.length || source.files[i].sha256!=target[i].sha256)
      return clonecore::Status::failure(unavailable());
  return clonecore::success_status();
}
clonecore::Result<CloneSourceWinReSnapshotPlan>
build_clone_source_winre_snapshot_plan(const CloneSourceWinReSnapshotRequest& r) {
  using R=clonecore::Result<CloneSourceWinReSnapshotPlan>;
  const auto valid=validate_clone_source_winre_state(r.source,r.reviewed_source);
  if(!valid)return R::failure(valid.error());
  if(r.source.enablement!=WinReEnablement::enabled || !r.source.registered_partition_offset ||
      !r.source.registered_path_kind || !nonzero_guid(r.snapshot_set_id))return R::failure(unavailable());
  const std::array<std::uint64_t,2> offsets{r.source.windows_partition_offset,*r.source.registered_partition_offset};
  for(std::size_t i=0;i<2U;++i) {
    const auto& v=r.volumes[i];
    const auto p=std::find_if(r.reviewed_source.partitions.begin(),r.reviewed_source.partitions.end(),
        [&](const auto& part){return part.offset_bytes==offsets[i];});
    if(p==r.reviewed_source.partitions.end() || v.partition_offset!=offsets[i] || v.length!=p->size_bytes ||
        !original_volume(v.original_volume_name) || !snapshot_device(v.snapshot_device_path) ||
        !nonzero_guid(v.snapshot_id) || !nonzero_guid(v.provider_id) || v.creation_timestamp<=0)
      return R::failure(unavailable());
  }
  const auto& a=r.volumes[0];const auto& b=r.volumes[1];
  if(offsets[0]==offsets[1]) {
    if(!equal(a.original_volume_name,b.original_volume_name) || !equal(a.snapshot_device_path,b.snapshot_device_path) ||
        !equal(a.snapshot_id,b.snapshot_id) || !equal(a.provider_id,b.provider_id) || a.creation_timestamp!=b.creation_timestamp)
      return R::failure(unavailable());
  }else if(equal(a.original_volume_name,b.original_volume_name) || equal(a.snapshot_device_path,b.snapshot_device_path) ||
      equal(a.snapshot_id,b.snapshot_id))return R::failure(unavailable());
  CloneSourceWinReSnapshotPlan plan;
  auto& location=plan.expected_location;
  location.partition_offset=offsets[1];
  location.location_path=*r.source.registered_path_kind==WinReRegisteredPathKind::recovery_windows_re?
      L"\\Recovery\\WindowsRE":L"\\Windows\\System32\\Recovery";
  if(r.reviewed_source.partition_style==diskmodel::PartitionStyle::mbr) {
    const auto signature=mbr_signature(r.reviewed_source.disk_identifier);
    if(!signature)return R::failure(unavailable());
    location.mbr_signature=*signature;
    location.location_guid=L"{00000000-0000-0000-0000-000000000000}";
  }else if(r.reviewed_source.partition_style==diskmodel::PartitionStyle::gpt &&
      nonzero_guid(r.reviewed_source.disk_identifier)) {
    location.location_guid=r.reviewed_source.disk_identifier;
  }else return R::failure(unavailable());
  plan.paths={a.snapshot_device_path+L"\\Windows\\System32\\Recovery\\ReAgent.xml",
      b.snapshot_device_path+location.location_path+L"\\Winre.wim",
      b.snapshot_device_path+location.location_path+L"\\boot.sdi"};
  return R::success(std::move(plan));
}
namespace {
using clonecore::Result;
using clonecore::Status;
using clonecore::UniqueHandle;
clonecore::Error os_error() {
  return clonecore::make_win32_error(clonecore::ErrorCode::io_failed,L"Source WinRE snapshot",GetLastError());
}
Result<std::wstring> final_nt_path(HANDLE handle) {
  constexpr DWORD flags=FILE_NAME_NORMALIZED|VOLUME_NAME_NT;
  const auto length=GetFinalPathNameByHandleW(handle,nullptr,0U,flags);
  if(length==0U)return Result<std::wstring>::failure(os_error());
  if(length>32768U)return Result<std::wstring>::failure(unavailable());
  std::vector<wchar_t> buffer(static_cast<std::size_t>(length)+1U);
  const auto copied=GetFinalPathNameByHandleW(handle,buffer.data(),static_cast<DWORD>(buffer.size()),flags);
  if(copied==0U)return Result<std::wstring>::failure(os_error());
  if(copied>=buffer.size())return Result<std::wstring>::failure(unavailable());
  return Result<std::wstring>::success(std::wstring(buffer.data(),copied));
}
bool same_id(const FILE_ID_INFO& a,const FILE_ID_INFO& b) {
  return a.VolumeSerialNumber==b.VolumeSerialNumber &&
      std::memcmp(a.FileId.Identifier,b.FileId.Identifier,sizeof(a.FileId.Identifier))==0;
}
struct SourceDirectory final {
  UniqueHandle handle;
  std::wstring path;
  FILE_ID_INFO id{};
};
Status verify_directory(const SourceDirectory& directory) {
  FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_ID_INFO id{};FILE_STANDARD_INFO standard{};
  if(!GetFileInformationByHandleEx(directory.handle.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)) ||
      !GetFileInformationByHandleEx(directory.handle.get(),FileIdInfo,&id,sizeof(id)) ||
      !GetFileInformationByHandleEx(directory.handle.get(),FileStandardInfo,&standard,sizeof(standard)))
    return Status::failure(os_error());
  if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY) || attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT ||
      standard.DeletePending || !same_id(id,directory.id))return Status::failure(unavailable());
  const auto path=final_nt_path(directory.handle.get());
  if(!path)return Status::failure(path.error());
  auto actual=path.value();if(actual.ends_with(L'\\'))actual.pop_back();
  constexpr std::wstring_view global=L"\\\\?\\GLOBALROOT";
  auto expected=directory.path.substr(global.size());if(expected.ends_with(L'\\'))expected.pop_back();
  return equal(actual,expected)?clonecore::success_status():Status::failure(unavailable());
}

class SourceSnapshot final:public ICloneSourceWinReSnapshot {
 public:
  SourceSnapshot(CloneSourceWinReSnapshotRequest request,CloneSourceWinReSnapshotPlan plan,
      CloneSourceSnapshotGuard guard):guard_(std::move(guard)),request_(std::move(request)),plan_(std::move(plan)) {}
  const std::array<WinReMetadataFile,3>& files() const noexcept override {return observed_;}
  std::span<const std::byte> xml_snapshot() const noexcept override {return xml_;}
  Status acquire() {
    for(std::size_t role=0;role<2U;++role) {
      auto proof=guard_();if(!proof)return proof;
      const auto& root=request_.volumes[role].snapshot_device_path;
      volumes_[role]=UniqueHandle(CreateFileW(root.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
          nullptr,OPEN_EXISTING,0U,nullptr));
      if(!volumes_[role])return Status::failure(os_error());
      proof=verify_volume(role);if(!proof)return proof;
    }
    constexpr std::array<std::uint64_t,3> limits{65536ULL,32ULL*1024U*1024U*1024U,64ULL*1024U*1024U};
    for(std::size_t i=0;i<3U;++i) {
      auto proof=guard_();if(!proof)return proof;
      const std::size_t role=i==0U?0U:1U;
      const auto& path=plan_.paths[i];
      const auto& root=request_.volumes[role].snapshot_device_path;
      std::vector<std::wstring> parents{root+L"\\"};
      const auto last=path.find_last_of(L'\\');
      std::size_t from=root.size()+1U;
      while(from<last) {
        const auto end=path.find(L'\\',from);
        parents.push_back(path.substr(0U,end));from=end+1U;
      }
      for(const auto& parent:parents) {
        SourceDirectory directory;
        directory.path=parent;
        directory.handle=UniqueHandle(CreateFileW(parent.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!directory.handle)return Status::failure(os_error());
        if(!GetFileInformationByHandleEx(directory.handle.get(),FileIdInfo,&directory.id,sizeof(directory.id)))
          return Status::failure(os_error());
        if(directory.id.VolumeSerialNumber==0U)return Status::failure(unavailable());
        if(parent==parents.front())serials_[role]=directory.id.VolumeSerialNumber;
        if(directory.id.VolumeSerialNumber!=serials_[role])return Status::failure(unavailable());
        proof=verify_directory(directory);if(!proof)return proof;
        directories_.push_back(std::move(directory));
      }
      handles_[i]=UniqueHandle(CreateFileW(path.c_str(),GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,
          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
      if(!handles_[i])return Status::failure(os_error());
      const auto before=detail::metadata_file_identity(handles_[i].get());
      if(!before)return Status::failure(before.error());
      if(before.value().length==0U || before.value().length>limits[i] ||
          before.value().volume_serial_number!=serials_[role])return Status::failure(unavailable());
      constexpr std::wstring_view global=L"\\\\?\\GLOBALROOT";
      const auto actual=final_nt_path(handles_[i].get());
      if(!actual)return Status::failure(actual.error());
      if(!equal(actual.value(),path.substr(global.size())))return Status::failure(unavailable());
      const auto digest=detail::metadata_file_sha256(handles_[i].get(),before.value().length);
      if(!digest)return Status::failure(digest.error());
      const auto after=detail::metadata_file_identity(handles_[i].get());
      if(!after)return Status::failure(after.error());
      if(!equivalent_bcd_store_file_identity(before.value(),after.value()))return Status::failure(unavailable());
      observed_[i]={after.value(),digest.value()};
      if(i==0U) {
        xml_.resize(static_cast<std::size_t>(after.value().length));
        LARGE_INTEGER start{};DWORD bytes{};
        if(!SetFilePointerEx(handles_[i].get(),start,nullptr,FILE_BEGIN) ||
            !ReadFile(handles_[i].get(),xml_.data(),static_cast<DWORD>(xml_.size()),&bytes,nullptr))
          return Status::failure(os_error());
        if(bytes!=xml_.size())return Status::failure(unavailable());
        const auto binding=inspect_winre_xml_binding(xml_);
        if(!binding)return Status::failure(binding.error());
        const auto& expected=plan_.expected_location;
        if(binding.value().mbr_signature!=expected.mbr_signature ||
            binding.value().partition_offset!=expected.partition_offset ||
            !equal(binding.value().location_guid,expected.location_guid) ||
            !equal(binding.value().location_path,expected.location_path))return Status::failure(unavailable());
      }
      proof=guard_();if(!proof)return proof;
    }
    return revalidate();
  }
  Status revalidate() override {
    auto proof=guard_();if(!proof)return proof;
    for(std::size_t i=0;i<2U;++i){proof=verify_volume(i);if(!proof)return proof;}
    for(const auto& directory:directories_){proof=verify_directory(directory);if(!proof)return proof;}
    for(std::size_t i=0;i<3U;++i) {
      const auto identity=detail::metadata_file_identity(handles_[i].get());
      if(!identity)return Status::failure(identity.error());
      if(!equivalent_bcd_store_file_identity(identity.value(),observed_[i].identity))return Status::failure(unavailable());
      const auto path=final_nt_path(handles_[i].get());if(!path)return Status::failure(path.error());
      constexpr std::wstring_view global=L"\\\\?\\GLOBALROOT";
      if(!equal(path.value(),plan_.paths[i].substr(global.size())))return Status::failure(unavailable());
    }
    return guard_();
  }
 private:
  Status verify_volume(std::size_t role) {
    GET_LENGTH_INFORMATION length{};DWORD bytes{};
    if(!DeviceIoControl(volumes_[role].get(),IOCTL_DISK_GET_LENGTH_INFO,nullptr,0U,
        &length,sizeof(length),&bytes,nullptr))return Status::failure(os_error());
    if(bytes<sizeof(length) || length.Length.QuadPart<=0 ||
        static_cast<std::uint64_t>(length.Length.QuadPart)!=request_.volumes[role].length)
      return Status::failure(unavailable());
    return clonecore::success_status();
  }
  CloneSourceSnapshotGuard guard_;
  CloneSourceWinReSnapshotRequest request_;
  CloneSourceWinReSnapshotPlan plan_;
  std::array<UniqueHandle,2> volumes_;
  std::vector<SourceDirectory> directories_;
  std::array<UniqueHandle,3> handles_;
  std::array<WinReMetadataFile,3> observed_;
  std::array<std::uint64_t,2> serials_{};
  std::vector<std::byte> xml_;
};

class RegisteredSourceSnapshot final:public ICloneSourceRegisteredWinReSnapshot {
 public:
  RegisteredSourceSnapshot(CloneWinReSnapshotVolume system,CloneSourceNtfsBcdSnapshotPlan plan,
      CloneSourceSnapshotGuard guard,std::unique_ptr<ICloneSourceWinReSnapshot> recovery)
      :guard_(std::move(guard)),system_(std::move(system)),plan_(std::move(plan)),recovery_(std::move(recovery)) {}
  const std::array<WinReMetadataFile,3>& files() const noexcept override {return recovery_->files();}
  std::span<const std::byte> xml_snapshot() const noexcept override {return recovery_->xml_snapshot();}
  const WinReMetadataFile& bcd_file() const noexcept override {return observed_;}
  std::span<const std::byte> bcd_snapshot() const noexcept override {return bytes_;}
  const WinReBcdBinding& registration_binding() const noexcept override {return binding_;}
  Status acquire() {
    auto proof=guard_();if(!proof)return proof;
    proof=recovery_->revalidate();if(!proof)return proof;
    volume_=UniqueHandle(CreateFileW(system_.snapshot_device_path.c_str(),GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    if(!volume_)return Status::failure(os_error());
    proof=verify_volume();if(!proof)return proof;
    const std::array<std::wstring,2> parents{system_.snapshot_device_path+L"\\",
        system_.snapshot_device_path+L"\\Boot"};
    for(const auto& parent:parents) {
      proof=guard_();if(!proof)return proof;
      SourceDirectory directory;
      directory.path=parent;
      directory.handle=UniqueHandle(CreateFileW(parent.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
          nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      if(!directory.handle)return Status::failure(os_error());
      if(!GetFileInformationByHandleEx(directory.handle.get(),FileIdInfo,&directory.id,sizeof(directory.id)))
        return Status::failure(os_error());
      if(directory.id.VolumeSerialNumber==0U)return Status::failure(unavailable());
      if(!directories_.empty() && directory.id.VolumeSerialNumber!=directories_.front().id.VolumeSerialNumber)
        return Status::failure(unavailable());
      proof=verify_directory(directory);if(!proof)return proof;
      directories_.push_back(std::move(directory));
    }
    proof=verify_ntfs();if(!proof)return proof;
    proof=guard_();if(!proof)return proof;
    bcd_=UniqueHandle(CreateFileW(plan_.bcd_path.c_str(),GENERIC_READ|SYNCHRONIZE,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!bcd_)return Status::failure(os_error());
    const auto before=detail::metadata_file_identity(bcd_.get());
    if(!before)return Status::failure(before.error());
    if(before.value().length<4096U || before.value().length>16U*1024U*1024U ||
        before.value().volume_serial_number!=directories_.front().id.VolumeSerialNumber)
      return Status::failure(unavailable());
    const auto path=final_nt_path(bcd_.get());if(!path)return Status::failure(path.error());
    constexpr std::wstring_view global=L"\\\\?\\GLOBALROOT";
    if(!equal(path.value(),plan_.bcd_path.substr(global.size())))return Status::failure(unavailable());
    bytes_.resize(static_cast<std::size_t>(before.value().length));
    DWORD read{};
    if(!ReadFile(bcd_.get(),bytes_.data(),static_cast<DWORD>(bytes_.size()),&read,nullptr))
      return Status::failure(os_error());
    if(read!=bytes_.size())return Status::failure(unavailable());
    const auto digest=detail::metadata_file_sha256(bcd_.get(),before.value().length);
    if(!digest)return Status::failure(digest.error());
    const auto after=detail::metadata_file_identity(bcd_.get());
    if(!after)return Status::failure(after.error());
    if(!equivalent_bcd_store_file_identity(before.value(),after.value()))return Status::failure(unavailable());
    observed_={after.value(),digest.value()};
    const auto registration=inspect_enabled_source_winre_registration(
        recovery_->xml_snapshot(),bytes_,plan_.registration);
    if(!registration)return Status::failure(registration.error());
    binding_=registration.value();
    return revalidate();
  }
  Status revalidate() override {
    auto proof=guard_();if(!proof)return proof;
    proof=recovery_->revalidate();if(!proof)return proof;
    proof=verify_volume();if(!proof)return proof;
    for(const auto& directory:directories_){proof=verify_directory(directory);if(!proof)return proof;}
    proof=verify_ntfs();if(!proof)return proof;
    const auto identity=detail::metadata_file_identity(bcd_.get());
    if(!identity)return Status::failure(identity.error());
    if(!equivalent_bcd_store_file_identity(identity.value(),observed_.identity))return Status::failure(unavailable());
    const auto path=final_nt_path(bcd_.get());if(!path)return Status::failure(path.error());
    constexpr std::wstring_view global=L"\\\\?\\GLOBALROOT";
    if(!equal(path.value(),plan_.bcd_path.substr(global.size())))return Status::failure(unavailable());
    return guard_();
  }
 private:
  Status verify_volume() {
    GET_LENGTH_INFORMATION length{};DWORD returned{};
    if(!DeviceIoControl(volume_.get(),IOCTL_DISK_GET_LENGTH_INFO,nullptr,0U,
        &length,sizeof(length),&returned,nullptr))return Status::failure(os_error());
    if(returned<sizeof(length) || length.Length.QuadPart<=0 ||
        static_cast<std::uint64_t>(length.Length.QuadPart)!=system_.length)return Status::failure(unavailable());
    return clonecore::success_status();
  }
  Status verify_ntfs() {
    if(directories_.empty())return Status::failure(unavailable());
    std::array<wchar_t,32> filesystem{};
    if(!GetVolumeInformationByHandleW(directories_.front().handle.get(),nullptr,0U,nullptr,nullptr,nullptr,
        filesystem.data(),static_cast<DWORD>(filesystem.size())))return Status::failure(os_error());
    const auto end=std::find(filesystem.begin(),filesystem.end(),L'\0');
    if(end==filesystem.end() || !equal(std::wstring_view(filesystem.data(),
        static_cast<std::size_t>(end-filesystem.begin())),L"NTFS"))return Status::failure(unavailable());
    return clonecore::success_status();
  }
  CloneSourceSnapshotGuard guard_;
  CloneWinReSnapshotVolume system_;
  CloneSourceNtfsBcdSnapshotPlan plan_;
  std::unique_ptr<ICloneSourceWinReSnapshot> recovery_;
  UniqueHandle volume_;
  std::vector<SourceDirectory> directories_;
  UniqueHandle bcd_;
  WinReMetadataFile observed_;
  std::vector<std::byte> bytes_;
  WinReBcdBinding binding_;
};
}
clonecore::Result<std::unique_ptr<ICloneSourceWinReSnapshot>>
open_clone_source_winre_snapshot(const CloneSourceWinReSnapshotRequest& request,CloneSourceSnapshotGuard guard) {
  using R=clonecore::Result<std::unique_ptr<ICloneSourceWinReSnapshot>>;
  const auto plan=build_clone_source_winre_snapshot_plan(request);
  if(!plan)return R::failure(plan.error());
  if(!guard)return R::failure(unavailable());
  try {
    const auto proof=guard();if(!proof)return R::failure(proof.error());
    auto context=std::make_unique<SourceSnapshot>(request,plan.value(),std::move(guard));
    const auto acquired=context->acquire();if(!acquired)return R::failure(acquired.error());
    return R::success(std::move(context));
  }catch(...) {
    return R::failure(unavailable());
  }
}
clonecore::Result<std::unique_ptr<ICloneSourceRegisteredWinReSnapshot>>
open_clone_source_registered_winre_snapshot(
    const CloneSourceWinReSnapshotRequest& request,const CloneWinReSnapshotVolume& system,
    CloneSourceSnapshotGuard guard) {
  using R=clonecore::Result<std::unique_ptr<ICloneSourceRegisteredWinReSnapshot>>;
  try {
    const auto plan=build_clone_source_ntfs_bcd_snapshot_plan(request,system);
    if(!plan)return R::failure(plan.error());
    if(!guard)return R::failure(unavailable());
    const auto proof=guard();if(!proof)return R::failure(proof.error());
    auto recovery=open_clone_source_winre_snapshot(request,guard);
    if(!recovery)return R::failure(recovery.error());
    if(!recovery.value())return R::failure(unavailable());
    auto context=std::make_unique<RegisteredSourceSnapshot>(system,plan.value(),std::move(guard),recovery.take_value());
    const auto acquired=context->acquire();if(!acquired)return R::failure(acquired.error());
    return R::success(std::move(context));
  }catch(...) {
    return R::failure(unavailable());
  }
}
}
