#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/clonecore/unique_handle.h"
#include "dism_api_reservation.h"
#include "owned_dism_query_workspace.h"
#include <Windows.h>
#include <bit>
#include <cwchar>
#if YTEC_HAVE_DISM_SDK
#include <dismapi.h>
#endif

namespace ytec::mediabuilder {
namespace {
using clonecore::Result;using clonecore::ErrorCode;
clonecore::Error query_error(ErrorCode code,DWORD native,std::wstring message) {
  return {.code=code,.native_code=native,.operation=L"所有WIMのDISMマウント照会",.message=std::move(message)};
}
bool elevated() {
  HANDLE raw{};if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)){return false;}
  clonecore::UniqueHandle token(raw);TOKEN_ELEVATION info{};DWORD count{};
  return GetTokenInformation(raw,TokenElevation,&info,sizeof(info),&count) && count==sizeof(info) && info.TokenIsElevated;
}
#if YTEC_HAVE_DISM_SDK
struct NativeDismState final {
 public:
  std::shared_ptr<OwnedMediaWim> owner;
  std::unique_ptr<IDriverSourceTreeLease> runtime;
  std::unique_ptr<detail::OwnedDismQueryWorkspace> workspace;
  HMODULE module{};
  decltype(&DismInitialize) initialize{};
  decltype(&DismShutdown) shutdown{};
  decltype(&DismGetMountedImageInfo) query{};
  decltype(&DismGetImageInfo) image_query{};
  decltype(&DismMountImage) mount{};
  decltype(&DismUnmountImage) unmount{};
  decltype(&DismOpenSession) open_session{};
  decltype(&DismCloseSession) close_session{};
  decltype(&DismAddPackage) add_package{};
  decltype(&DismGetPackages) packages{};
  decltype(&DismDelete) dispose{};
  std::filesystem::path dism_executable;
  bool initialized{};
  bool session_open{};DismSession session{};
  bool unknown{};DWORD unknown_code{};
  detail::DismApiReservation reservation;
};
class DismInspector final : public IWimMountInspector {
 public:
  std::unique_ptr<NativeDismState> state=std::make_unique<NativeDismState>();
  clonecore::Status mount_owned_rescue_wim() override {
    auto valid=servicing_inputs();if(!valid){return valid;}
    auto baseline=inspect();if(!baseline){return clonecore::Status::failure(baseline.error());}
    if(!baseline.value().empty()){
      return clonecore::Status::failure(query_error(ErrorCode::query_failed,ERROR_BUSY,L"別のマウントがある間は新規WIMをマウントしません"));
    }
    auto image=inspect_owned_rescue_wim();if(!image){return clonecore::Status::failure(image.error());}
    // This native token prevents external early release for the entire
    // synchronous SDK call. The query's temporary read-only handle is gone;
    // the captured working identity and all original inputs remain held.
    auto lease=state->owner->reserve_servicing();if(!lease){return clonecore::Status::failure(lease.error());}
    valid=state->workspace->revalidate();if(!valid){return valid;}
    const HRESULT hr=state->mount(state->owner->wim_path().c_str(),state->owner->mount_path().c_str(),
        1U,nullptr,DismImageIndex,DISM_MOUNT_READWRITE|DISM_MOUNT_CHECK_INTEGRITY,nullptr,nullptr,nullptr);
    if(hr!=S_OK){return uncertain_write(static_cast<DWORD>(hr),L"所有WIMのマウント結果を確定できません");}
    valid=state->owner->revalidate_mounted_wim(*this);
    if(!valid){return uncertain_write(valid.error().native_code,L"マウント後の所有WIMを再識別できません");}
    valid=state->owner->revalidate_installed_adk_inputs();
    if(!valid){return uncertain_write(valid.error().native_code,L"マウント後のADK入力を再検証できません");}
    return clonecore::success_status();
  }
  clonecore::Status commit_owned_rescue_wim() override {
    return finish_owned_wim(true);
  }
  clonecore::Status discard_owned_rescue_wim() override {
    return finish_owned_wim(false);
  }
  clonecore::Status add_owned_japanese_font() override {
    auto valid=servicing_inputs();if(!valid){return valid;}
    auto lease=state->owner->reserve_servicing();if(!lease){return clonecore::Status::failure(lease.error());}
    valid=state->owner->revalidate_mounted_wim(*this);if(!valid){return valid;}
    auto adk=state->owner->installed_adk_report();if(!adk){return clonecore::Status::failure(adk.error());}
    const auto font=adk.value().winpe_root/L"amd64/WinPE_OCs/WinPE-FontSupport-JA-JP.cab";
    const auto opened=state->open_session(state->owner->mount_path().c_str(),nullptr,nullptr,&state->session);
    if(opened!=S_OK){return uncertain_write(static_cast<DWORD>(opened),L"所有WIMのフォント用sessionを確定できません");}
    state->session_open=true;
    const auto added=state->add_package(state->session,font.c_str(),FALSE,TRUE,nullptr,nullptr,nullptr);
    if(added!=S_OK){return uncertain_write(static_cast<DWORD>(added),L"日本語フォントの追加を確定できません");}
    DismPackage* rows{};UINT count{};
    const auto queried=state->packages(state->session,&rows,&count);
    struct Packages final {
      DismPackage* data;NativeDismState& state;
      HRESULT release(){if(!data){return S_OK;}const auto hr=state.dispose(data);data=nullptr;
        if(hr!=S_OK){state.unknown=true;state.unknown_code=static_cast<DWORD>(hr);state.owner->quarantine_binding_until_process_exit();}return hr;}
      ~Packages(){if(!state.unknown){(void)release();}}
    } allocated{rows,*state};
    if(queried!=S_OK||count>4096U||(count!=0U&&!rows)){
      return uncertain_write(static_cast<DWORD>(queried),L"追加後のフォントpackage一覧を確認できません");
    }
    std::size_t installed{};
    for(UINT index=0U;index<count;++index){const auto& row=rows[index];
      if(!row.PackageName||wcsnlen_s(row.PackageName,32768U)>=32768U){
        return uncertain_write(ERROR_INVALID_DATA,L"フォントpackageの識別情報が不正です");
      }
      if(std::wstring_view(row.PackageName).find(L"WinPE-FontSupport-JA-JP-Package~31bf3856ad364e35~amd64~")!=std::wstring_view::npos&&
          row.PackageState==DismStateInstalled){++installed;}
    }
    if(allocated.release()!=S_OK||installed!=1U){return uncertain_write(ERROR_INVALID_DATA,L"日本語フォントpackageの導入済み状態を確認できません");}
    const auto closed=state->close_session(state->session);
    if(closed!=S_OK){return uncertain_write(static_cast<DWORD>(closed),L"フォント用sessionの終了を確認できません");}
    state->session_open=false;
    valid=state->owner->revalidate_mounted_wim(*this);
    if(!valid){return uncertain_write(valid.error().native_code,L"フォント追加後の所有WIMを再確認できません");}
    valid=state->owner->revalidate_installed_adk_inputs();
    if(!valid){return uncertain_write(valid.error().native_code,L"フォント追加後の元ADKを再確認できません");}
    return clonecore::success_status();
  }
 private:
  clonecore::Status finish_owned_wim(bool commit) {
    auto valid=servicing_inputs();if(!valid){return valid;}
    auto lease=state->owner->reserve_servicing();if(!lease){return clonecore::Status::failure(lease.error());}
    valid=state->owner->revalidate_mounted_wim(*this);if(!valid){return valid;}
    auto mounts=inspect();if(!mounts){return clonecore::Status::failure(mounts.error());}
    if(mounts.value().size()!=1U){
      return clonecore::Status::failure(query_error(ErrorCode::query_failed,ERROR_BUSY,L"他のマウントがある状態では保存しません"));
    }
    valid=state->workspace->revalidate();if(!valid){return valid;}
    // DISM requires the working image/mount holds to end before unmount.
    // Original ADK inputs, SDK runtime, journal and concrete root remain held.
    lease.value().reset();
    valid=state->owner->release_staged_wim_for_unmount();if(!valid){return valid;}
    const HRESULT hr=state->unmount(state->owner->mount_path().c_str(),
        commit?(DISM_COMMIT_IMAGE|DISM_COMMIT_GENERATE_INTEGRITY):DISM_DISCARD_IMAGE,nullptr,nullptr,nullptr);
    if(hr!=S_OK){return uncertain_write(static_cast<DWORD>(hr),L"所有WIMの保存結果を確定できません");}
    auto after=inspect();
    if(!after||!after.value().empty()){
      return uncertain_write(after?ERROR_INVALID_STATE:after.error().native_code,L"保存後のマウント解除を確認できません");
    }
    valid=state->owner->revalidate_installed_adk_inputs();
    if(!valid){return uncertain_write(valid.error().native_code,L"保存後のADK入力を再検証できません");}
    return clonecore::success_status();
  }
 public:
  clonecore::Status close() override {
    auto& s=*state;
    if(s.session_open){s.unknown=true;s.unknown_code=ERROR_INVALID_STATE;}
    if(s.unknown){if(s.owner){s.owner->quarantine_binding_until_process_exit();}
      return clonecore::Status::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,
        L"DISM API状態が未確定です。保持を維持し親プロセスを終了してください。code="+std::to_wstring(s.unknown_code)));}
    if(s.initialized){
      const HRESULT hr=s.shutdown();
      if(hr!=S_OK){s.unknown=true;s.unknown_code=static_cast<DWORD>(hr);
        s.owner->quarantine_binding_until_process_exit();
        return clonecore::Status::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"DISM APIの正常終了を確認できません。code="+std::to_wstring(s.unknown_code)));}
      s.initialized=false;
    }
    if(s.module){
      if(!FreeLibrary(s.module)){s.unknown=true;s.unknown_code=GetLastError();
        s.owner->quarantine_binding_until_process_exit();
        return clonecore::Status::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"終了済みDISM APIの解放を確認できません"));}
      s.module=nullptr;
    }
    s.reservation.release();
    return clonecore::success_status();
  }
  ~DismInspector() override {
    if(!close()){
      // Deliberate process-lifetime quarantine: preserve module, runtime,
      // concrete WIM owner and API reservation, without another API call.
      state->owner->quarantine_binding_until_process_exit();(void)state.release();
    }
  }
  Result<std::vector<MountedMediaWimObservation>> inspect() override {
    using Return=Result<std::vector<MountedMediaWimObservation>>;
    auto& s=*state;
    if(s.unknown||!s.initialized||!s.module){return Return::failure(query_error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"DISM APIを照会できる初期化状態ではありません"));}
    const auto valid=s.runtime->revalidate();if(!valid){return Return::failure(valid.error());}
    const auto journal=s.workspace->revalidate();if(!journal){return Return::failure(journal.error());}
    DismMountedImageInfo* rows{};UINT count{};
    const HRESULT hr=s.query(&rows,&count);
    struct Rows final {
      DismMountedImageInfo* data;NativeDismState& state;
      HRESULT release(){if(!data){return S_OK;}const HRESULT disposed=state.dispose(data);data=nullptr;
        if(disposed!=S_OK){state.unknown=true;state.unknown_code=static_cast<DWORD>(disposed);}return disposed;}
      ~Rows(){(void)release();}
    } allocated{rows,s};
    const auto reject=[&](clonecore::Error problem)->Return{
      if(allocated.release()!=S_OK){return Return::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"DISM照会メモリの解放状態が未確定です"));}
      return Return::failure(std::move(problem));
    };
    if(hr!=S_OK){return reject(query_error(ErrorCode::query_failed,static_cast<DWORD>(hr),L"DISMがマウント一覧を返せませんでした"));}
    if(count>256U || (count!=0U && rows==nullptr)) {
      return reject(query_error(ErrorCode::invalid_data,ERROR_INVALID_DATA,L"DISMのマウント一覧が安全上限外です"));
    }
    std::vector<MountedMediaWimObservation> result;
    for(UINT index=0;index<count;++index) {
      const auto& row=rows[index];
      if(!row.MountPath || !row.ImageFilePath || wcsnlen_s(row.MountPath,32768U)==0U ||
          wcsnlen_s(row.MountPath,32768U)>=32768U || wcsnlen_s(row.ImageFilePath,32768U)==0U ||
          wcsnlen_s(row.ImageFilePath,32768U)>=32768U) {
        return reject(query_error(ErrorCode::invalid_data,ERROR_INVALID_DATA,L"DISMのパス情報が不正です"));
      }
      result.push_back({row.MountPath,row.ImageFilePath,row.ImageIndex,
          row.MountMode==DismReadWrite,row.MountStatus==DismMountStatusOk});
    }
    const HRESULT disposed=allocated.release();
    if(disposed!=S_OK){return Return::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"DISM照会メモリの解放状態が未確定です"));}
    const auto after=s.runtime->revalidate();if(!after){return Return::failure(after.error());}
    const auto journal_after=s.workspace->revalidate();if(!journal_after){return Return::failure(journal_after.error());}
    return Return::success(std::move(result));
  }
  Result<RescueWimImageObservation> inspect_owned_rescue_wim() override {
    using Return=Result<RescueWimImageObservation>;
    auto& s=*state;
    if(s.unknown||!s.initialized||!s.module||!s.image_query){
      return Return::failure(query_error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"実WIM形式を照会できる状態ではありません"));
    }
    auto valid=s.runtime->revalidate();if(!valid){return Return::failure(valid.error());}
    valid=s.workspace->revalidate();if(!valid){return Return::failure(valid.error());}
    auto binding=s.owner->reserve_servicing();if(!binding){return Return::failure(binding.error());}
    // The real private binding remains reserved while the temporary read-only
    // open excludes every servicing/content writer. Its retained owner holds
    // exclude path replacement; no arbitrary caller path enters the SDK.
    clonecore::UniqueHandle image(CreateFileW(s.owner->wim_path().c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO file{};LARGE_INTEGER size{};
    if(!image||!GetFileInformationByHandleEx(image.get(),FileAttributeTagInfo,&tag,sizeof(tag))||
        !GetFileInformationByHandleEx(image.get(),FileStandardInfo,&file,sizeof(file))||!GetFileSizeEx(image.get(),&size)){
      return Return::failure(query_error(ErrorCode::query_failed,GetLastError(),L"所有WIMを読取り専用で保持できません"));
    }
    if((tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))!=0U||
        file.NumberOfLinks!=1U||size.QuadPart<=0||size.QuadPart>32LL*1024LL*1024LL*1024LL){
      return Return::failure(query_error(ErrorCode::invalid_data,ERROR_INVALID_DATA,L"所有WIMの属性・寸法が安全範囲にありません"));
    }
    DismImageInfo* rows{};UINT count{};
    const HRESULT hr=s.image_query(s.owner->wim_path().c_str(),&rows,&count);
    struct Images final {
      DismImageInfo* data;NativeDismState& state;
      HRESULT release(){if(!data){return S_OK;}const auto released=state.dispose(data);data=nullptr;
        if(released!=S_OK){state.unknown=true;state.unknown_code=static_cast<DWORD>(released);
          state.owner->quarantine_binding_until_process_exit();}return released;}
      ~Images(){(void)release();}
    } allocated{rows,s};
    const auto reject=[&](clonecore::Error problem)->Return{
      if(allocated.release()!=S_OK){return Return::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"WIM形式照会メモリの解放が未確定です"));}
      return Return::failure(std::move(problem));
    };
    if(hr!=S_OK){return reject(query_error(ErrorCode::query_failed,static_cast<DWORD>(hr),L"SDKが所有WIMの形式を確認できません"));}
    if(count!=1U||!rows){return reject(query_error(ErrorCode::invalid_data,ERROR_INVALID_DATA,L"単一indexのレスキューWIMが必要です"));}
    const auto& row=rows[0];
    if(row.ImageType!=DismImageTypeWim||row.ImageIndex!=1U||row.Architecture!=PROCESSOR_ARCHITECTURE_AMD64||
        row.MajorVersion!=10U||row.ImageSize==0U||row.ImageSize>128ULL*1024ULL*1024ULL*1024ULL||
        !row.InstallationType||wcsnlen_s(row.InstallationType,256U)>=256U||
        _wcsicmp(row.InstallationType,L"WindowsPE")!=0){
      return reject(query_error(ErrorCode::verification_failed,ERROR_BAD_FORMAT,L"所有画像が対応するx64 WindowsPEのindex 1ではありません"));
    }
    RescueWimImageObservation result{row.ImageIndex,row.Architecture,row.MajorVersion,row.Build,
        row.ImageSize,row.InstallationType};
    if(allocated.release()!=S_OK){return Return::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,L"WIM形式照会メモリの解放が未確定です"));}
    valid=s.runtime->revalidate();if(!valid){return Return::failure(valid.error());}
    valid=s.workspace->revalidate();if(!valid){return Return::failure(valid.error());}
    return Return::success(std::move(result));
  }
 private:
  clonecore::Status uncertain_write(DWORD code,std::wstring message){
    state->unknown=true;state->unknown_code=code;
    state->owner->quarantine_binding_until_process_exit();
    return clonecore::Status::failure(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,std::move(message)));
  }
  clonecore::Status servicing_inputs(){
    auto& s=*state;
    if(s.unknown||!s.initialized||!s.module||!s.mount||!s.unmount){
      return clonecore::Status::failure(query_error(ErrorCode::query_failed,ERROR_INVALID_STATE,L"所有WIMを操作できるSDK状態ではありません"));
    }
    auto valid=s.owner->revalidate_installed_adk_inputs();if(!valid){return valid;}
    auto installed=s.owner->installed_adk_report();if(!installed){return clonecore::Status::failure(installed.error());}
    const auto expected=installed.value().dism_path.lexically_normal().native();
    const auto loaded=s.dism_executable.lexically_normal().native();
    if(expected.size()>=32768U||loaded.size()>=32768U||
        CompareStringOrdinal(expected.c_str(),static_cast<int>(expected.size()),loaded.c_str(),static_cast<int>(loaded.size()),TRUE)!=CSTR_EQUAL){
      return clonecore::Status::failure(query_error(ErrorCode::identity_mismatch,ERROR_BAD_PATHNAME,L"操作SDKが所有ADK入力と異なります"));
    }
    valid=s.runtime->revalidate();if(!valid){return valid;}
    return s.workspace->revalidate();
  }
};
template<class T> T entry(HMODULE module,const char* name) {
  static_assert(sizeof(T)==sizeof(FARPROC));return std::bit_cast<T>(GetProcAddress(module,name));
}
#endif
}

Result<std::unique_ptr<IWimMountInspector>> make_windows_wim_mount_inspector(
    const AdkCandidateReport& adk,std::shared_ptr<OwnedMediaWim> owner) {
  using Return=Result<std::unique_ptr<IWimMountInspector>>;
  if(!elevated()){return Return::failure(query_error(ErrorCode::access_denied,
      ERROR_ELEVATION_REQUIRED,L"管理者権限が必要です。この処理からUACは要求しません"));}
  if(!owner || adk.architecture!=L"amd64" || !adk.microsoft_tools_trusted ||
      !adk.dism_path.is_absolute()) {
    return Return::failure(query_error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"所有作業領域と検証済みx64 ADK情報が必要です"));
  }
#if !YTEC_HAVE_DISM_SDK
  return Return::failure(query_error(ErrorCode::unsupported_platform,ERROR_NOT_SUPPORTED,
      L"このビルドにはADK DISM SDKの照会経路がありません"));
#else
  auto inspector=std::make_unique<DismInspector>();
  if(!inspector->state->reservation.owns()){return Return::failure(query_error(ErrorCode::query_failed,ERROR_BUSY,L"別のDISM API照会が使用中です"));}
  inspector->state->owner=std::move(owner);
  inspector->state->dism_executable=adk.dism_path;
  const auto reject=[&](clonecore::Error problem)->Return{
    const auto closed=inspector->close();
    if(!closed){return Return::failure(closed.error());}
    return Return::failure(std::move(problem));
  };
  auto held=hold_signed_dism_api_runtime_tree(adk.dism_path);if(!held){return reject(held.error());}
  inspector->state->runtime=held.take_value();
  const auto verified=inspector->state->runtime->revalidate();if(!verified){return reject(verified.error());}
  const auto dll=adk.dism_path.parent_path()/L"dismapi.dll";
  inspector->state->module=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
  if(!inspector->state->module){return reject(query_error(ErrorCode::query_failed,GetLastError(),L"検証済みADK DISM APIを読込めません"));}
  std::vector<wchar_t> loaded(32768U);const DWORD loaded_size=GetModuleFileNameW(inspector->state->module,loaded.data(),static_cast<DWORD>(loaded.size()));
  if(loaded_size==0U || loaded_size>=loaded.size() || _wcsicmp(loaded.data(),dll.c_str())!=0) {
    return reject(query_error(ErrorCode::identity_mismatch,ERROR_BAD_PATHNAME,L"読込まれたDISM APIが保持対象と一致しません"));
  }
  inspector->state->initialize=entry<decltype(&DismInitialize)>(inspector->state->module,"DismInitialize");
  inspector->state->shutdown=entry<decltype(&DismShutdown)>(inspector->state->module,"DismShutdown");
  inspector->state->query=entry<decltype(&DismGetMountedImageInfo)>(inspector->state->module,"DismGetMountedImageInfo");
  inspector->state->image_query=entry<decltype(&DismGetImageInfo)>(inspector->state->module,"DismGetImageInfo");
  inspector->state->mount=entry<decltype(&DismMountImage)>(inspector->state->module,"DismMountImage");
  inspector->state->unmount=entry<decltype(&DismUnmountImage)>(inspector->state->module,"DismUnmountImage");
  inspector->state->open_session=entry<decltype(&DismOpenSession)>(inspector->state->module,"DismOpenSession");
  inspector->state->close_session=entry<decltype(&DismCloseSession)>(inspector->state->module,"DismCloseSession");
  inspector->state->add_package=entry<decltype(&DismAddPackage)>(inspector->state->module,"DismAddPackage");
  inspector->state->packages=entry<decltype(&DismGetPackages)>(inspector->state->module,"DismGetPackages");
  inspector->state->dispose=entry<decltype(&DismDelete)>(inspector->state->module,"DismDelete");
  if(!inspector->state->initialize || !inspector->state->shutdown || !inspector->state->query || !inspector->state->image_query || !inspector->state->mount || !inspector->state->unmount || !inspector->state->dispose || !inspector->state->open_session || !inspector->state->close_session || !inspector->state->add_package || !inspector->state->packages) {
    return reject(query_error(ErrorCode::query_failed,ERROR_PROC_NOT_FOUND,L"DISM APIの必要関数がありません"));
  }
  auto workspace=detail::create_owned_dism_query_workspace(inspector->state->owner);
  if(!workspace){return reject(workspace.error());}
  inspector->state->workspace=workspace.take_value();
  const auto& scratch=inspector->state->workspace->scratch_path();
  const auto& log=inspector->state->workspace->log_path();
  const HRESULT hr=inspector->state->initialize(DismLogErrors,log.c_str(),scratch.c_str());
  if(hr!=S_OK){
    // A failed initialize does not authorize shutdown of a possibly foreign
    // API owner. Preserve the whole state until this process exits.
    inspector->state->unknown=true;inspector->state->unknown_code=static_cast<DWORD>(hr);
    inspector->state->owner->quarantine_binding_until_process_exit();
    return reject(query_error(ErrorCode::internal_error,ERROR_INVALID_STATE,
        L"DISM API初期化状態が未確定です。親プロセスを終了してください。code="+std::to_wstring(static_cast<DWORD>(hr))));
  }
  inspector->state->initialized=true;
  return Return::success(std::move(inspector));
#endif
}
}
