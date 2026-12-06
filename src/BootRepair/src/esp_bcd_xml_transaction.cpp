#include "ytec/bootrepair/esp_bcd_xml_transaction.h"

#include <Windows.h>

namespace ytec::bootrepair {
namespace {
using clonecore::Result;
using clonecore::Status;

clonecore::Error invalid() {
  return {.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_REVISION_MISMATCH,
      .operation=L"ESP BCD/LOG and XML transaction",
      .message=L"対象の一組または永続記録を確認できません。 / The target set or durable record is not verified."};
}
std::optional<WinReMetadataFile> role_file(const EspBcdXmlPreparation& plan,
    std::size_t role,bool staged) {
  if(role==static_cast<std::size_t>(EspBcdXmlRole::recovery_xml)){
    if(!plan.recovery_xml)return std::nullopt;
    return staged?plan.recovery_xml->staged:plan.recovery_xml->prior;
  }
  if(role==4U)return staged?plan.staged_xml:plan.prior_xml;
  return staged?plan.staged_bcd[role]:plan.prior_bcd[role];
}
bool same_file(const WinReMetadataFile& a,const WinReMetadataFile& b,
    std::size_t role,bool initial=false) {
  return a.identity.volume_serial_number==b.identity.volume_serial_number &&
      a.identity.length==b.identity.length &&
      a.identity.last_write_time==b.identity.last_write_time &&
      a.sha256==b.sha256 &&
      ((!initial && role<4U) || a.identity.file_id==b.identity.file_id) &&
      (!initial || a.identity.change_time==b.identity.change_time);
}
bool same_optional(const std::optional<WinReMetadataFile>& a,
    const std::optional<WinReMetadataFile>& b,std::size_t role,bool initial=false) {
  return a.has_value()==b.has_value() && (!a || same_file(*a,*b,role,initial));
}
bool state_matches(const EspBcdXmlPreparation& plan,
    const EspBcdXmlSnapshot& snapshot,bool installed,bool exact_initial=true) {
  for(std::size_t i=0;i<snapshot.size();++i){
    const auto prior=role_file(plan,i,false),staged=role_file(plan,i,true);
    const auto& row=snapshot[i];
    if(installed){
      if(!same_optional(row[0],staged,i) || row[1] ||
          !same_optional(row[2],prior,i))return false;
    }else if(!same_optional(row[0],prior,i,exact_initial) ||
        !same_optional(row[1],staged,i,exact_initial) || row[2])return false;
  }
  return true;
}
Status target(IWinReRegistrationTargetGuard& guard,EspBcdXmlReport& report) {
  auto result=guard.revalidate_target();
  if(result)++report.target_revalidations;
  else{report.replacement_set_verified=false;report.original_set_verified=false;
    report.terminal_record_verified=false;}
  return result;
}
Result<EspBcdXmlSnapshot> observe(IEspBcdXmlSession& session,
    IWinReRegistrationTargetGuard& guard,EspBcdXmlReport& report) {
  auto proof=target(guard,report);
  if(!proof)return Result<EspBcdXmlSnapshot>::failure(proof.error());
  auto snapshot = session.observe();
  if (!snapshot) return snapshot;
  proof = target(guard, report);
  if (!proof) return Result<EspBcdXmlSnapshot>::failure(proof.error());
  return snapshot;
}
bool same_plan(const EspBcdXmlPreparation& a,const EspBcdXmlPreparation& b) {
  const auto left=serialize_esp_bcd_xml_record({a,EspBcdXmlRecordState::prepared,false});
  const auto right=serialize_esp_bcd_xml_record({b,EspBcdXmlRecordState::prepared,false});
  return left && right && left.value()==right.value();
}
Result<std::optional<EspBcdXmlRecordState>> read_record(
    const EspBcdXmlPreparation& plan,IEspBcdXmlRecordStore& records,
    IWinReRegistrationTargetGuard& guard,EspBcdXmlReport& report) {
  using R=Result<std::optional<EspBcdXmlRecordState>>;
  const auto proof=target(guard,report);
  if(!proof)return R::failure(proof.error());
  auto read=records.read();if(!read)return R::failure(read.error());
  if(!read.value())return R::success(std::nullopt);
  const auto state=read.value()->state;
  if(!read.value()->durability_verified || !same_plan(plan,read.value()->preparation) ||
      (state!=EspBcdXmlRecordState::prepared &&
       state!=EspBcdXmlRecordState::committed &&
       state!=EspBcdXmlRecordState::rolled_back))
    return R::failure(invalid());
  return R::success(state);
}
Status flush(IEspBcdXmlSession& session,IWinReRegistrationTargetGuard& guard,
    EspBcdXmlReport& report) {
  auto proof=target(guard,report);
  return proof?session.flush_owned():proof;
}
enum class RoleState : std::uint8_t { initial, retired, installed, neutral };
using RoleStates=std::array<RoleState,std::tuple_size_v<EspBcdXmlSnapshot>>;
Result<RoleStates> classify(const EspBcdXmlPreparation& plan,
    const EspBcdXmlSnapshot& snapshot);
Status move(const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IWinReRegistrationTargetGuard& guard,
    EspBcdXmlReport& report,std::size_t role,EspBcdXmlPosition from,
    EspBcdXmlPosition to,const WinReMetadataFile& expected) {
  report.replacement_set_verified=false;report.original_set_verified=false;
  auto proof=target(guard,report);
  if(!proof)return proof;
  auto moved=session.move_no_replace(static_cast<EspBcdXmlRole>(role),from,to,expected);
  if(!moved)return moved;
  auto snapshot=observe(session,guard,report);
  if(!snapshot)return Status::failure(snapshot.error());
  const auto states=classify(plan,snapshot.value());
  if(!states)return Status::failure(states.error());
  const auto& row=snapshot.value()[role];
  if(row[static_cast<std::size_t>(from)] ||
      !row[static_cast<std::size_t>(to)] ||
      !same_file(*row[static_cast<std::size_t>(to)],expected,role))
    return Status::failure(invalid());
  return clonecore::success_status();
}
Result<RoleStates> classify(const EspBcdXmlPreparation& plan,
    const EspBcdXmlSnapshot& snapshot) {
  using R=Result<RoleStates>;
  RoleStates states{};
  for(std::size_t i=0;i<states.size();++i){
    const auto prior=role_file(plan,i,false),staged=role_file(plan,i,true);
    const auto& row=snapshot[i];
    if(!prior && !staged && !row[0] && !row[1] && !row[2]){
      states[i]=RoleState::neutral;continue;
    }
    if(same_optional(row[0],prior,i) &&
        same_optional(row[1],staged,i) && !row[2]){
      states[i]=RoleState::initial;continue;
    }
    if(same_optional(row[0],staged,i) && !row[1] &&
        same_optional(row[2],prior,i)){
      states[i]=RoleState::installed;continue;
    }
    if(prior && !row[0] && same_optional(row[1],staged,i) &&
        row[2] && same_file(*row[2],*prior,i)){
      states[i]=RoleState::retired;continue;
    }
    return R::failure(invalid());
  }
  // Publication and reverse rollback both visit prefixes of the same move list.
  // Neutral roles have no moves. Only the first unfinished role can be retired.
  bool unfinished=false;
  for(const auto state:states){
    if(state==RoleState::neutral)continue;
    if(unfinished && state!=RoleState::initial)return R::failure(invalid());
    if(state!=RoleState::installed)unfinished=true;
  }
  return R::success(states);
}
bool verify_state(const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IWinReRegistrationTargetGuard& guard,EspBcdXmlReport& report,bool installed) {
  report.replacement_set_verified=false;report.original_set_verified=false;
  const auto snapshot=observe(session,guard,report);
  if(!snapshot || !state_matches(plan,snapshot.value(),installed,false)){
    report.recovery_failure=snapshot?invalid():snapshot.error();return false;
  }
  if(installed)report.replacement_set_verified=true;
  else report.original_set_verified=true;
  return true;
}
void recover_impl(const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IEspBcdXmlRecordStore& records,IWinReRegistrationTargetGuard& guard,
    EspBcdXmlReport& report) {
  auto record=read_record(plan,records,guard,report);
  if(!record || !record.value()){
    report.recovery_failure=record?invalid():record.error();return;
  }
  if(*record.value()!=EspBcdXmlRecordState::prepared){
    const bool committed=*record.value()==EspBcdXmlRecordState::committed;
    if(!verify_state(plan,session,guard,report,committed))return;
    report.terminal_record_verified=true;
    report.outcome=committed?EspBcdXmlOutcome::committed:EspBcdXmlOutcome::rolled_back;
    return;
  }
  report.prepared_record_verified=true;
  auto snapshot=observe(session,guard,report);
  if(!snapshot){report.recovery_failure=snapshot.error();return;}
  const auto states=classify(plan,snapshot.value());
  if(!states){report.recovery_failure=states.error();return;}
  // Classify every role before restoring any live name in reverse order.
  for(std::size_t remaining=states.value().size();remaining>0U;--remaining){
    const auto i=remaining-1U;
    const auto prior=role_file(plan,i,false),staged=role_file(plan,i,true);
    if(states.value()[i]==RoleState::installed && staged){
      auto moved=move(plan,session,guard,report,i,EspBcdXmlPosition::live,
          EspBcdXmlPosition::staged,*staged);
      if(!moved){report.recovery_failure=moved.error();return;}
    }
    if(states.value()[i]!=RoleState::initial &&
        states.value()[i]!=RoleState::neutral && prior){
      auto moved=move(plan,session,guard,report,i,EspBcdXmlPosition::backup,
          EspBcdXmlPosition::live,*prior);
      if(!moved){report.recovery_failure=moved.error();return;}
    }
  }
  auto durable=flush(session,guard,report);
  if(!durable){report.recovery_failure=durable.error();return;}
  if(!verify_state(plan,session,guard,report,false))return;
  auto proof=target(guard,report);
  if(!proof){report.recovery_failure=proof.error();return;}
  auto sealed=records.set_terminal(plan,EspBcdXmlRecordState::rolled_back);
  if(!sealed)report.recovery_failure=sealed.error();
  record=read_record(plan,records,guard,report);
  if(!record || record.value()!=EspBcdXmlRecordState::rolled_back){
    report.recovery_failure=record?invalid():record.error();return;
  }
  if(!verify_state(plan,session,guard,report,false))return;
  report.terminal_record_verified=true;
  report.outcome=EspBcdXmlOutcome::rolled_back;
}
}  // namespace

EspBcdXmlPublicationGuard::EspBcdXmlPublicationGuard(std::function<Status()> check)
    : check_(std::move(check)) {}

Status EspBcdXmlPublicationGuard::revalidate_target() {
  if (!failure_) {
    try {
      auto proof = check_();
      if (proof) return proof;
      failure_ = proof.error();
    } catch (...) {
      failure_ = clonecore::Error{clonecore::ErrorCode::internal_error, ERROR_UNHANDLED_EXCEPTION,
          L"GPT boot publication ownership",
          L"起動設定の所有を確認できませんでした。 / Boot file ownership could not be verified."};
    }
  }
  return Status::failure(*failure_);
}

Result<EspBcdXmlReport> publish_esp_bcd_xml_set(
    const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IEspBcdXmlRecordStore& records,IWinReRegistrationTargetGuard& owner) {
  EspBcdXmlPublicationGuard guard([&owner] { return owner.revalidate_target(); });
  using R=Result<EspBcdXmlReport>;
  EspBcdXmlReport report;
  if(!validate_esp_bcd_xml_preparation(plan))return R::failure(invalid());
  bool preparation_attempted=false,recovery_started=false;
  try {
    auto before=observe(session,guard,report);
    if(!before)return R::failure(before.error());
    if(!state_matches(plan,before.value(),false))return R::failure(invalid());
    auto absent=read_record(plan,records,guard,report);
    if(!absent || absent.value())return R::failure(absent?invalid():absent.error());
    auto status=flush(session,guard,report);
    if(!status)return R::failure(status.error());
    auto after_flush=observe(session,guard,report);
    if(!after_flush || !state_matches(plan,after_flush.value(),false))
      return R::failure(after_flush?invalid():after_flush.error());
    status=target(guard,report);
    if(!status)return R::failure(status.error());
    preparation_attempted=true;
    status=records.create_prepared(plan);
    if(!status)report.primary_failure=status.error();
    auto prepared=read_record(plan,records,guard,report);
    if(!prepared || prepared.value()!=EspBcdXmlRecordState::prepared) {
      if(!report.primary_failure)report.primary_failure=prepared?invalid():prepared.error();
      return R::success(report);
    }
    report.prepared_record_verified=true;
    // Preparing and reading the journal takes place on a different volume
    // from the XML files. Recheck the entire namespace before the first move.
    auto ready = observe(session,guard,report);
    if (!ready || !state_matches(plan,ready.value(),false)) {
      if (!report.primary_failure) report.primary_failure = ready ? invalid() : ready.error();
      return R::success(report);
    }
    if(!status){
      recovery_started=true;recover_impl(plan,session,records,guard,report);
      return R::success(report);
    }
    const auto abort=[&](const clonecore::Error& error){
      report.primary_failure=error;
      recovery_started=true;recover_impl(plan,session,records,guard,report);
      return R::success(report);
    };
    for(std::size_t i=0;i<before.value().size();++i){
      const auto prior=role_file(plan,i,false),staged=role_file(plan,i,true);
      if(prior){
        status=move(plan,session,guard,report,i,EspBcdXmlPosition::live,
            EspBcdXmlPosition::backup,*prior);
        if(!status)return abort(status.error());
      }
      if(staged){
        status=move(plan,session,guard,report,i,EspBcdXmlPosition::staged,
            EspBcdXmlPosition::live,*staged);
        if(!status)return abort(status.error());
      }
    }
    status=flush(session,guard,report);
    if(!status)return abort(status.error());
    auto installed=observe(session,guard,report);
    if(!installed || !state_matches(plan,installed.value(),true)) {
      return abort(installed?invalid():installed.error());
    }
    report.replacement_set_verified=true;
    status=target(guard,report);
    if(!status)return abort(status.error());
    status=records.set_terminal(plan,EspBcdXmlRecordState::committed);
    if(!status)report.primary_failure=status.error();
    recovery_started=true;recover_impl(plan,session,records,guard,report);
    if(report.outcome==EspBcdXmlOutcome::rolled_back && !report.primary_failure)
      report.primary_failure=invalid();
    return R::success(report);
  }catch(...){
    if(!preparation_attempted)return R::failure(invalid());
    report.primary_failure=invalid();
    report.replacement_set_verified=false;report.original_set_verified=false;
    report.terminal_record_verified=false;
    report.outcome=EspBcdXmlOutcome::recovery_incomplete;
    if(!recovery_started){
      try{recover_impl(plan,session,records,guard,report);}
      catch(...){report.recovery_failure=invalid();}
    }else report.recovery_failure=invalid();
    return R::success(report);
  }
}

Result<EspBcdXmlReport> recover_esp_bcd_xml_set(
    const EspBcdXmlPreparation& plan,IEspBcdXmlSession& session,
    IEspBcdXmlRecordStore& records,IWinReRegistrationTargetGuard& owner) {
  EspBcdXmlPublicationGuard guard([&owner] { return owner.revalidate_target(); });
  if(!validate_esp_bcd_xml_preparation(plan))
    return Result<EspBcdXmlReport>::failure(invalid());
  EspBcdXmlReport report;
  try{recover_impl(plan,session,records,guard,report);}
  catch(...){report.recovery_failure=invalid();report.outcome=EspBcdXmlOutcome::recovery_incomplete;
    report.replacement_set_verified=false;report.original_set_verified=false;
    report.terminal_record_verified=false;}
  return Result<EspBcdXmlReport>::success(report);
}

}  // namespace ytec::bootrepair
