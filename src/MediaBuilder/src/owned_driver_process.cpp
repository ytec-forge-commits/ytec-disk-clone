#include "owned_driver_process.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <cstring>
namespace ytec::mediabuilder::detail {
namespace {
using clonecore::Result;using clonecore::ErrorCode;
clonecore::Error error(DWORD native,std::wstring message){return {.code=ErrorCode::verification_failed,
    .native_code=native,.operation=L"所有DISM実行環境",.message=std::move(message)};}
bool same_path(const std::filesystem::path& a,const std::filesystem::path& b){
  const auto x=a.lexically_normal().native(),y=b.lexically_normal().native();
  return x.size()<32768U&&y.size()<32768U&&CompareStringOrdinal(x.c_str(),static_cast<int>(x.size()),y.c_str(),static_cast<int>(y.size()),TRUE)==CSTR_EQUAL;
}
struct HeldPath final {std::filesystem::path path;bool directory{};clonecore::UniqueHandle handle;FILE_ID_INFO id{};};
Result<HeldPath> open_path(const std::filesystem::path& path,bool directory,bool create=false,DWORD access=GENERIC_READ){
  clonecore::UniqueHandle handle(CreateFileW(path.c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,create?CREATE_NEW:OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0U),nullptr));
  if(!handle){return Result<HeldPath>::failure(error(GetLastError(),L"所有ログ・一時領域を保持できません"));}
  FILE_ID_INFO id{};FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};
  if(!GetFileInformationByHandleEx(handle.get(),FileIdInfo,&id,sizeof(id))||
      !GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag))||
      !GetFileInformationByHandleEx(handle.get(),FileStandardInfo,&standard,sizeof(standard))){
    return Result<HeldPath>::failure(error(GetLastError(),L"所有実行領域のIDを確認できません"));}
  if(((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U)!=directory||
      (tag.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))!=0U||(!directory&&standard.NumberOfLinks!=1U)){
    return Result<HeldPath>::failure(error(ERROR_REPARSE_TAG_INVALID,L"通常の所有ログ・一時領域ではありません"));}
  std::vector<wchar_t> final(32768U);const DWORD size=GetFinalPathNameByHandleW(handle.get(),final.data(),static_cast<DWORD>(final.size()),VOLUME_NAME_DOS);
  if(size==0U||size>=final.size()){return Result<HeldPath>::failure(error(GetLastError(),L"所有実行領域の最終パスを確認できません"));}
  std::wstring actual(final.data(),size);if(actual.starts_with(L"\\\\?\\")){actual.erase(0,4);}
  if(!same_path(actual,path)){return Result<HeldPath>::failure(error(ERROR_BAD_PATHNAME,L"所有実行領域の実体が異なります"));}
  return Result<HeldPath>::success({path,directory,std::move(handle),id});
}
}
class OwnedDriverProcessWorkspace::State {
 public:
  std::shared_ptr<OwnedMediaWim> owner;
  DriverInjectionPlan plan;
  std::filesystem::path scratch;
  std::vector<HeldPath> held;
  std::vector<std::filesystem::path> logs;
  std::vector<wchar_t> environment;
};
OwnedDriverProcessWorkspace::OwnedDriverProcessWorkspace(std::unique_ptr<State> s):state_(std::move(s)){}
OwnedDriverProcessWorkspace::~OwnedDriverProcessWorkspace()=default;
Result<OwnedDriverLaunchSpec> OwnedDriverProcessWorkspace::launch_spec(std::size_t index) const {
  using Return=Result<OwnedDriverLaunchSpec>;
  if(index>=state_->plan.commands().size()){return Return::failure(error(ERROR_INVALID_INDEX,L"選択されていない追加コマンドです"));}
  for(const auto& held:state_->held){
    auto current=open_path(held.path,held.directory,false,0U);if(!current){return Return::failure(current.error());}
    if(current.value().id.VolumeSerialNumber!=held.id.VolumeSerialNumber||
        std::memcmp(current.value().id.FileId.Identifier,held.id.FileId.Identifier,sizeof(held.id.FileId.Identifier))!=0){
      return Return::failure(error(ERROR_FILE_INVALID,L"所有実行領域が置き換わっています"));}
  }
  OwnedDriverLaunchSpec result{.command=state_->plan.commands()[index],.environment=state_->environment,
      .working_directory=state_->plan.dism_path().parent_path(),.log_path=state_->logs[index],.scratch_path=state_->scratch};
  result.command.arguments.push_back(L"/LogPath:"+result.log_path.native());
  result.command.arguments.push_back(L"/ScratchDir:"+result.scratch_path.native());
  result.command.arguments.push_back(L"/NoRestart");result.command.arguments.push_back(L"/LogLevel:2");
  return Return::success(std::move(result));
}
Result<std::unique_ptr<OwnedDriverProcessWorkspace>> create_owned_driver_process_workspace(
    std::shared_ptr<OwnedMediaWim> owner,const DriverInjectionPlan& plan) {
  using Return=Result<std::unique_ptr<OwnedDriverProcessWorkspace>>;
  if(!owner||!same_path(owner->mount_path(),plan.mounted_image_root())||plan.commands().empty()||
      plan.commands().size()!=plan.items().size()||plan.commands().size()>256U){
    return Return::failure(error(ERROR_INVALID_DATA,L"所有WIMに対する明示選択が必要です"));}
  for(std::size_t i=0;i<plan.commands().size();++i){
    const auto& command=plan.commands()[i];
    if(command.executable!=plan.dism_path()||command.arguments!=std::vector<std::wstring>{L"/English",
        L"/Image:"+plan.mounted_image_root().native(),L"/Add-Driver",L"/Driver:"+plan.items()[i].inf_path.native()}){
      return Return::failure(error(ERROR_INVALID_DATA,L"封印されたoffline追加コマンドが必要です"));}
  }
  auto state=std::make_unique<OwnedDriverProcessWorkspace::State>();state->owner=std::move(owner);state->plan=plan;
  const auto root=state->owner->root()/L"driver-servicing";state->scratch=root/L"scratch";
  for(const auto& path:{root,state->scratch}){
    if(!CreateDirectoryW(path.c_str(),nullptr)){return Return::failure(error(GetLastError(),L"新しい所有実行領域を作成できません"));}
    auto opened=open_path(path,true);if(!opened){return Return::failure(opened.error());}state->held.push_back(opened.take_value());
  }
  for(std::size_t i=0;i<plan.commands().size();++i){
    const auto log=root/(L"driver-"+std::to_wstring(i)+L".log");
    auto opened=open_path(log,false,true);if(!opened){return Return::failure(opened.error());}
    state->held.push_back(opened.take_value());state->logs.push_back(log);
  }
  std::vector<wchar_t> windows(32768U);const UINT count=GetWindowsDirectoryW(windows.data(),static_cast<UINT>(windows.size()));
  if(count==0U||count>=windows.size()){return Return::failure(error(GetLastError(),L"OSが提供するWindowsパスを確認できません"));}
  const std::filesystem::path system_root(std::wstring(windows.data(),count));
  if(!system_root.is_absolute()||system_root.root_name().native().size()!=2U){return Return::failure(error(ERROR_BAD_PATHNAME,L"Windowsパスがローカル絶対パスではありません"));}
  // Sorted, explicit Unicode block. Never copy the ambient environment, proxy,
  // credentials, user profile, custom DLL search path or unrelated variables.
  for(const auto& value:std::vector<std::wstring>{L"PATH="+(system_root/L"System32").native(),L"SystemRoot="+system_root.native(),
      L"TEMP="+state->scratch.native(),L"TMP="+state->scratch.native(),L"windir="+system_root.native()}){
    state->environment.insert(state->environment.end(),value.begin(),value.end());state->environment.push_back(L'\0');
  }
  state->environment.push_back(L'\0');
  return Return::success(std::unique_ptr<OwnedDriverProcessWorkspace>(new OwnedDriverProcessWorkspace(std::move(state))));
}
}
