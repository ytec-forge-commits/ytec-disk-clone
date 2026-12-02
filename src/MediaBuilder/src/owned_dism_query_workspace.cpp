#include "owned_dism_query_workspace.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <bcrypt.h>
#include <array>
#include <cstring>
namespace ytec::mediabuilder::detail {
namespace {
using clonecore::Result;using clonecore::Status;using clonecore::ErrorCode;
clonecore::Error error(DWORD code,std::wstring message){return {.code=ErrorCode::verification_failed,
    .native_code=code,.operation=L"所有DISM照会記録領域",.message=std::move(message)};}
struct HeldPath {std::filesystem::path path;bool directory{};clonecore::UniqueHandle handle;FILE_ID_INFO id{};};
Result<HeldPath> open_path(const std::filesystem::path& path,bool directory,bool create=false,DWORD access=GENERIC_READ){
  // A retained read handle supplies deletion exclusion. Metadata-only
  // observations cannot replace that exclusion handle on Windows.
  clonecore::UniqueHandle handle(CreateFileW(path.c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,create?CREATE_NEW:OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0U),nullptr));
  if(!handle){return Result<HeldPath>::failure(error(GetLastError(),L"新しい照会記録領域を保持できません"));}
  FILE_ID_INFO id{};FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};
  if(!GetFileInformationByHandleEx(handle.get(),FileIdInfo,&id,sizeof(id))||
      !GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag))||
      !GetFileInformationByHandleEx(handle.get(),FileStandardInfo,&standard,sizeof(standard))){
    return Result<HeldPath>::failure(error(GetLastError(),L"照会記録領域の識別を取得できません"));}
  if(((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U)!=directory||
      (tag.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))!=0U||(!directory&&standard.NumberOfLinks!=1U)){
    return Result<HeldPath>::failure(error(ERROR_REPARSE_TAG_INVALID,L"照会記録領域が通常の単一ファイル／フォルダーではありません"));}
  std::vector<wchar_t> final(32768U);
  const DWORD count=GetFinalPathNameByHandleW(handle.get(),final.data(),static_cast<DWORD>(final.size()),VOLUME_NAME_DOS);
  if(count==0U||count>=final.size()){return Result<HeldPath>::failure(error(GetLastError(),L"照会記録領域の最終パスを取得できません"));}
  std::wstring actual(final.data(),count);if(actual.starts_with(L"\\\\?\\")){actual.erase(0,4);}
  const auto expected=path.lexically_normal().native();
  if(CompareStringOrdinal(actual.c_str(),static_cast<int>(actual.size()),expected.c_str(),static_cast<int>(expected.size()),TRUE)!=CSTR_EQUAL){
    return Result<HeldPath>::failure(error(ERROR_BAD_PATHNAME,L"照会記録領域が別の実体を指しています"));}
  return Result<HeldPath>::success({path,directory,std::move(handle),id});
}
}
class OwnedDismQueryWorkspace::State {
 public:
  std::shared_ptr<OwnedMediaWim> owner;
  std::filesystem::path scratch,log;
  std::vector<HeldPath> held;
};
OwnedDismQueryWorkspace::OwnedDismQueryWorkspace(std::unique_ptr<State> state):state_(std::move(state)){}
OwnedDismQueryWorkspace::~OwnedDismQueryWorkspace()=default;
const std::filesystem::path& OwnedDismQueryWorkspace::scratch_path() const{return state_->scratch;}
const std::filesystem::path& OwnedDismQueryWorkspace::log_path() const{return state_->log;}
Status OwnedDismQueryWorkspace::revalidate() const {
  for(const auto& held:state_->held){
    auto current=open_path(held.path,held.directory,false,0U);if(!current){return Status::failure(current.error());}
    if(current.value().id.VolumeSerialNumber!=held.id.VolumeSerialNumber||
        std::memcmp(current.value().id.FileId.Identifier,held.id.FileId.Identifier,sizeof(held.id.FileId.Identifier))!=0){
      return Status::failure(error(ERROR_FILE_INVALID,L"所有する照会記録領域のIDが変化しました"));}
  }
  return clonecore::success_status();
}
Result<std::unique_ptr<OwnedDismQueryWorkspace>> create_owned_dism_query_workspace(std::shared_ptr<OwnedMediaWim> owner){
  using Return=Result<std::unique_ptr<OwnedDismQueryWorkspace>>;
  if(!owner){return Return::failure(error(ERROR_INVALID_PARAMETER,L"所有WIMの作業領域が必要です"));}
  std::array<UCHAR,16U> nonce{};
  const auto random=BCryptGenRandom(nullptr,nonce.data(),static_cast<ULONG>(nonce.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  if(random<0){return Return::failure(error(static_cast<DWORD>(random),L"照会領域の識別子を生成できません"));}
  std::wstring name=L"native-dism-query-";
  for(const auto byte:nonce){name.push_back(L"0123456789abcdef"[byte>>4U]);name.push_back(L"0123456789abcdef"[byte&15U]);}
  auto state=std::make_unique<OwnedDismQueryWorkspace::State>();state->owner=std::move(owner);
  const auto root=state->owner->root()/name;state->scratch=root/L"scratch";state->log=root/L"query.log";
  for(const auto& path:{root,state->scratch}){
    if(!CreateDirectoryW(path.c_str(),nullptr)){return Return::failure(error(GetLastError(),L"既存領域を採用せず新しい照会領域を作成できません"));}
    auto held=open_path(path,true);if(!held){return Return::failure(held.error());}state->held.push_back(held.take_value());
  }
  auto log=open_path(state->log,false,true);if(!log){return Return::failure(log.error());}state->held.push_back(log.take_value());
  auto workspace=std::unique_ptr<OwnedDismQueryWorkspace>(new OwnedDismQueryWorkspace(std::move(state)));
  const auto valid=workspace->revalidate();if(!valid){return Return::failure(valid.error());}
  return Return::success(std::move(workspace));
}
}
