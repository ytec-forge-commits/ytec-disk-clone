#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <mutex>
namespace ytec::mediabuilder {
namespace {
using clonecore::Result;using clonecore::Status;using clonecore::UniqueHandle;using clonecore::ErrorCode;
clonecore::Error error(ErrorCode code,DWORD native,std::wstring message) {
  return {.code=code,.native_code=native,.operation=L"作業WIM所有状態",.message=std::move(message)};
}
bool equal_path(const std::filesystem::path& a,const std::filesystem::path& b) {
  const auto x=a.lexically_normal().native(),y=b.lexically_normal().native();
  return x.size()<32768U && y.size()<32768U && CompareStringOrdinal(
      x.c_str(),static_cast<int>(x.size()),y.c_str(),static_cast<int>(y.size()),TRUE)==CSTR_EQUAL;
}
struct HeldPath final {UniqueHandle handle;FILE_ID_INFO id{};};
Result<HeldPath> open_path(const std::filesystem::path& path,bool directory,DWORD share,DWORD access=GENERIC_READ) {
  UniqueHandle handle(CreateFileW(path.c_str(),access,share,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:FILE_FLAG_SEQUENTIAL_SCAN),nullptr));
  if(!handle){return Result<HeldPath>::failure(error(ErrorCode::query_failed,GetLastError(),L"所有対象を保持できません"));}
  FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};FILE_ID_INFO id{};
  if(!GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag)) ||
      !GetFileInformationByHandleEx(handle.get(),FileStandardInfo,&standard,sizeof(standard)) ||
      !GetFileInformationByHandleEx(handle.get(),FileIdInfo,&id,sizeof(id))) {
    return Result<HeldPath>::failure(error(ErrorCode::query_failed,GetLastError(),L"所有対象のID／属性を確認できません"));
  }
  if(((tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)!=0U)!=directory ||
      (tag.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))!=0U ||
      (!directory && standard.NumberOfLinks!=1U)) {
    return Result<HeldPath>::failure(error(ErrorCode::verification_failed,ERROR_REPARSE_TAG_INVALID,L"所有対象が通常の単一ファイル／フォルダーではありません"));
  }
  std::vector<wchar_t> final(32768U);
  const DWORD count=GetFinalPathNameByHandleW(handle.get(),final.data(),static_cast<DWORD>(final.size()),VOLUME_NAME_DOS);
  if(count==0U || count>=final.size()) {
    return Result<HeldPath>::failure(error(ErrorCode::query_failed,GetLastError(),L"所有対象の最終パスを確認できません"));
  }
  std::wstring actual(final.data(),count);if(actual.starts_with(L"\\\\?\\")){actual.erase(0,4);}
  if(!equal_path(actual,path)) {
    return Result<HeldPath>::failure(error(ErrorCode::identity_mismatch,ERROR_BAD_PATHNAME,L"所有対象が指定したパスと異なります"));
  }
  return Result<HeldPath>::success({std::move(handle),id});
}
bool same_id(const FILE_ID_INFO& a,const FILE_ID_INFO& b) {
  return a.VolumeSerialNumber==b.VolumeSerialNumber && std::memcmp(a.FileId.Identifier,b.FileId.Identifier,sizeof(a.FileId.Identifier))==0;
}
Status check_id(const std::filesystem::path& path,bool directory,const HeldPath& held) {
  // The retained read hold supplies deletion exclusion. This
  // short identity observation must not require a servicing writer to share
  // content reads; metadata-only handles alone are not exclusion handles.
  auto current=open_path(path,directory,FILE_SHARE_READ|FILE_SHARE_WRITE,0U);
  if(!current){return Status::failure(current.error());}
  if(!same_id(current.value().id,held.id)) {
    return Status::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"所有対象のファイルIDが変化しています"));
  }
  return clonecore::success_status();
}
Result<StagedMediaWimSeal> hash_wim_handle(HANDLE handle) {
  using Return=Result<StagedMediaWimSeal>;
  LARGE_INTEGER size{};
  if(!GetFileSizeEx(handle,&size)||size.QuadPart<=0||size.QuadPart>32LL*1024LL*1024LL*1024LL){
    return Return::failure(error(ErrorCode::verification_failed,ERROR_FILE_INVALID,L"WIM入力の寸法が安全範囲にありません"));
  }
  const auto bytes=static_cast<std::uint64_t>(size.QuadPart);
  const auto hash=imageformat::sha256_from_reader(bytes,4U*1024U*1024U,
      [handle](std::uint64_t offset,std::size_t length)->Result<std::vector<std::byte>>{
        LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
        std::vector<std::byte> data(length);DWORD read{};
        if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN)||
            !ReadFile(handle,data.data(),static_cast<DWORD>(length),&read,nullptr)||read!=length){
          return Result<std::vector<std::byte>>::failure(error(ErrorCode::io_failed,GetLastError(),L"保持WIMを完全に読み取れません"));
        }
        return Result<std::vector<std::byte>>::success(std::move(data));
      });
  if(!hash){return Return::failure(hash.error());}
  return Return::success({bytes,hash.value()});
}
struct HeldSourceWim final {
  std::filesystem::path path;
  std::vector<HeldPath> parents;
  HeldPath file;
  StagedMediaWimSeal seal;
};
struct HeldAdkMediaInputs final {
  AdkCandidateReport report;
  std::vector<std::unique_ptr<IDriverSourceTreeLease>> trees;
  std::vector<std::unique_ptr<HeldSourceWim>> scripts;
};
Result<AdkCandidateReport> inspect_native_adk(const std::filesystem::path& requested){
  using Return=Result<AdkCandidateReport>;
  const auto root=requested.lexically_normal();
  if(!root.is_absolute()||root.root_name().native().size()!=2U||root==root.root_path()){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"導入済みADKにはローカル完全パスが必要です"));
  }
  for(const auto& part:requested.relative_path()){
    if(part==L".."||part.native().find(L':')!=std::wstring::npos){
      return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"ADKの親パス参照・別streamは使用しません"));
    }
  }
  const UINT type=GetDriveTypeW(root.root_path().c_str());
  if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE&&type!=DRIVE_RAMDISK){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_NETPATH,L"導入済みADKには書込み可能なローカルドライブが必要です"));
  }
  auto environment=make_windows_adk_environment();
  auto actual=inspect_adk_candidate(root,L"amd64",*environment);
  if(!actual.media_creation_permitted||!actual.version_and_servicing_verified||!actual.microsoft_tools_trusted||
      actual.architecture!=L"amd64"){
    return Return::failure(error(ErrorCode::verification_failed,ERROR_REVISION_MISMATCH,L"実ADKの署名・構成・版・必須更新を確認できません"));
  }
  return Return::success(std::move(actual));
}
Result<std::unique_ptr<HeldSourceWim>> hold_source_wim(const std::filesystem::path& requested){
  using Return=Result<std::unique_ptr<HeldSourceWim>>;
  const auto path=requested.lexically_normal();
  if(!path.is_absolute()||path.root_name().native().size()!=2U||path==path.root_path()){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"元WIMにはローカルの完全パスが必要です"));
  }
  for(const auto& part:requested.relative_path()){
    if(part==L".."||part.native().find(L':')!=std::wstring::npos){
      return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"元WIMの親パス参照・別streamは使用しません"));
    }
  }
  const UINT type=GetDriveTypeW(path.root_path().c_str());
  if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE&&type!=DRIVE_CDROM&&type!=DRIVE_RAMDISK){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_NETPATH,L"ネットワーク・種別不明の元WIMは使用しません"));
  }
  auto held=std::make_unique<HeldSourceWim>();held->path=path;
  std::vector<std::filesystem::path> parents;
  for(auto parent=path.parent_path();!parent.empty();parent=parent.parent_path()){
    if(parents.size()>=256U){return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"元WIMのパスが深すぎます"));}
    parents.push_back(parent);if(parent==parent.root_path()){break;}
  }
  for(auto it=parents.rbegin();it!=parents.rend();++it){
    auto parent=open_path(*it,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
    if(!parent){return Return::failure(parent.error());}held->parents.push_back(parent.take_value());
  }
  auto file=open_path(path,false,FILE_SHARE_READ);
  if(!file){return Return::failure(file.error());}held->file=file.take_value();
  auto seal=hash_wim_handle(held->file.handle.get());if(!seal){return Return::failure(seal.error());}
  held->seal=seal.take_value();
  return Return::success(std::move(held));
}
bool within_path(const std::filesystem::path& parent,const std::filesystem::path& child){
  const auto p=parent.lexically_normal(),c=child.lexically_normal();
  auto a=p.begin(),b=c.begin();
  for(;a!=p.end();++a,++b){if(b==c.end()||!equal_path(*a,*b)){return false;}}
  return true;
}
}
class ReadOnlyMediaWimLease::State final {
 public:
  std::shared_ptr<OwnedMediaWim> owner;
  std::filesystem::path path;
  std::vector<HeldPath> parents;
  HeldPath file;
  StagedMediaWimSeal seal;
};
ReadOnlyMediaWimLease::ReadOnlyMediaWimLease(std::unique_ptr<State> state):state_(std::move(state)){}
ReadOnlyMediaWimLease::~ReadOnlyMediaWimLease()=default;
const std::filesystem::path& ReadOnlyMediaWimLease::wim_path() const{return state_->path;}
const StagedMediaWimSeal& ReadOnlyMediaWimLease::seal() const{return state_->seal;}
Status ReadOnlyMediaWimLease::revalidate(){return check_id(state_->path,false,state_->file);}
class OwnedMediaWim::State final {
 public:
  State(std::filesystem::path root,HeldPath held,std::vector<HeldPath> parents)
      : root_(std::move(root)),root_handle_(std::move(held)),parents_(std::move(parents)) {}
  const std::filesystem::path& root() const {return root_;}
  std::filesystem::path mount_path() const {return root_/L"working/mount";}
  std::filesystem::path wim_path() const {return root_/L"working/media/sources/boot.wim";}
  Status capture_staged_wim(const StagedMediaWimSeal& seal) {
    std::lock_guard lock(mutex_);
    if(quarantined_){return Status::failure(error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"native APIの状態が未確定です。親プロセスの終了まで保持します"));}
    if(captured_ || seal.bytes==0U || seal.bytes>32ULL*1024ULL*1024ULL*1024ULL ||
        std::all_of(seal.sha256.begin(),seal.sha256.end(),[](std::byte b){return b==std::byte{};})) {
      return Status::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"有効な初回WIM封印情報が必要です"));
    }
    auto valid=check_id(root_,true,root_handle_);if(!valid){return valid;}
    std::vector<HeldPath> staged_parents;
    for(const auto& relative:{L"working",L"working/media",L"working/media/sources"}) {
      auto folder=open_path(root_/relative,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
      if(!folder){return Status::failure(folder.error());}staged_parents.push_back(folder.take_value());
    }
    auto mount=open_path(mount_path(),true,FILE_SHARE_READ|FILE_SHARE_WRITE);
    if(!mount){return Status::failure(mount.error());}
    // No writer/deleter may exist while hashing. Acquire the servicing-
    // compatible hold before releasing this read-only-sharing handle.
    auto sealed=open_path(wim_path(),false,FILE_SHARE_READ);
    if(!sealed){return Status::failure(sealed.error());}
    LARGE_INTEGER size{};
    if(!GetFileSizeEx(sealed.value().handle.get(),&size) || size.QuadPart<0 || static_cast<std::uint64_t>(size.QuadPart)!=seal.bytes) {
      return Status::failure(error(ErrorCode::verification_failed,ERROR_FILE_INVALID,L"作業WIMの寸法が入力と一致しません"));
    }
    const auto hash=imageformat::sha256_from_reader(seal.bytes,4U*1024U*1024U,
        [handle=sealed.value().handle.get()](std::uint64_t offset,std::size_t length)->Result<std::vector<std::byte>> {
          LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
          std::vector<std::byte> bytes(length);DWORD read{};
          if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN) ||
              !ReadFile(handle,bytes.data(),static_cast<DWORD>(length),&read,nullptr) || read!=length) {
            return Result<std::vector<std::byte>>::failure(error(ErrorCode::io_failed,GetLastError(),L"作業WIMを完全に検証できません"));
          }
          return Result<std::vector<std::byte>>::success(std::move(bytes));
        });
    if(!hash){return Status::failure(hash.error());}
    if(hash.value()!=seal.sha256){return Status::failure(error(ErrorCode::verification_failed,ERROR_CRC,L"作業WIMのSHA-256が検証済み入力と一致しません"));}
    auto working=open_path(wim_path(),false,FILE_SHARE_READ|FILE_SHARE_WRITE);
    if(!working){return Status::failure(working.error());}
    if(!same_id(working.value().id,sealed.value().id)) {
      return Status::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"保持移行中にWIMの実体が変化しました"));
    }
    // Retain the overlapping read hold which permits servicing writers,
    // before dropping the quiescent hash hold. Native DISM cannot coexist
    // with a retained write-data handle. The read hold still excludes
    // deletion/replacement, and both overlapping handles have the same ID.
    sealed.value().handle.reset();
    for(std::size_t index=0U;index<staged_parents.size();++index){sealed_parent_ids_[index]=staged_parents[index].id;}
    staged_parents_=std::move(staged_parents);mount_=mount.take_value();wim_=working.take_value();
    captured_=true;
    return clonecore::success_status();
  }
  Status revalidate_mounted_wim(IWimMountInspector& inspector) {
    std::lock_guard lock(mutex_);
    if(quarantined_){return Status::failure(error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"未確定のnative APIを再使用できません"));}
    if(!wim_.handle){return Status::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"封印済み作業WIMがありません"));}
    auto valid=check_id(root_,true,root_handle_);if(!valid){return valid;}
    valid=check_id(wim_path(),false,wim_);if(!valid){return valid;}
    valid=check_id(mount_path(),true,mount_);if(!valid){return valid;}
    auto observed=inspector.inspect();
    if(!observed){
      if(observed.error().code==ErrorCode::internal_error&&observed.error().native_code==ERROR_INVALID_STATE){quarantined_=true;}
      return Status::failure(observed.error());
    }
    if(observed.value().size()>256U){return Status::failure(error(ErrorCode::invalid_data,ERROR_INVALID_DATA,L"マウント一覧が安全上限を超えています"));}
    std::size_t matched{};
    for(const auto& item:observed.value()) {
      const bool mount=equal_path(item.mount_path,mount_path()),wim=equal_path(item.image_file_path,wim_path());
      if(!mount && !wim){continue;}
      if(!mount || !wim || item.image_index!=1U || !item.read_write || !item.ready) {
        return Status::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"作業WIMのマウント元／index／状態が一致しません"));
      }
      ++matched;
    }
    if(matched!=1U){return Status::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"所有するoffline WIMを一意に確認できません"));}
    valid=check_id(wim_path(),false,wim_);if(!valid){return valid;}
    return check_id(mount_path(),true,mount_);
  }
  Status release_staged_wim_for_unmount() {
    std::lock_guard lock(mutex_);
    if(servicing_||quarantined_){return Status::failure(error(ErrorCode::query_failed,ERROR_BUSY,L"native Sessionが作業WIMを保持しています。解除・unmountしないでください"));}
    if(!wim_.handle){return Status::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"解除できる作業WIM保持がありません"));}
    wim_.handle.reset();mount_.handle.reset();staged_parents_.clear();
    return clonecore::success_status();
  }
  Status reserve_servicing() {
    std::lock_guard lock(mutex_);
    if(servicing_||quarantined_){return Status::failure(error(ErrorCode::query_failed,ERROR_BUSY,L"native Sessionが保持中または状態未確定です"));}
    if(!captured_||!wim_.handle){return Status::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"封印済み作業WIMが必要です"));}
    servicing_=true;
    return clonecore::success_status();
  }
  void end_servicing(){std::lock_guard lock(mutex_);servicing_=false;}
  void quarantine(){std::lock_guard lock(mutex_);quarantined_=true;}
  Status stage_source(std::unique_ptr<HeldSourceWim> source){
    // Factory initialization only: no external owner reference exists yet.
    source_=std::move(source);
    std::vector<HeldPath> directories;
    for(const auto& relative:{L"working",L"working/media",L"working/media/sources",L"working/mount"}){
      const auto directory=root_/relative;
      if(!CreateDirectoryW(directory.c_str(),nullptr)){
        return Status::failure(error(ErrorCode::io_failed,GetLastError(),L"新規作業WIMのフォルダーを作成できません"));
      }
      auto held=open_path(directory,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
      if(!held){return Status::failure(held.error());}directories.push_back(held.take_value());
    }
    UniqueHandle output(CreateFileW(wim_path().c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,
        nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!output){return Status::failure(error(ErrorCode::io_failed,GetLastError(),L"新規作業WIMを作成できません"));}
    LARGE_INTEGER start{};
    if(!SetFilePointerEx(source_->file.handle.get(),start,nullptr,FILE_BEGIN)){
      return Status::failure(error(ErrorCode::io_failed,GetLastError(),L"保持元WIMを先頭から読み取れません"));
    }
    std::vector<std::byte> buffer(4U*1024U*1024U);
    std::uint64_t remaining=source_->seal.bytes;
    while(remaining!=0U){
      const auto length=static_cast<DWORD>(std::min<std::uint64_t>(remaining,buffer.size()));
      DWORD read{},written{};
      if(!ReadFile(source_->file.handle.get(),buffer.data(),length,&read,nullptr)||read!=length||
          !WriteFile(output.get(),buffer.data(),length,&written,nullptr)||written!=length){
        return Status::failure(error(ErrorCode::io_failed,GetLastError(),L"元WIMの作業コピーを完全に書き込めません"));
      }
      remaining-=length;
    }
    if(!FlushFileBuffers(output.get())){
      return Status::failure(error(ErrorCode::io_failed,GetLastError(),L"作業WIMの書込みを確定できません"));
    }
    const auto copied=hash_wim_handle(output.get());
    if(!copied){return Status::failure(copied.error());}
    if(copied.value().bytes!=source_->seal.bytes||copied.value().sha256!=source_->seal.sha256){
      return Status::failure(error(ErrorCode::verification_failed,ERROR_CRC,L"作業WIMの書込み後照合が元入力と一致しません"));
    }
    // Retain replacement exclusion while closing the only copy writer and
    // acquiring capture's quiescent hash and servicing-compatible holds.
    auto overlap=open_path(wim_path(),false,FILE_SHARE_READ|FILE_SHARE_WRITE);
    if(!overlap){return Status::failure(overlap.error());}
    output.reset();
    return capture_staged_wim(source_->seal);
  }
  Status revalidate_source(){
    std::lock_guard lock(mutex_);
    if(!source_){return Status::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_STATE,L"保持した元WIMがありません"));}
    return check_id(source_->path,false,source_->file);
  }
  Result<StagedMediaWimSeal> source_seal() const {
    if(!source_){return Result<StagedMediaWimSeal>::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_STATE,L"保持した元WIMがありません"));}
    return Result<StagedMediaWimSeal>::success(source_->seal);
  }
  Result<AdkCandidateReport> adk_report() const {
    if(!adk_){return Result<AdkCandidateReport>::failure(error(ErrorCode::invalid_argument,ERROR_INVALID_STATE,L"Nativeで保持したADK入力がありません"));}
    return Result<AdkCandidateReport>::success(adk_->report);
  }
  void attach_adk(std::unique_ptr<HeldAdkMediaInputs> inputs){adk_=std::move(inputs);}
  Status revalidate_adk(){
    std::lock_guard lock(mutex_);
    if(!adk_||!source_||quarantined_){
      return Status::failure(error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"確定したNative ADK入力だけを再検査できます"));
    }
    for(const auto& tree:adk_->trees){auto valid=tree->revalidate();if(!valid){return valid;}}
    for(const auto& script:adk_->scripts){auto valid=check_id(script->path,false,script->file);if(!valid){return valid;}}
    auto valid=check_id(source_->path,false,source_->file);if(!valid){return valid;}
    auto fresh=inspect_native_adk(adk_->report.root);if(!fresh){return Status::failure(fresh.error());}
    const auto& next=fresh.value();const auto& prior=adk_->report;
    if(!equal_path(next.dism_path,prior.dism_path)||!equal_path(next.oscdimg_path,prior.oscdimg_path)||
        !equal_path(next.base_winpe_wim_path,source_->path)||next.dism_file_version!=prior.dism_file_version||
        next.deployment_tools_version!=prior.deployment_tools_version||next.bootex_layout_ready!=prior.bootex_layout_ready){
      return Status::failure(error(ErrorCode::identity_mismatch,ERROR_REVISION_MISMATCH,L"保持したADKと現在の実構成が一致しません"));
    }
    for(const auto& tree:adk_->trees){valid=tree->revalidate();if(!valid){return valid;}}
    return check_id(source_->path,false,source_->file);
  }
  Result<std::unique_ptr<ReadOnlyMediaWimLease>> hold_quiescent(std::shared_ptr<OwnedMediaWim> owner) {
    using Return=Result<std::unique_ptr<ReadOnlyMediaWimLease>>;
    std::lock_guard lock(mutex_);
    if(!captured_||wim_.handle||servicing_||quarantined_||read_consumed_){
      return Return::failure(error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"編集保持を解除した確定状態のWIMだけを一度取り込めます"));
    }
    const auto valid=check_id(root_,true,root_handle_);if(!valid){return Return::failure(valid.error());}
    auto state=std::make_unique<ReadOnlyMediaWimLease::State>();
    state->owner=std::move(owner);state->path=wim_path();
    std::size_t parent_index{};
    for(const auto& relative:{L"working",L"working/media",L"working/media/sources"}){
      auto folder=open_path(root_/relative,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
      if(!folder){return Return::failure(folder.error());}
      if(!same_id(folder.value().id,sealed_parent_ids_[parent_index++])){
        return Return::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"媒体入力の親フォルダーが編集前と異なります"));
      }
      state->parents.push_back(folder.take_value());
    }
    auto file=open_path(state->path,false,FILE_SHARE_READ);
    if(!file){return Return::failure(file.error());}
    if(!same_id(file.value().id,wim_.id)){
      return Return::failure(error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"媒体入力WIMが編集前のファイルと異なります"));
    }
    state->file=file.take_value();
    LARGE_INTEGER size{};
    if(!GetFileSizeEx(state->file.handle.get(),&size)||size.QuadPart<=0||size.QuadPart>32LL*1024LL*1024LL*1024LL){
      return Return::failure(error(ErrorCode::verification_failed,ERROR_FILE_INVALID,L"媒体入力WIMの寸法が安全範囲にありません"));
    }
    state->seal.bytes=static_cast<std::uint64_t>(size.QuadPart);
    const auto hash=imageformat::sha256_from_reader(state->seal.bytes,4U*1024U*1024U,
        [handle=state->file.handle.get()](std::uint64_t offset,std::size_t length)->Result<std::vector<std::byte>>{
          LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
          std::vector<std::byte> bytes(length);DWORD read{};
          if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN)||
              !ReadFile(handle,bytes.data(),static_cast<DWORD>(length),&read,nullptr)||read!=length){
            return Result<std::vector<std::byte>>::failure(error(ErrorCode::io_failed,GetLastError(),L"媒体入力WIMを完全に読み取れません"));
          }
          return Result<std::vector<std::byte>>::success(std::move(bytes));
        });
    if(!hash){return Return::failure(hash.error());}state->seal.sha256=hash.value();
    auto lease=std::unique_ptr<ReadOnlyMediaWimLease>(new ReadOnlyMediaWimLease(std::move(state)));
    read_consumed_=true;
    return Return::success(std::move(lease));
  }
 private:
  std::filesystem::path root_;HeldPath root_handle_;std::vector<HeldPath> parents_;
  std::vector<HeldPath> staged_parents_;HeldPath mount_;HeldPath wim_;
  std::array<FILE_ID_INFO,3U> sealed_parent_ids_{};
  std::unique_ptr<HeldSourceWim> source_;
  std::unique_ptr<HeldAdkMediaInputs> adk_;
  bool captured_{};bool read_consumed_{};
  std::mutex mutex_;bool servicing_{};bool quarantined_{};
};
OwnedMediaWim::OwnedMediaWim(std::unique_ptr<State> state):state_(std::move(state)){}
OwnedMediaWim::~OwnedMediaWim()=default;
const std::filesystem::path& OwnedMediaWim::root() const{return state_->root();}
std::filesystem::path OwnedMediaWim::mount_path() const{return state_->mount_path();}
std::filesystem::path OwnedMediaWim::wim_path() const{return state_->wim_path();}
Status OwnedMediaWim::capture_staged_wim(const StagedMediaWimSeal& seal){return state_->capture_staged_wim(seal);}
Status OwnedMediaWim::revalidate_mounted_wim(IWimMountInspector& inspector){return state_->revalidate_mounted_wim(inspector);}
Status OwnedMediaWim::release_staged_wim_for_unmount(){return state_->release_staged_wim_for_unmount();}
Status OwnedMediaWim::revalidate_source_wim(){return state_->revalidate_source();}
Result<StagedMediaWimSeal> OwnedMediaWim::source_wim_seal() const{return state_->source_seal();}
Result<AdkCandidateReport> OwnedMediaWim::installed_adk_report() const{return state_->adk_report();}
Status OwnedMediaWim::revalidate_installed_adk_inputs(){return state_->revalidate_adk();}
Result<std::unique_ptr<ReadOnlyMediaWimLease>> OwnedMediaWim::hold_quiescent_wim_for_reading(){
  return state_->hold_quiescent(shared_from_this());
}
Result<std::unique_ptr<OwnedWimServicingLease>> OwnedMediaWim::reserve_servicing(){
  using Return=Result<std::unique_ptr<OwnedWimServicingLease>>;
  const auto reserved=state_->reserve_servicing();if(!reserved){return Return::failure(reserved.error());}
  try{return Return::success(std::unique_ptr<OwnedWimServicingLease>(new OwnedWimServicingLease(shared_from_this())));}
  catch(...){state_->end_servicing();throw;}
}
void OwnedMediaWim::end_servicing(){state_->end_servicing();}
void OwnedMediaWim::quarantine_binding_until_process_exit(){state_->quarantine();}
OwnedWimServicingLease::OwnedWimServicingLease(std::shared_ptr<OwnedMediaWim> owner):owner_(std::move(owner)){}
OwnedWimServicingLease::~OwnedWimServicingLease(){owner_->end_servicing();}
Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_work_area(const std::filesystem::path& requested) {
  using Return=Result<std::shared_ptr<OwnedMediaWim>>;
  const auto root=requested.lexically_normal();
  if(!root.is_absolute() || root.root_name().native().size()!=2U || root==root.root_path()) {
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"新しいローカル作業パスが必要です"));
  }
  for(const auto& p:requested){if(p==L".."){return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"親パス参照は使用しません"));}}
  const UINT type=GetDriveTypeW(root.root_path().c_str());
  if(type!=DRIVE_FIXED && type!=DRIVE_REMOVABLE && type!=DRIVE_RAMDISK) {
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_NETPATH,L"書込み可能なローカルドライブが必要です"));
  }
  std::vector<std::filesystem::path> paths;
  for(auto parent=root.parent_path();!parent.empty();parent=parent.parent_path()) {
    if(paths.size()>=256U){return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"パスが深すぎます"));}
    paths.push_back(parent);if(parent==parent.root_path()){break;}
  }
  std::vector<HeldPath> held;
  for(auto it=paths.rbegin();it!=paths.rend();++it) {
    auto parent=open_path(*it,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
    if(!parent){return Return::failure(parent.error());}held.push_back(parent.take_value());
  }
  if(!CreateDirectoryW(root.c_str(),nullptr)) {
    return Return::failure(error(ErrorCode::io_failed,GetLastError(),L"既存領域を採用せず、新しい作業領域を作成できませんでした"));
  }
  auto opened=open_path(root,true,FILE_SHARE_READ|FILE_SHARE_WRITE);
  if(!opened){return Return::failure(opened.error());}
  return Return::success(std::shared_ptr<OwnedMediaWim>(new OwnedMediaWim(
      std::make_unique<OwnedMediaWim::State>(root,opened.take_value(),std::move(held)))));
}
Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_from_source(
    const std::filesystem::path& new_root,const std::filesystem::path& source_wim){
  using Return=Result<std::shared_ptr<OwnedMediaWim>>;
  auto source=hold_source_wim(source_wim);if(!source){return Return::failure(source.error());}
  if(within_path(source.value()->path.parent_path(),new_root)||within_path(new_root,source.value()->path)){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"作業領域と元WIM入力フォルダーを分離してください"));
  }
  auto created=create_owned_media_wim_work_area(new_root);if(!created){return created;}
  auto owner=created.take_value();
  const auto staged=owner->state_->stage_source(source.take_value());if(!staged){return Return::failure(staged.error());}
  return Return::success(std::move(owner));
}
Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_from_installed_adk(
    const std::filesystem::path& new_root,const std::filesystem::path& adk_root){
  using Return=Result<std::shared_ptr<OwnedMediaWim>>;
  if(within_path(adk_root,new_root)||within_path(new_root,adk_root)){
    return Return::failure(error(ErrorCode::invalid_argument,ERROR_BAD_PATHNAME,L"作業領域と導入済みADKを分離してください"));
  }
  auto actual=inspect_native_adk(adk_root);if(!actual){return Return::failure(actual.error());}
  auto inputs=std::make_unique<HeldAdkMediaInputs>();inputs->report=actual.take_value();
  auto runtime=hold_signed_dism_api_runtime_tree(inputs->report.dism_path);
  if(!runtime){return Return::failure(runtime.error());}inputs->trees.push_back(runtime.take_value());
  for(const auto& root:{inputs->report.oscdimg_path.parent_path(),
      inputs->report.deployment_tools_root/L"amd64/BCDBoot",inputs->report.winpe_root/L"amd64/Media",
      inputs->report.winpe_root/L"amd64/WinPE_OCs"}){
    auto held=hold_driver_source_tree(root);if(!held){return Return::failure(held.error());}
    inputs->trees.push_back(held.take_value());
  }
  for(const auto& path:{inputs->report.copype_path,inputs->report.make_winpe_media_path}){
    auto held=hold_source_wim(path);if(!held){return Return::failure(held.error());}inputs->scripts.push_back(held.take_value());
  }
  const auto source_path=inputs->report.base_winpe_wim_path;
  auto created=create_owned_media_wim_from_source(new_root,source_path);if(!created){return created;}
  auto owner=created.take_value();owner->state_->attach_adk(std::move(inputs));
  const auto valid=owner->revalidate_installed_adk_inputs();if(!valid){return Return::failure(valid.error());}
  return Return::success(std::move(owner));
}
}
