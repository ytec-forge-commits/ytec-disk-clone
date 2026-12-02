#include "ytec/mediabuilder/driver_execution.h"
#include <Windows.h>
#include <mutex>
#include <optional>

namespace ytec::mediabuilder {
namespace {
clonecore::Error session_error(clonecore::ErrorCode code,DWORD native,std::wstring message){
  return {.code=code,.native_code=native,.operation=L"ドライバー実行保持",.message=std::move(message)};
}
bool same_plan(const DriverInjectionPlan& a,const DriverInjectionPlan& b){
  return a.dism_path()==b.dism_path()&&a.mounted_image_root()==b.mounted_image_root()&&
      a.items()==b.items()&&a.commands()==b.commands();
}
bool exact_commands(const DriverInjectionPlan& p){
  if(p.items().empty()||p.items().size()!=p.commands().size()){return false;}
  for(std::size_t i=0;i<p.items().size();++i){
    const auto& c=p.commands()[i];
    if(c.executable!=p.dism_path()||c.arguments!=std::vector<std::wstring>{
        L"/English",L"/Image:"+p.mounted_image_root().native(),L"/Add-Driver",L"/Driver:"+p.items()[i].inf_path.native()}){return false;}
  }
  return true;
}
class OrderedSession final:public IDriverInjectionSession {
 public:
  OrderedSession(DriverInjectionPlan p,std::unique_ptr<IDriverInjectionExecutionContext> c)
      :plan_(std::move(p)),context_(std::move(c)){}
  clonecore::Status revalidate_before_command(const DriverInjectionPlan& p,std::size_t index) override {
    std::unique_lock lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock()){return clonecore::Status::failure(session_error(clonecore::ErrorCode::query_failed,ERROR_BUSY,L"別の追加処理が実行中です"));}
    if(poisoned_||pending_||index!=next_||next_>=plan_.commands().size()||!same_plan(p,plan_)){
      poisoned_=true;pending_.reset();
      return clonecore::Status::failure(session_error(clonecore::ErrorCode::identity_mismatch,ERROR_INVALID_DATA,L"選択計画または追加順序が一致しません"));
    }
    const auto valid=context_->revalidate();
    if(!valid){poisoned_=true;return valid;}
    pending_=index;return clonecore::success_status();
  }
  clonecore::Result<std::uint32_t> add_driver(const DriverInjectionCommand& command) override {
    using Return=clonecore::Result<std::uint32_t>;
    std::unique_lock lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock()){return Return::failure(session_error(clonecore::ErrorCode::query_failed,ERROR_BUSY,L"別の追加処理が実行中です"));}
    if(poisoned_||!pending_||*pending_!=next_||next_>=plan_.commands().size()||command!=plan_.commands()[next_]){
      poisoned_=true;pending_.reset();
      return Return::failure(session_error(clonecore::ErrorCode::identity_mismatch,ERROR_INVALID_DATA,L"確認済みの単回追加コマンドではありません"));
    }
    pending_.reset();
    // Repeat immediately at the launch boundary, even if a caller delayed
    // between its authorization request and this one-use command.
    const auto valid=context_->revalidate();
    if(!valid){poisoned_=true;return Return::failure(valid.error());}
    const auto launched=context_->launch(command);
    if(!launched||launched.value()!=ERROR_SUCCESS){poisoned_=true;return launched;}
    const auto after=context_->revalidate();
    if(!after){poisoned_=true;return Return::failure(after.error());}
    ++next_;return launched;
  }
  clonecore::Status finish() override {
    std::unique_lock lock(mutex_,std::try_to_lock);
    if(!lock.owns_lock()){return clonecore::Status::failure(session_error(clonecore::ErrorCode::query_failed,ERROR_BUSY,L"別の追加処理が実行中です"));}
    if(poisoned_||finished_||pending_||next_!=plan_.commands().size()){
      poisoned_=true;pending_.reset();return clonecore::Status::failure(session_error(clonecore::ErrorCode::query_failed,ERROR_INVALID_STATE,L"全追加処理の正常終了が必要です"));}
    const auto valid=context_->revalidate();if(!valid){poisoned_=true;return valid;}
    const auto closed=context_->finish();if(!closed){poisoned_=true;return closed;}
    finished_=true;return clonecore::success_status();
  }
 private:
  DriverInjectionPlan plan_;
  std::unique_ptr<IDriverInjectionExecutionContext> context_;
  std::mutex mutex_;
  std::size_t next_{};
  std::optional<std::size_t> pending_;
  bool poisoned_{};
  bool finished_{};
};
}
clonecore::Result<std::unique_ptr<IDriverInjectionSession>> make_ordered_driver_injection_session(
    const DriverInjectionPlan& plan,std::unique_ptr<IDriverInjectionExecutionContext> context) {
  using Return=clonecore::Result<std::unique_ptr<IDriverInjectionSession>>;
  if(!context||!exact_commands(plan)){
    return Return::failure(session_error(clonecore::ErrorCode::invalid_argument,ERROR_INVALID_DATA,L"選択計画と対象・入力の保持が必要です"));}
  const auto valid=context->revalidate();if(!valid){return Return::failure(valid.error());}
  return Return::success(std::make_unique<OrderedSession>(plan,std::move(context)));
}
clonecore::Result<DriverInjectionExecutionReport> execute_driver_injection(
    const DriverInjectionPlan& plan, IDriverInjectionPlatform& platform) {
  using Result=clonecore::Result<DriverInjectionExecutionReport>;
  if(plan.items().empty() || plan.items().size()!=plan.commands().size()) {
    return Result::failure({.code=clonecore::ErrorCode::invalid_argument,
        .native_code=ERROR_INVALID_DATA,.operation=L"ドライバー追加実行",
        .message=L"明示選択されたドライバー追加計画が必要です"});
  }
  auto opened=platform.open_verified_session(plan);
  if(!opened){return Result::failure(opened.error());}
  auto session=opened.take_value();
  if(!session) {
    return Result::failure({.code=clonecore::ErrorCode::internal_error,
        .native_code=ERROR_INVALID_HANDLE,.operation=L"ドライバー追加実行",
        .message=L"対象WIMとドライバーの検証済み保持状態がありません"});
  }
  DriverInjectionExecutionReport report;
  for(std::size_t index=0;index<plan.commands().size();++index) {
    const auto verified=session->revalidate_before_command(plan,index);
    if(!verified){return Result::failure(verified.error());}
    const auto executed=session->add_driver(plan.commands()[index]);
    if(!executed){return Result::failure(executed.error());}
    if(executed.value()!=ERROR_SUCCESS) {
      return Result::failure({.code=clonecore::ErrorCode::io_failed,
          .native_code=executed.value(),.operation=L"ドライバー追加DISM",
          .message=L"ドライバー追加が正常終了しませんでした。作業WIMを破棄し、媒体を公開しないでください"});
    }
    ++report.completed_commands;
  }
  const auto finished=session->finish();if(!finished){return Result::failure(finished.error());}
  return Result::success(report);
}
}  // namespace ytec::mediabuilder
