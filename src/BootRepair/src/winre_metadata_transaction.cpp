#include "ytec/bootrepair/winre_metadata_transaction.h"

#include <Windows.h>
#include <algorithm>
#include <vector>

namespace ytec::bootrepair {
namespace {
using clonecore::Result;
using clonecore::Status;

clonecore::Error failure() {
  return {.code=clonecore::ErrorCode::verification_failed,
          .native_code=ERROR_REVISION_MISMATCH,
          .operation=L"WinRE metadata pair transaction",
          .message=L"確認済みの設定組または永続記録を証明できません。"
                   L" / The reviewed metadata pair or durable record could not be verified."};
}

bool same_file(const WinReMetadataFile& a, const WinReMetadataFile& b,
               bool exact = false) {
  return a.identity.volume_serial_number==b.identity.volume_serial_number &&
      a.identity.file_id==b.identity.file_id && a.identity.length==b.identity.length &&
      a.identity.last_write_time==b.identity.last_write_time && a.sha256==b.sha256 &&
      (!exact || a.identity.change_time==b.identity.change_time);
}
bool same_optional(const std::optional<WinReMetadataFile>& a,
                   const std::optional<WinReMetadataFile>& b, bool exact=false) {
  return a.has_value()==b.has_value() && (!a || same_file(*a,*b,exact));
}
bool same_plan(const WinReMetadataPlan& a, const WinReMetadataPlan& b) {
  if (a.transaction_id!=b.transaction_id) return false;
  for (std::size_t i=0;i<2U;++i) {
    if (!same_optional(a.files[i].prior,b.files[i].prior,true) ||
        !same_file(a.files[i].replacement,b.files[i].replacement,true)) return false;
  }
  return true;
}
bool valid_plan(const WinReMetadataPlan& p) {
  const auto nonzero=[](const auto& value) {
    return std::any_of(value.begin(),value.end(),[](auto b){return b!=std::byte{};});
  };
  if (!nonzero(p.transaction_id)) return false;
  std::vector<const WinReMetadataFile*> files;
  for (std::size_t i=0;i<2U;++i) {
    const auto& pair=p.files[i];
    const auto valid=[&](const WinReMetadataFile& f) {
      return f.identity.volume_serial_number!=0U && nonzero(f.identity.file_id) &&
          nonzero(f.sha256) && f.identity.length!=0U &&
          f.identity.length<=(i==0U?16ULL*1024ULL*1024ULL:256ULL*1024ULL);
    };
    if (!valid(pair.replacement) ||
        (pair.prior && (!valid(*pair.prior) ||
         pair.prior->identity.volume_serial_number!=pair.replacement.identity.volume_serial_number))) return false;
    files.push_back(&pair.replacement);
    if (pair.prior) files.push_back(&*pair.prior);
  }
  for (std::size_t i=0;i<files.size();++i) for (std::size_t j=0;j<i;++j) {
    if (files[i]->identity.volume_serial_number==files[j]->identity.volume_serial_number &&
        files[i]->identity.file_id==files[j]->identity.file_id) return false;
  }
  return true;
}

Status revalidate(IWinReRegistrationTargetGuard& guard, WinReMetadataReport& report) {
  auto status=guard.revalidate_target();
  if (status) ++report.target_revalidations;
  else {
    report.replacement_pair_verified=false;
    report.original_pair_verified=false;
    report.terminal_record_verified=false;
  }
  return status;
}
Result<WinReMetadataSnapshot> observe(IWinReMetadataSession& session,
    IWinReRegistrationTargetGuard& guard, WinReMetadataReport& report) {
  const auto target=revalidate(guard,report);
  if (!target) return Result<WinReMetadataSnapshot>::failure(target.error());
  return session.observe();
}
Result<std::optional<WinReMetadataRecordState>> read_record(
    const WinReMetadataPlan& plan, IWinReMetadataRecordStore& records,
    IWinReRegistrationTargetGuard& guard, WinReMetadataReport& report) {
  using R=Result<std::optional<WinReMetadataRecordState>>;
  const auto target=revalidate(guard,report);
  if (!target) return R::failure(target.error());
  auto record=records.read();
  if (!record) return R::failure(record.error());
  if (!record.value()) return R::success(std::nullopt);
  const auto state=record.value()->state;
  if (!record.value()->durability_verified || !same_plan(plan,record.value()->plan) ||
      (state!=WinReMetadataRecordState::prepared && state!=WinReMetadataRecordState::committed &&
       state!=WinReMetadataRecordState::rolled_back)) return R::failure(failure());
  return R::success(state);
}

enum class PairState { initial, prior_retired, installed };
Result<std::array<PairState,2>> classify(const WinReMetadataPlan& plan,
                                       const WinReMetadataSnapshot& snapshot) {
  std::array<PairState,2> states{};
  for (std::size_t i=0;i<2U;++i) {
    const auto& row=snapshot[i]; const auto& pair=plan.files[i];
    if (same_optional(row[0],pair.prior) && row[1] &&
        same_file(*row[1],pair.replacement) && !row[2]) states[i]=PairState::initial;
    else if (pair.prior && !row[0] && row[1] && row[2] &&
             same_file(*row[1],pair.replacement) && same_file(*row[2],*pair.prior)) states[i]=PairState::prior_retired;
    else if (row[0] && same_file(*row[0],pair.replacement) && !row[1] &&
             same_optional(row[2],pair.prior)) states[i]=PairState::installed;
    else return Result<std::array<PairState,2>>::failure(failure());
  }
  return Result<std::array<PairState,2>>::success(states);
}
Status flush(IWinReMetadataSession& session, IWinReRegistrationTargetGuard& guard,
             WinReMetadataReport& report) {
  const auto target=revalidate(guard,report);
  return target?session.flush_owned():target;
}
Status move(IWinReMetadataSession& session, IWinReRegistrationTargetGuard& guard,
    WinReMetadataReport& report, std::size_t role, WinReMetadataPosition from,
    WinReMetadataPosition to, const WinReMetadataFile& expected) {
  report.replacement_pair_verified=false;
  report.original_pair_verified=false;
  const auto target=revalidate(guard,report);
  return target?session.move_no_replace(static_cast<WinReMetadataRole>(role),from,to,expected):target;
}

bool verify_pair(const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReRegistrationTargetGuard& guard, WinReMetadataReport& report, PairState wanted) {
  report.replacement_pair_verified=false;
  report.original_pair_verified=false;
  const auto snapshot=observe(session,guard,report);
  const auto states=snapshot?classify(plan,snapshot.value()):
      Result<std::array<PairState,2>>::failure(snapshot.error());
  if (!states || states.value()[0]!=wanted || states.value()[1]!=wanted) {
    report.recovery_failure=states?failure():states.error(); return false;
  }
  if (wanted==PairState::installed) report.replacement_pair_verified=true;
  else report.original_pair_verified=true;
  return true;
}

void recover(const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard,
    WinReMetadataReport& report) {
  const auto record=read_record(plan,records,guard,report);
  if (!record || !record.value()) {
    report.recovery_failure=record?failure():record.error(); return;
  }
  if (*record.value()!=WinReMetadataRecordState::prepared) {
    const bool committed=*record.value()==WinReMetadataRecordState::committed;
    if (!verify_pair(plan,session,guard,report,committed?PairState::installed:PairState::initial)) return;
    report.terminal_record_verified=true;
    report.outcome=committed?WinReMetadataOutcome::committed:WinReMetadataOutcome::rolled_back;
    return;
  }
  report.prepared_record_verified=true;
  const auto snapshot=observe(session,guard,report);
  const auto states=snapshot?classify(plan,snapshot.value()):
      Result<std::array<PairState,2>>::failure(snapshot.error());
  if (!states) { report.recovery_failure=states.error(); return; }
  // Classify both roles before touching either one. Never guess around a
  // missing/foreign file, even when the other role appears easy to restore.
  for (std::size_t remaining=2U;remaining>0U;--remaining) {
    const auto i=remaining-1U;
    if (states.value()[i]==PairState::installed) {
      const auto restored_stage=move(session,guard,report,i,WinReMetadataPosition::live,
                                    WinReMetadataPosition::staged,plan.files[i].replacement);
      if (!restored_stage) { report.recovery_failure=restored_stage.error(); return; }
    }
    if (states.value()[i]!=PairState::initial && plan.files[i].prior) {
      const auto restored_live=move(session,guard,report,i,WinReMetadataPosition::backup,
                                   WinReMetadataPosition::live,*plan.files[i].prior);
      if (!restored_live) { report.recovery_failure=restored_live.error(); return; }
    }
  }
  auto durable=flush(session,guard,report);
  if (!durable) { report.recovery_failure=durable.error(); return; }
  if (!verify_pair(plan,session,guard,report,PairState::initial)) return;
  const auto target=revalidate(guard,report);
  if (!target) { report.recovery_failure=target.error(); return; }
  const auto sealed=records.set_terminal(plan,WinReMetadataRecordState::rolled_back);
  if (!sealed) report.recovery_failure=sealed.error();
  const auto terminal=read_record(plan,records,guard,report);
  if (!terminal || !terminal.value() || *terminal.value()!=WinReMetadataRecordState::rolled_back) {
    report.recovery_failure=terminal?failure():terminal.error(); return;
  }
  if (!verify_pair(plan,session,guard,report,PairState::initial)) return;
  report.terminal_record_verified=true;
  report.outcome=WinReMetadataOutcome::rolled_back;
}
}  // namespace

clonecore::Status validate_winre_metadata_plan(const WinReMetadataPlan& plan) {
  return valid_plan(plan)?clonecore::success_status():clonecore::Status::failure(failure());
}

static Result<WinReMetadataReport> publish_impl(
    const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard,
    WinReMetadataReport& report, bool& preparation_attempted, bool& recovery_started) {
  using R=Result<WinReMetadataReport>;
  if (!valid_plan(plan)) return R::failure(failure());
  const auto initial=observe(session,guard,report);
  if (!initial) return R::failure(initial.error());
  for (std::size_t i=0;i<2U;++i) {
    if (!same_optional(initial.value()[i][0],plan.files[i].prior,true) ||
        !initial.value()[i][1] ||
        !same_file(*initial.value()[i][1],plan.files[i].replacement,true) || initial.value()[i][2]) {
      return R::failure(failure());
    }
  }
  const auto absent=read_record(plan,records,guard,report);
  if (!absent || absent.value()) return R::failure(absent?failure():absent.error());
  auto status=flush(session,guard,report);
  if (!status) return R::failure(status.error());
  status=revalidate(guard,report);
  if (!status) return R::failure(status.error());
  preparation_attempted=true;
  status=records.create_prepared(plan);
  if (!status) report.primary_failure=status.error();
  const auto prepared=read_record(plan,records,guard,report);
  if (!prepared || !prepared.value() || *prepared.value()!=WinReMetadataRecordState::prepared) {
    if (!report.primary_failure) report.primary_failure=prepared?failure():prepared.error();
    return R::success(std::move(report));
  }
  report.prepared_record_verified=true;
  if (!status) {
    recovery_started=true;
    recover(plan,session,records,guard,report);
    return R::success(std::move(report));
  }
  const auto abort=[&](const clonecore::Error& error) {
    report.primary_failure=error;
    recovery_started=true;
    recover(plan,session,records,guard,report);
    return R::success(std::move(report));
  };
  for (std::size_t i=0;i<2U;++i) {
    if (plan.files[i].prior) {
      status=move(session,guard,report,i,WinReMetadataPosition::live,
                  WinReMetadataPosition::backup,*plan.files[i].prior);
      if (!status) return abort(status.error());
    }
    status=move(session,guard,report,i,WinReMetadataPosition::staged,
                WinReMetadataPosition::live,plan.files[i].replacement);
    if (!status) return abort(status.error());
  }
  status=flush(session,guard,report);
  if (!status) return abort(status.error());
  if (!verify_pair(plan,session,guard,report,PairState::installed)) {
    const auto error=*report.recovery_failure;
    report.recovery_failure.reset(); return abort(error);
  }
  status=revalidate(guard,report);
  if (!status) return abort(status.error());
  status=records.set_terminal(plan,WinReMetadataRecordState::committed);
  if (!status) report.primary_failure=status.error();
  // A failed terminal write may nevertheless have been durable. Recovery
  // reads it before deciding whether reversing the pair is still permitted.
  recovery_started=true;
  recover(plan,session,records,guard,report);
  if (report.outcome==WinReMetadataOutcome::rolled_back && !report.primary_failure) {
    report.primary_failure=failure();
  }
  return R::success(std::move(report));
}

Result<WinReMetadataReport> publish_winre_metadata_pair(
    const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard) {
  WinReMetadataReport report;
  bool preparation_attempted=false, recovery_started=false;
  try {
    return publish_impl(plan,session,records,guard,report,preparation_attempted,recovery_started);
  } catch (...) {
    if (!preparation_attempted) return Result<WinReMetadataReport>::failure(failure());
    report.primary_failure=failure();
    report.replacement_pair_verified=false;
    report.original_pair_verified=false;
    report.terminal_record_verified=false;
    report.outcome=WinReMetadataOutcome::recovery_incomplete;
    if (!recovery_started) {
      try { recover(plan,session,records,guard,report); }
      catch (...) { report.recovery_failure=failure(); }
    } else report.recovery_failure=failure();
    return Result<WinReMetadataReport>::success(std::move(report));
  }
}

Result<WinReMetadataReport> recover_winre_metadata_pair(
    const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard) {
  WinReMetadataReport report;
  try {
    if (!valid_plan(plan)) return Result<WinReMetadataReport>::failure(failure());
    recover(plan,session,records,guard,report);
  } catch (...) {
    report.recovery_failure=failure();
    report.replacement_pair_verified=false;
    report.original_pair_verified=false;
    report.terminal_record_verified=false;
    report.outcome=WinReMetadataOutcome::recovery_incomplete;
  }
  return Result<WinReMetadataReport>::success(std::move(report));
}

}  // namespace ytec::bootrepair
