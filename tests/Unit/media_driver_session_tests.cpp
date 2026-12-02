#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/mediabuilder/owned_media_wim.h"
#include "../../src/MediaBuilder/src/owned_driver_process.h"
#include "../../src/MediaBuilder/src/dism_api_reservation.h"
#include "../../src/MediaBuilder/src/owned_dism_query_workspace.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <iostream>
#include <stdexcept>
#include <thread>
namespace {
namespace media=ytec::mediabuilder;
using ytec::clonecore::Result;using ytec::clonecore::Status;
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
struct State {unsigned validations{},launches{},fail_validation{},finishes{};std::uint32_t exit{};bool launch_error{},changed_after_authorization{},changed_on_launch{},finish_error{};};
class Context final:public media::IDriverInjectionExecutionContext {
 public:
  explicit Context(State& s):state(s){}
  Status finish() override {
    ++state.finishes;
    if(state.finish_error){return Status::failure({.code=ytec::clonecore::ErrorCode::query_failed,.native_code=ERROR_BUSY,
        .operation=L"Synthetic unknown SDK shutdown",.message=L"unknown"});}
    return ytec::clonecore::success_status();
  }
  Status revalidate() override {
    ++state.validations;
    if(state.validations==state.fail_validation||state.changed_after_authorization){
      return Status::failure({.code=ytec::clonecore::ErrorCode::identity_mismatch,.native_code=ERROR_FILE_INVALID,
          .operation=L"Synthetic changed source",.message=L"changed"});}
    return ytec::clonecore::success_status();
  }
  Result<std::uint32_t> launch(const media::DriverInjectionCommand&) override {
    ++state.launches;
    if(state.changed_on_launch){state.changed_after_authorization=true;}
    if(state.launch_error){return Result<std::uint32_t>::failure({.code=ytec::clonecore::ErrorCode::io_failed,
        .native_code=ERROR_ACCESS_DENIED,.operation=L"Synthetic launch",.message=L"denied"});}
    return Result<std::uint32_t>::success(state.exit);
  }
 private: State& state;
};
media::DriverInjectionPlan plan(bool different=false,bool different_hash=false,
    const std::filesystem::path& mount=L"C:/OwnedWim/working/mount",
    const std::filesystem::path& dism=L"C:/SyntheticADK/dism.exe"){
  const std::string id(64U,different?'c':'a'),other(64U,'b');
  std::vector<media::DriverPackageCandidate> candidates;
  for(const auto& item:{id,other}){
    media::DriverCandidateEvidence e{.candidate_id=item,.origin=media::DriverOrigin::manufacturer_folder,
      .category=media::DriverCategory::storage_controller,.display_name=L"Synthetic storage",.provider=L"Synthetic",
      .present_device_names={},.inf_path=L"C:/SyntheticDrivers/"+std::wstring(1U,static_cast<wchar_t>(item[0]))+L"/storage.inf",
      .package_root=L"C:/SyntheticDrivers/"+std::wstring(1U,static_cast<wchar_t>(item[0])),
      .catalog_path=L"C:/SyntheticDrivers/"+std::wstring(1U,static_cast<wchar_t>(item[0]))+L"/storage.cat",
      .architecture=media::DriverArchitectureState::amd64_verified,.signature=media::DriverSignatureState::trusted_signed,
      .path_state=media::DriverPathState::verified_regular_tree,.signer=L"Synthetic signer",.inf_sha256=item,
      .package_tree_sha256=different_hash?std::string(64U,'d'):item,.package_total_bytes=100U,.package_file_count=3U};
    candidates.push_back(media::evaluate_driver_candidate(std::move(e)));
  }
  media::AdkCandidateReport adk{.architecture=L"amd64",.dism_path=L"C:/SyntheticADK/dism.exe",
      .microsoft_tools_trusted=true,.media_creation_permitted=true};
  adk.dism_path=dism;
  const std::vector<std::string> selected{id,other};
  auto built=media::build_driver_injection_plan(adk,mount,candidates,selected);
  check(built.has_value(),"valid synthetic selected plan required");return built.take_value();
}
auto open(const media::DriverInjectionPlan& p,State& s){
  auto opened=media::make_ordered_driver_injection_session(p,std::make_unique<Context>(s));
  check(opened.has_value(),"verified context must open an ordered session");return opened.take_value();
}
void ordered_once(){
  const auto p=plan();State s;auto session=open(p,s);
  check(session->revalidate_before_command(p,0U).has_value(),"first index validates");
  check(session->add_driver(p.commands()[0]).has_value(),"first selected command completes");
  check(session->revalidate_before_command(p,1U).has_value(),"second index validates");
  check(session->add_driver(p.commands()[1]).has_value(),"second selected command completes");
  check(!session->revalidate_before_command(p,0U),"completed session never restarts");
  check(!session->add_driver(p.commands()[0])&&s.launches==2U,"completed plan never launches a third command");
}
void misuse_is_terminal(){
  const auto p=plan();
  for(unsigned misuse=0;misuse<6U;++misuse){
    State s;auto session=open(p,s);
    if(misuse==0U){check(!session->add_driver(p.commands()[0]),"launch without validation rejected");}
    if(misuse==1U){check(!session->revalidate_before_command(p,1U),"out-of-order index rejected");}
    if(misuse==2U){check(!session->revalidate_before_command(plan(true),0U),"another selected plan rejected");}
    if(misuse==5U){
      const auto changed=plan(false,true);check(changed.commands()==p.commands(),"changed fingerprint fixture keeps exact commands");
      check(!session->revalidate_before_command(changed,0U),"same commands with another source fingerprint rejected");
    }
    if(misuse==3U||misuse==4U){
      check(session->revalidate_before_command(p,0U).has_value(),"prepare one-use authorization");
      if(misuse==3U){check(!session->revalidate_before_command(p,0U),"duplicate authorization rejected");}
      else{auto command=p.commands()[0];command.arguments.push_back(L"/ForceUnsigned");check(!session->add_driver(command),"changed arguments rejected");}
    }
    check(!session->revalidate_before_command(p,0U)&&!session->add_driver(p.commands()[0])&&s.launches==0U,
        "misuse poisons session and never falls back to original commands");
  }
}
void changed_input_and_failed_launch(){
  const auto p=plan();
  for(unsigned fault=0;fault<5U;++fault){
    State s;auto session=open(p,s);
    check(session->revalidate_before_command(p,0U).has_value(),"validate before injected fault");
    if(fault==0U){s.changed_after_authorization=true;}
    if(fault==1U){s.launch_error=true;}
    if(fault==2U){s.exit=3010U;}
    if(fault==3U){s.exit=5U;}
    if(fault==4U){s.changed_on_launch=true;}
    const auto launched=session->add_driver(p.commands()[0]);
    check((fault<2U||fault==4U)?!launched:(launched&&launched.value()==s.exit),"fault or nonzero exit propagates");
    check(!session->revalidate_before_command(p,0U)&&!session->revalidate_before_command(p,1U)&&
        !session->add_driver(p.commands()[0]),"failure forbids retries and further drivers");
    check(s.launches==(fault==0U?0U:1U),"input change prevents launch; terminal launch failure never repeats");
  }
}
void opening_requires_actual_validation(){
  const auto p=plan();State s;s.fail_validation=1U;
  check(!media::make_ordered_driver_injection_session(p,std::make_unique<Context>(s))&&s.launches==0U,
      "opening failure cannot create an executable session");
  check(!media::make_ordered_driver_injection_session(p,nullptr),"missing ownership/source context rejected");
  check(!media::make_ordered_driver_injection_session(media::DriverInjectionPlan{},std::make_unique<Context>(s)),
      "empty selection rejected");
}
void session_finish_is_required_and_single_use(){
  const auto p=plan();
  {State s;auto session=open(p,s);check(!session->finish()&&s.finishes==0U,"partial plan cannot finish or certify SDK shutdown");}
  for(bool fail:{false,true}){
    State s;s.finish_error=fail;auto session=open(p,s);
    for(std::size_t i=0;i<2U;++i){check(session->revalidate_before_command(p,i).has_value()&&session->add_driver(p.commands()[i]).has_value(),"complete selected commands before shutdown");}
    const auto finished=session->finish();
    check((fail?!finished:finished.has_value())&&s.finishes==1U,"terminal shutdown failure must propagate before a success report");
    check(!session->finish()&&s.finishes==1U,"finished or unknown session never repeats SDK shutdown");
  }
}
void native_platform_rejects_missing_and_foreign_ownership(){
  media::AdkCandidateReport adk{.architecture=L"amd64",.dism_path=L"C:/SyntheticADK/dism.exe",
      .dism_file_version={10U,0U,26100U,8972U},.microsoft_tools_trusted=true,
      .version_and_servicing_verified=true,.media_creation_permitted=true};
  const auto missing=media::make_windows_driver_injection_platform(adk,nullptr);
  check(!missing&&missing.error().code==ytec::clonecore::ErrorCode::invalid_argument,"native platform requires concrete owned WIM");
  const auto root=std::filesystem::current_path()/(L"driver-session-owner-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  auto created=media::create_owned_media_wim_work_area(root);check(created.has_value(),"native synthetic owner fixture");
  auto owner=created.take_value();
  auto opened=media::make_windows_driver_injection_platform(adk,owner);
  check(opened.has_value(),"native platform defers executable session until verified open");
  const auto rejected=opened.value()->open_verified_session(plan());
  check(!rejected&&rejected.error().code==ytec::clonecore::ErrorCode::identity_mismatch,
      "foreign mount rejected before source reads or child launch");
  check(!opened.value()->open_verified_session(plan()),"failed open cannot be retried in native platform");
  opened.take_value().reset();
  adk.root=std::filesystem::path(root.native()+L"-uninstalled-adk");
  adk.dism_path=adk.root/L"Deployment Tools/amd64/DISM/dism.exe";
  auto forged=media::make_windows_driver_injection_platform(adk,owner);
  check(forged.has_value(),"platform creation alone does not authorize servicing");
  const auto forged_result=forged.value()->open_verified_session(plan(false,false,owner->mount_path(),adk.dism_path));
  check(!forged_result&&forged_result.error().code==ytec::clonecore::ErrorCode::verification_failed&&
      forged_result.error().native_code==ERROR_REVISION_MISMATCH,
      "mutable caller trust flags cannot replace fresh native ADK layout, version and patch proof");
  forged.take_value().reset();owner.reset();std::error_code error;std::filesystem::remove(root,error);
}
void native_owned_process_preparation(){
  namespace detail=media::detail;
  const auto root=std::filesystem::current_path()/(L"driver-process-owner-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  auto created=media::create_owned_media_wim_work_area(root);check(created.has_value(),"new synthetic process owner");
  auto owner=created.take_value();
  const auto p=plan(false,false,owner->mount_path());
  check(!detail::create_owned_driver_process_workspace(owner,plan()),"another mount cannot prepare owned launch artifacts");
  check(SetEnvironmentVariableW(L"YTEC_SYNTHETIC_LAUNCH_SECRET",L"synthetic-unrelated-value")!=FALSE,"set synthetic ambient variable");
  auto prepared=detail::create_owned_driver_process_workspace(owner,p);
  check(SetEnvironmentVariableW(L"YTEC_SYNTHETIC_LAUNCH_SECRET",nullptr)!=FALSE,"remove only synthetic ambient variable");
  check(prepared.has_value(),"native preparation must create exclusive owned log and scratch artifacts");
  auto workspace=prepared.take_value();
  check(!detail::create_owned_driver_process_workspace(owner,p),"existing execution artifacts must never be adopted");
  check(!workspace->launch_spec(2U),"unselected third command cannot get launch settings");
  for(std::size_t i=0;i<2U;++i){
    const auto launch=workspace->launch_spec(i);check(launch.has_value(),"selected command launch settings");
    const auto& spec=launch.value();
    const auto log=root/L"driver-servicing"/(L"driver-"+std::to_wstring(i)+L".log");
    const auto scratch=root/L"driver-servicing"/L"scratch";
    check(spec.command.executable==p.dism_path()&&spec.working_directory==p.dism_path().parent_path(),"explicit pinned executable and held runtime working directory");
    check(spec.log_path==log&&spec.scratch_path==scratch&&spec.command.arguments.size()==8U&&
        spec.command.arguments[0]==L"/English"&&spec.command.arguments[1]==L"/Image:"+owner->mount_path().lexically_normal().native()&&
        spec.command.arguments[2]==L"/Add-Driver"&&spec.command.arguments[3]==L"/Driver:"+p.items()[i].inf_path.native()&&
        spec.command.arguments[4]==L"/LogPath:"+log.native()&&spec.command.arguments[5]==L"/ScratchDir:"+scratch.native()&&
        spec.command.arguments[6]==L"/NoRestart"&&spec.command.arguments[7]==L"/LogLevel:2","owned deterministic flags preserve only the selected INF and offline mount");
    check(spec.environment.size()>2U&&spec.environment.back()==L'\0'&&spec.environment[spec.environment.size()-2U]==L'\0',"explicit Unicode environment block is double terminated");
    std::vector<std::wstring> vars;
    for(std::size_t offset=0;offset<spec.environment.size()&&spec.environment[offset]!=L'\0';){
      std::wstring value(spec.environment.data()+offset);offset+=value.size()+1U;vars.push_back(std::move(value));
    }
    check(vars.size()==5U&&vars[0].starts_with(L"PATH=")&&vars[0].ends_with(L"\\System32")&&
        vars[1].starts_with(L"SystemRoot=")&&vars[2]==L"TEMP="+scratch.native()&&vars[3]==L"TMP="+scratch.native()&&vars[4].starts_with(L"windir="),
        "only essential system values and owned TEMP/TMP are passed, without ambient credentials or PATH");
    check(!MoveFileExW(scratch.c_str(),(root/L"moved-scratch").c_str(),0U)&&GetLastError()==ERROR_SHARING_VIOLATION,"scratch ownership prevents substitution");
    check(!DeleteFileW(log.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"owned log cannot be substituted before launch");
  }
  workspace.reset();owner.reset();
  for(const auto& relative:{L"driver-servicing/driver-0.log",L"driver-servicing/driver-1.log",L"driver-servicing/scratch",L"driver-servicing",L""}){
    std::error_code error;std::filesystem::remove(root/relative,error);
  }
}
void native_api_reservation_cross_thread_release(){
  auto token=std::make_unique<media::detail::DismApiReservation>();
  check(token->owns(),"first native API reservation must exclude concurrent owners");
  {media::detail::DismApiReservation rejected;check(!rejected.owns(),"second owner cannot enter the process-wide native API");}
  {media::detail::DismApiReservation still_rejected;check(!still_rejected.owns(),"destroying a rejected owner cannot clear the active reservation");}
  std::thread transferred([held=std::move(token)]() mutable {held.reset();});transferred.join();
  media::detail::DismApiReservation next;check(next.owns(),"confirmed close on another thread must release admission safely");
  next.release();next.release();
  media::detail::DismApiReservation after;check(after.owns(),"terminal release is idempotent and allows the next owner");
}
void separate_native_query_journals(){
  const auto root=std::filesystem::current_path()/(L"dism-query-owner-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  auto created=media::create_owned_media_wim_work_area(root);check(created.has_value(),"new synthetic query owner");
  auto owner=created.take_value();
  check(!media::detail::create_owned_dism_query_workspace(nullptr),"query journal needs native ownership");
  auto first=media::detail::create_owned_dism_query_workspace(owner);check(first.has_value(),"first exclusive SDK journal");
  const auto first_log=first.value()->log_path(),first_scratch=first.value()->scratch_path();
  const auto first_root=first_log.parent_path();
  check(first_root.parent_path()==root&&first_scratch.parent_path()==first_root,"journal remains under exact owned root");
  {
    ytec::clonecore::UniqueHandle writer(CreateFileW(first_log.c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(writer.valid(),"read identity hold permits native logging writer sharing reads");
    DWORD written{};check(WriteFile(writer.get(),"old",3U,&written,nullptr)&&written==3U,"write only synthetic query history");
  }
  check(first.value()->revalidate().has_value(),"mutable log content preserves held identity");
  check(!DeleteFileW(first_log.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"active query log cannot be replaced");
  check(!MoveFileExW(first_scratch.c_str(),(root/L"moved-scratch").c_str(),0U)&&GetLastError()==ERROR_SHARING_VIOLATION,"active SDK scratch cannot be substituted");
  first.take_value().reset();
  auto second=media::detail::create_owned_dism_query_workspace(owner);check(second.has_value(),"confirmed close allows a new SDK journal for same WIM");
  const auto second_log=second.value()->log_path(),second_scratch=second.value()->scratch_path();
  check(first_log!=second_log&&first_scratch!=second_scratch&&std::filesystem::file_size(first_log)==3U,
      "later SDK initialization must preserve previous log and use separate paths");
  check(second.value()->revalidate().has_value(),"fresh query workspace identity is verified");
  second.take_value().reset();owner.reset();
  for(const auto& path:{first_log,first_scratch,first_root,second_log,second_scratch,second_log.parent_path(),root}){
    std::error_code error;check(std::filesystem::remove(path,error)&&!error,"remove only closed synthetic query fixture objects");
  }
}
}
int main(){try{separate_native_query_journals();native_api_reservation_cross_thread_release();ordered_once();misuse_is_terminal();changed_input_and_failed_launch();opening_requires_actual_validation();session_finish_is_required_and_single_use();native_platform_rejects_missing_and_foreign_ownership();native_owned_process_preparation();
  std::cout<<"PASS: ordered driver session, exact selection and fail-stop launch\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}
