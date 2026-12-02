#include "ytec/bootrepair/winre_metadata_transaction.h"

#include <Windows.h>
#include <iostream>
#include <functional>
#include <stdexcept>

namespace {
using namespace ytec::bootrepair;
using ytec::clonecore::Result;
using ytec::clonecore::Status;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
ytec::clonecore::Error injected() {
  return {.code=ytec::clonecore::ErrorCode::io_failed, .native_code=ERROR_WRITE_FAULT,
          .operation=L"Synthetic metadata failure", .message=L"Injected"};
}
WinReMetadataFile file(unsigned id) {
  WinReMetadataFile f;
  f.identity.volume_serial_number = 10U;
  f.identity.file_id[0] = static_cast<std::byte>(id);
  f.identity.length = 100U;
  f.identity.last_write_time = 11U;
  f.identity.change_time = 12U;
  f.sha256[0] = static_cast<std::byte>(id);
  return f;
}
WinReMetadataPlan plan() {
  return {.transaction_id={std::byte{1U}},
          .files={WinReMetadataReplacement{file(1U),file(2U)},
                  WinReMetadataReplacement{file(3U),file(4U)}}};
}
class Guard final : public IWinReRegistrationTargetGuard {
 public:
  Status revalidate_target() override {
    ++calls;
    return reject && reject()?Status::failure(injected()):ytec::clonecore::success_status();
  }
  unsigned calls{};
  std::function<bool()> reject;
};
class Session final : public IWinReMetadataSession {
 public:
  explicit Session(const WinReMetadataPlan& p) {
    for (std::size_t i=0;i<2U;++i) {
      state[i][0]=p.files[i].prior; state[i][1]=p.files[i].replacement;
    }
    persisted=state;
  }
  Result<WinReMetadataSnapshot> observe() override {
    return Result<WinReMetadataSnapshot>::success(state);
  }
  Status move_no_replace(WinReMetadataRole role, WinReMetadataPosition from,
                         WinReMetadataPosition to, const WinReMetadataFile& expected) override {
    auto& row=state[static_cast<std::size_t>(role)];
    auto& source=row[static_cast<std::size_t>(from)];
    auto& destination=row[static_cast<std::size_t>(to)];
    ++moves;
    if (moves==fail_before_move) return Status::failure(injected());
    if (!source || destination || source->identity.file_id!=expected.identity.file_id ||
        source->sha256!=expected.sha256) return Status::failure(injected());
    destination=source; source.reset();
    ++destination->identity.change_time;  // Rename legitimately changes ChangeTime.
    if (moves==throw_after_move) throw std::runtime_error("After-effect platform exception");
    if (moves==fail_after_move) return Status::failure(injected());
    return ytec::clonecore::success_status();
  }
  Status flush_owned() override {
    if (++flushes==fail_flush) return Status::failure(injected());
    persisted=state;
    return ytec::clonecore::success_status();
  }
  WinReMetadataSnapshot state;
  WinReMetadataSnapshot persisted;
  unsigned moves{};
  unsigned fail_after_move{};
  unsigned fail_before_move{},throw_after_move{},flushes{},fail_flush{};
};
class Records final : public IWinReMetadataRecordStore {
 public:
  Status create_prepared(const WinReMetadataPlan& p) override {
    if (record) return Status::failure(injected());
    record=WinReMetadataRecord{p,WinReMetadataRecordState::prepared,true};
    if (prepare_visible_only) {
      record->durability_verified=false;
      return Status::failure(injected());
    }
    durable_record=record;
    return ytec::clonecore::success_status();
  }
  Result<std::optional<WinReMetadataRecord>> read() override {
    if (unreadable) return Result<std::optional<WinReMetadataRecord>>::failure(injected());
    return Result<std::optional<WinReMetadataRecord>>::success(record);
  }
  Status set_terminal(const WinReMetadataPlan& p, WinReMetadataRecordState s) override {
    if (s==WinReMetadataRecordState::committed && fail_commit_before) return Status::failure(injected());
    record=WinReMetadataRecord{p,s,true};
    if (s==WinReMetadataRecordState::committed && commit_visible_only) {
      record->durability_verified=false;
      return Status::failure(injected());
    }
    durable_record=record;
    if (s==WinReMetadataRecordState::committed) {
      if (unreadable_after_commit) unreadable=true;
      if (fail_commit_after) return Status::failure(injected());
    }
    return ytec::clonecore::success_status();
  }
  std::optional<WinReMetadataRecord> record;
  std::optional<WinReMetadataRecord> durable_record;
  bool prepare_visible_only{},commit_visible_only{};
  bool fail_commit_before{},fail_commit_after{},unreadable_after_commit{},unreadable{};
};

bool same_object(const std::optional<WinReMetadataFile>& a,
                 const std::optional<WinReMetadataFile>& b) {
  return a.has_value()==b.has_value() && (!a ||
      (a->identity.file_id==b->identity.file_id && a->sha256==b->sha256));
}
bool originals_restored(const WinReMetadataSnapshot& snapshot,const WinReMetadataPlan& p) {
  for (std::size_t i=0;i<2U;++i) {
    if (!same_object(snapshot[i][0],p.files[i].prior) ||
        !same_object(snapshot[i][1],p.files[i].replacement) || snapshot[i][2]) return false;
  }
  return true;
}
bool replacements_installed(const WinReMetadataSnapshot& snapshot,const WinReMetadataPlan& p) {
  for (std::size_t i=0;i<2U;++i) {
    if (!same_object(snapshot[i][0],p.files[i].replacement) || snapshot[i][1] ||
        !same_object(snapshot[i][2],p.files[i].prior)) return false;
  }
  return true;
}
void committed_pair_has_new_live_and_retained_old_backups() {
  const auto p=plan(); Session s(p); Records r; Guard g;
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::committed,
        "Complete pair publication must be durably committed");
  check(s.state[0][0]->identity.file_id==file(2U).identity.file_id &&
        s.state[1][0]->identity.file_id==file(4U).identity.file_id &&
        s.state[0][2]->identity.file_id==file(1U).identity.file_id &&
        s.state[1][2]->identity.file_id==file(3U).identity.file_id &&
        !s.state[0][1] && !s.state[1][1] && r.record &&
        r.record->state==WinReMetadataRecordState::committed,
        "The live pair, preserved backups and durable record must agree");
  check(replacements_installed(s.persisted,p),"Committed state must be flushed, not only visible in memory");
}
void failed_move_after_effect_restores_both_original_objects() {
  const auto p=plan(); Session s(p); Records r; Guard g;
  s.fail_after_move=3U;
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::rolled_back,
        "A move failure after its effect must be observed and rolled back");
  check(s.state[0][0]->identity.file_id==file(1U).identity.file_id &&
        s.state[1][0]->identity.file_id==file(3U).identity.file_id &&
        s.state[0][1]->identity.file_id==file(2U).identity.file_id &&
        s.state[1][1]->identity.file_id==file(4U).identity.file_id &&
        !s.state[0][2] && !s.state[1][2] && r.record &&
        r.record->state==WinReMetadataRecordState::rolled_back,
        "Rollback must restore exact old objects and preserve new stages");
  check(originals_restored(s.persisted,p),"A rollback receipt requires flushed original states");
}

void every_publication_move_failure_restores_flushed_originals() {
  for (unsigned effect=0U;effect<2U;++effect) for (unsigned point=1U;point<=4U;++point) {
    const auto p=plan(); Session s(p); Records r; Guard g;
    if (effect) s.fail_after_move=point; else s.fail_before_move=point;
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
          originals_restored(s.state,p) && originals_restored(s.persisted,p) &&
          r.record && r.record->state==WinReMetadataRecordState::rolled_back,
          "Every move failure, including after-effect failure, must restore durable old objects");
  }
}
void prepared_recovery_reopens_every_recognized_two_role_state() {
  for (unsigned a=0U;a<3U;++a) for (unsigned b=0U;b<3U;++b) {
    const auto p=plan(); Session interrupted(p);
    for (std::size_t i=0;i<2U;++i) {
      const unsigned phase=i==0U?a:b;
      if (phase>=1U) { interrupted.state[i][2]=interrupted.state[i][0]; interrupted.state[i][0].reset(); }
      if (phase==2U) { interrupted.state[i][0]=interrupted.state[i][1]; interrupted.state[i][1].reset(); }
      for (auto& f:interrupted.state[i]) if(f) f->identity.change_time+=phase;
    }
    // Fresh service objects model a reopened durable record, not retained
    // process-local progress flags. Native power-loss persistence is separate.
    Session reopened(p); reopened.state=interrupted.state; Records r; Guard g;
    r.record=WinReMetadataRecord{p,WinReMetadataRecordState::prepared,true};
    const auto result=recover_winre_metadata_pair(p,reopened,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
          originals_restored(reopened.state,p) && originals_restored(reopened.persisted,p),
          "Reopened recognized states must recover without remembered move counters");
  }
}
void foreign_or_missing_objects_block_all_recovery_moves() {
  const auto p=plan();
  for (unsigned mutation=0U;mutation<3U;++mutation) {
    Session s(p); Records r; Guard g;
    for (std::size_t i=0;i<2U;++i) {
      s.state[i][2]=s.state[i][0];s.state[i][0]=s.state[i][1];s.state[i][1].reset();
    }
    if (mutation==0U) s.state[1][0]=file(99U);
    if (mutation==1U) s.state[1][1]=file(99U);
    if (mutation==2U) s.state[1][2].reset();
    const auto untouched=s.state;
    r.record=WinReMetadataRecord{p,WinReMetadataRecordState::prepared,true};
    const auto result=recover_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
          s.moves==0U && same_object(s.state[0][0],untouched[0][0]) &&
          same_object(s.state[1][0],untouched[1][0]) &&
          r.record->state==WinReMetadataRecordState::prepared,
          "Unrecognized XML state must prevent even otherwise possible BCD rollback");
  }
}
void absent_prior_restores_absence_and_retains_replacement_stages() {
  for (unsigned mask=1U;mask<4U;++mask) {
    auto p=plan(); if(mask&1U)p.files[0].prior.reset();if(mask&2U)p.files[1].prior.reset();
    Session s(p); Records r; Guard g;
    s.fail_after_move=4U-((mask&1U)?1U:0U)-((mask&2U)?1U:0U);
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
          originals_restored(s.state,p) && originals_restored(s.persisted,p),
          "A missing prior must be restored as absence while retaining all owned replacements");
  }
}
void ambiguous_commit_result_uses_record_readback() {
  const auto p=plan();
  {
    Session s(p);Records r;Guard g;r.fail_commit_before=true;
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
          originals_restored(s.persisted,p),"An uncommitted terminal failure must roll back");
  }
  {
    Session s(p);Records r;Guard g;r.fail_commit_after=true;
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::committed &&
          replacements_installed(s.persisted,p),"A verified durable commit must never be reversed after a status error");
  }
  {
    Session s(p);Records r;Guard g;r.unreadable_after_commit=true;
    const auto uncertain=publish_winre_metadata_pair(p,s,r,g);
    check(uncertain && uncertain.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
          replacements_installed(s.state,p),"Unknown record state must preserve the published pair");
    const auto moves=s.moves;r.unreadable=false;
    const auto result=recover_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::committed && s.moves==moves,
          "Reopening a committed record must verify rather than undo it");
  }
}
void failed_post_publication_flush_restores_old_durable_pair() {
  const auto p=plan();Session s(p);Records r;Guard g;s.fail_flush=2U;
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
        originals_restored(s.persisted,p),"Failed publication flush must not become a commit receipt");
}
void visible_record_without_durable_proof_cannot_authorize_mutation_or_success() {
  const auto p=plan();
  {
    Session s(p);Records r;Guard g;r.prepare_visible_only=true;
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
          !result.value().prepared_record_verified && s.moves==0U && !r.durable_record &&
          originals_restored(s.state,p),
          "A visible but unflushed prepare record must never authorize a live-file move");
  }
  {
    Session s(p);Records r;Guard g;r.commit_visible_only=true;
    const auto result=publish_winre_metadata_pair(p,s,r,g);
    check(result && result.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
          !result.value().terminal_record_verified && replacements_installed(s.persisted,p) &&
          s.moves==4U && r.record->state==WinReMetadataRecordState::committed &&
          r.durable_record->state==WinReMetadataRecordState::prepared,
          "Cached commit visibility must neither prove durable success nor authorize reversal");
    // A later independently successful record flush establishes the exact
    // visible commit. Reopening must verify it without reversing the pair.
    r.record->durability_verified=true;r.durable_record=r.record;
    const auto reopened=recover_winre_metadata_pair(p,s,r,g);
    check(reopened && reopened.value().outcome==WinReMetadataOutcome::committed &&
          reopened.value().terminal_record_verified && s.moves==4U,
          "A later durability proof must allow verification without reverse moves");
  }
}
void interrupted_recovery_can_resume_from_observed_objects() {
  const auto p=plan();Session s(p);Records r;Guard g;
  s.fail_after_move=4U;s.fail_before_move=6U;
  const auto partial=publish_winre_metadata_pair(p,s,r,g);
  check(partial && partial.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
        r.record->state==WinReMetadataRecordState::prepared,"A failed rollback must retain its preparation record");
  Session reopened(p);reopened.state=s.state;Records record_reopened;record_reopened.record=r.record;Guard fresh_guard;
  const auto result=recover_winre_metadata_pair(p,reopened,record_reopened,fresh_guard);
  check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
        originals_restored(reopened.persisted,p),"A later recovery must finish a partially applied reverse move");
}
void foreign_record_plan_and_initial_identity_drift_refuse_mutation() {
  const auto p=plan();
  for(unsigned mutation=0U;mutation<3U;++mutation) {
    Session s(p);Records r;Guard g;
    if(mutation==0U){++s.state[0][1]->identity.change_time;}
    else {auto foreign=p;if(mutation==1U)foreign.transaction_id[0]=std::byte{9U};
      else foreign.files[1].replacement.sha256[0]=std::byte{9U};
      r.record=WinReMetadataRecord{foreign,WinReMetadataRecordState::prepared,true};}
    const auto result=mutation==0U?publish_winre_metadata_pair(p,s,r,g):recover_winre_metadata_pair(p,s,r,g);
    check((!result || result.value().outcome==WinReMetadataOutcome::recovery_incomplete) && s.moves==0U,
          "Changed reviewed metadata or a foreign record must not grant mutation authority");
  }
}
void loss_of_target_identity_stops_recovery_without_further_moves() {
  const auto p=plan();Session s(p);Records r;Guard g;g.reject=[&]{return s.state[0][0] && s.state[0][0]->identity.file_id==p.files[0].replacement.identity.file_id;};
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
        s.moves==2U && r.record->state==WinReMetadataRecordState::prepared,
        "Loss of target identity after BCD installation must stop before touching XML or rolling back another device");
}
void uncertain_reverse_move_must_clear_stale_pair_proof() {
  const auto p=plan();Session s(p);Records r;Guard g;
  r.fail_commit_before=true;s.fail_before_move=5U;
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::recovery_incomplete &&
        !result.value().replacement_pair_verified && !result.value().original_pair_verified,
        "A failed reverse move must not retain proof from before its ambiguous effect");
}
void platform_exception_after_move_is_contained_and_recovered() {
  const auto p=plan();Session s(p);Records r;Guard g;s.throw_after_move=3U;
  const auto result=publish_winre_metadata_pair(p,s,r,g);
  check(result && result.value().outcome==WinReMetadataOutcome::rolled_back &&
        originals_restored(s.persisted,p),"An after-effect platform exception must not escape the prepared recovery boundary");
}
}  // namespace

int main() {
  unsigned failures{};
  for (const auto& test : {
      std::pair{"committed_pair_has_new_live_and_retained_old_backups", committed_pair_has_new_live_and_retained_old_backups},
      std::pair{"failed_move_after_effect_restores_both_original_objects", failed_move_after_effect_restores_both_original_objects},
      std::pair{"every_publication_move_failure_restores_flushed_originals", every_publication_move_failure_restores_flushed_originals},
      std::pair{"prepared_recovery_reopens_every_recognized_two_role_state", prepared_recovery_reopens_every_recognized_two_role_state},
      std::pair{"foreign_or_missing_objects_block_all_recovery_moves", foreign_or_missing_objects_block_all_recovery_moves},
      std::pair{"absent_prior_restores_absence_and_retains_replacement_stages", absent_prior_restores_absence_and_retains_replacement_stages},
      std::pair{"ambiguous_commit_result_uses_record_readback", ambiguous_commit_result_uses_record_readback},
      std::pair{"failed_post_publication_flush_restores_old_durable_pair", failed_post_publication_flush_restores_old_durable_pair},
      std::pair{"visible_record_without_durable_proof_cannot_authorize_mutation_or_success", visible_record_without_durable_proof_cannot_authorize_mutation_or_success},
      std::pair{"interrupted_recovery_can_resume_from_observed_objects", interrupted_recovery_can_resume_from_observed_objects},
      std::pair{"foreign_record_plan_and_initial_identity_drift_refuse_mutation", foreign_record_plan_and_initial_identity_drift_refuse_mutation},
      std::pair{"loss_of_target_identity_stops_recovery_without_further_moves", loss_of_target_identity_stops_recovery_without_further_moves},
      std::pair{"uncertain_reverse_move_must_clear_stale_pair_proof", uncertain_reverse_move_must_clear_stale_pair_proof},
      std::pair{"platform_exception_after_move_is_contained_and_recovered", platform_exception_after_move_is_contained_and_recovered}}) {
    try { test.second(); std::cout<<"PASS "<<test.first<<'\n'; }
    catch (const std::exception& e) { ++failures; std::cerr<<"FAIL "<<test.first<<": "<<e.what()<<'\n'; }
  }
  return failures==0U?0:1;
}
