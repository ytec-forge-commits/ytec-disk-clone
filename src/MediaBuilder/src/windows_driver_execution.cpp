#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include "owned_driver_process.h"
#include <Windows.h>
#include <mutex>
namespace ytec::mediabuilder {
namespace {
using clonecore::Result;using clonecore::Status;using clonecore::ErrorCode;
clonecore::Error native_error(ErrorCode code,DWORD native,std::wstring message){
  return {.code=code,.native_code=native,.operation=L"所有WIMドライバー追加",.message=std::move(message)};
}
bool same_path(const std::filesystem::path& a,const std::filesystem::path& b){
  const auto x=a.lexically_normal().native(),y=b.lexically_normal().native();
  return x.size()<32768U&&y.size()<32768U&&CompareStringOrdinal(x.c_str(),static_cast<int>(x.size()),y.c_str(),static_cast<int>(y.size()),TRUE)==CSTR_EQUAL;
}
bool within(const std::filesystem::path& parent,const std::filesystem::path& child){
  const auto p=parent.lexically_normal(),c=child.lexically_normal();
  auto a=p.begin(),b=c.begin();
  for(;a!=p.end();++a,++b){if(b==c.end()||!same_path(*a,*b)){return false;}}
  return true;
}
Status verify_fresh_adk(const AdkCandidateReport& requested,const DriverInjectionPlan& plan){
  const auto root=requested.root.lexically_normal();
  if(!root.is_absolute()||root.root_name().native().size()!=2U||root==root.root_path()){
    return Status::failure(native_error(ErrorCode::verification_failed,ERROR_REVISION_MISMATCH,L"ローカルに導入したADKの正確な場所が必要です"));}
  const UINT type=GetDriveTypeW(root.root_path().c_str());
  if(type!=DRIVE_FIXED&&type!=DRIVE_REMOVABLE&&type!=DRIVE_RAMDISK){
    return Status::failure(native_error(ErrorCode::verification_failed,ERROR_REVISION_MISMATCH,L"ADKは検証済みローカル入力だけを使用します"));}
  auto environment=make_windows_adk_environment();
  const auto fresh=inspect_adk_candidate(root,L"amd64",*environment);
  if(!fresh.media_creation_permitted||!fresh.version_and_servicing_verified||!fresh.microsoft_tools_trusted||
      !same_path(fresh.dism_path,plan.dism_path())||!same_path(fresh.dism_path,requested.dism_path)||
      fresh.dism_file_version!=requested.dism_file_version){
    return Status::failure(native_error(ErrorCode::verification_failed,ERROR_REVISION_MISMATCH,L"ADKの実構成・Microsoft署名・必須版・更新適用を再検証できません"));}
  return clonecore::success_status();
}
// No shell or arbitrary public runner. A live/unknown child never causes a
// return which could release the session's source and working-WIM holds.
Result<std::uint32_t> run_to_terminal(detail::OwnedDriverLaunchSpec spec){
  const auto& command=spec.command;
  std::wstring line=bootrepair::quote_windows_argument(command.executable.native());
  for(const auto& arg:command.arguments){line+=L" "+bootrepair::quote_windows_argument(arg);}
  if(line.size()>=32767U){return Result<std::uint32_t>::failure(native_error(ErrorCode::invalid_argument,ERROR_BAD_ARGUMENTS,L"追加コマンドが安全上限を超えています"));}
  std::vector<wchar_t> mutable_line(line.begin(),line.end());mutable_line.push_back(L'\0');
  STARTUPINFOW startup{};startup.cb=sizeof(startup);
  PROCESS_INFORMATION info{};
  if(!CreateProcessW(command.executable.c_str(),mutable_line.data(),nullptr,nullptr,FALSE,
      CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,spec.environment.data(),spec.working_directory.c_str(),&startup,&info)){
    return Result<std::uint32_t>::failure(native_error(ErrorCode::io_failed,GetLastError(),L"検証済みDISMを起動できません"));}
  clonecore::UniqueHandle process(info.hProcess),thread(info.hThread);
  // A timeout is observation only. Never terminate a servicing writer or
  // discard its mount while this original process handle is not signaled.
  for(;;){
    const DWORD waited=WaitForSingleObject(process.get(),1000U);
    if(waited==WAIT_OBJECT_0){break;}
    if(waited!=WAIT_TIMEOUT){Sleep(1000U);}
  }
  DWORD exit{};
  if(!GetExitCodeProcess(process.get(),&exit)){
    return Result<std::uint32_t>::failure(native_error(ErrorCode::query_failed,GetLastError(),L"終了済みDISMの終了コードを取得できません"));}
  return Result<std::uint32_t>::success(exit);
}
class NativeContext final:public IDriverInjectionExecutionContext {
 public:
  Status finish() override {
    const auto closed=inspector_->close();
    if(!closed){owner_->quarantine_binding_until_process_exit();}
    return closed;
  }
  ~NativeContext() override {
    if(!inspector_->close()){
      owner_->quarantine_binding_until_process_exit();
      // Unknown SDK state is a fail-stop, not an ordinary RAII cleanup.
      // Retain original inputs, concrete binding, API/module and log holds
      // together until process exit. API admission rejects further sessions.
      (void)workspace_.release();(void)inspector_.release();(void)sources_.release();(void)lease_.release();
    }
  }
  NativeContext(DriverInjectionPlan plan,AdkCandidateReport adk,std::shared_ptr<OwnedMediaWim> owner,
      std::unique_ptr<OwnedWimServicingLease> lease,std::unique_ptr<IDriverInjectionSourceLease> sources,
      std::unique_ptr<IWimMountInspector> inspector,std::unique_ptr<detail::OwnedDriverProcessWorkspace> workspace)
      :plan_(std::move(plan)),adk_(std::move(adk)),owner_(std::move(owner)),lease_(std::move(lease)),sources_(std::move(sources)),
        inspector_(std::move(inspector)),workspace_(std::move(workspace)){}
  Status revalidate() override {
    auto valid=sources_->revalidate();if(!valid){return valid;}
    valid=verify_fresh_adk(adk_,plan_);if(!valid){return valid;}
    valid=owner_->revalidate_mounted_wim(*inspector_);if(!valid){return valid;}
    const auto paths=workspace_->launch_spec(0U);if(!paths){return Status::failure(paths.error());}
    return sources_->revalidate();
  }
  Result<std::uint32_t> launch(const DriverInjectionCommand& command) override {
    if(next_>=plan_.commands().size()||command!=plan_.commands()[next_]){
      return Result<std::uint32_t>::failure(native_error(ErrorCode::identity_mismatch,ERROR_INVALID_DATA,L"封印した単回追加コマンドではありません"));}
    auto spec=workspace_->launch_spec(next_);if(!spec){return Result<std::uint32_t>::failure(spec.error());}
    const auto exited=run_to_terminal(spec.take_value());
    if(exited&&exited.value()==0U){++next_;}
    return exited;
  }
 private:
  DriverInjectionPlan plan_;AdkCandidateReport adk_;
  std::shared_ptr<OwnedMediaWim> owner_;
  std::unique_ptr<OwnedWimServicingLease> lease_;
  std::unique_ptr<IDriverInjectionSourceLease> sources_;
  // Destroy API/module before the outer input exclusions and WIM ownership.
  std::unique_ptr<IWimMountInspector> inspector_;
  std::unique_ptr<detail::OwnedDriverProcessWorkspace> workspace_;
  std::size_t next_{};
};
class NativePlatform final:public IDriverInjectionPlatform {
 public:
  NativePlatform(AdkCandidateReport adk,std::shared_ptr<OwnedMediaWim> owner):adk_(std::move(adk)),owner_(std::move(owner)){}
  Result<std::unique_ptr<IDriverInjectionSession>> open_verified_session(const DriverInjectionPlan& plan) override {
    using Return=Result<std::unique_ptr<IDriverInjectionSession>>;
    std::unique_lock lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock()||consumed_){return Return::failure(native_error(ErrorCode::query_failed,ERROR_BUSY,L"この追加保持は既に使用されています"));}
    consumed_=true;
    if(!same_path(plan.mounted_image_root(),owner_->mount_path())||!same_path(plan.dism_path(),adk_.dism_path)||plan.items().empty()){
      return Return::failure(native_error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"選択計画のWIMとDISMが所有対象に一致しません"));}
    const auto runtime=plan.dism_path().parent_path();
    if(within(owner_->root(),runtime)||within(runtime,owner_->root())){
      return Return::failure(native_error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"作業領域と元ADK入力は分離してください"));}
    for(const auto& item:plan.items()){
      if(within(owner_->root(),item.package_root)||within(item.package_root,owner_->root())){
        return Return::failure(native_error(ErrorCode::identity_mismatch,ERROR_FILE_INVALID,L"作業領域と元ドライバー入力は分離してください"));}
    }
    const auto fresh=verify_fresh_adk(adk_,plan);if(!fresh){return Return::failure(fresh.error());}
    auto lease=owner_->reserve_servicing();if(!lease){return Return::failure(lease.error());}
    auto sources=hold_driver_injection_sources(plan);if(!sources){return Return::failure(sources.error());}
    // Construct the real typed SDK inspector here; no caller-supplied fake
    // query or process runner can authorize the native product adapter.
    auto workspace=detail::create_owned_driver_process_workspace(owner_,plan);if(!workspace){return Return::failure(workspace.error());}
    auto inspector=make_windows_wim_mount_inspector(adk_,owner_);
    if(!inspector){
      if(inspector.error().code==ErrorCode::internal_error&&inspector.error().native_code==ERROR_INVALID_STATE){
        // Factory initialization attempted but is unknown. Its own API state
        // is quarantined; keep this outer input/servicing protection too.
        (void)workspace.value().release();(void)sources.value().release();(void)lease.value().release();
      }
      return Return::failure(inspector.error());
    }
    return make_ordered_driver_injection_session(plan,std::make_unique<NativeContext>(
        plan,adk_,owner_,lease.take_value(),sources.take_value(),inspector.take_value(),workspace.take_value()));
  }
 private:
  AdkCandidateReport adk_;std::shared_ptr<OwnedMediaWim> owner_;std::mutex mutex_;bool consumed_{};
};
}
clonecore::Result<std::unique_ptr<IDriverInjectionPlatform>> make_windows_driver_injection_platform(
    const AdkCandidateReport& adk,std::shared_ptr<OwnedMediaWim> owner) {
  using Return=clonecore::Result<std::unique_ptr<IDriverInjectionPlatform>>;
  if(!owner||adk.architecture!=L"amd64"||!adk.microsoft_tools_trusted||!adk.media_creation_permitted||
      !adk.version_and_servicing_verified||adk.dism_file_version.major==0U||!adk.dism_path.is_absolute()||adk.dism_path.filename()!=L"dism.exe"){
    return Return::failure(native_error(ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"所有WIMと署名・版・必須更新を検証済みのx64 ADK情報が必要です"));}
  return Return::success(std::make_unique<NativePlatform>(adk,std::move(owner)));
}
}
