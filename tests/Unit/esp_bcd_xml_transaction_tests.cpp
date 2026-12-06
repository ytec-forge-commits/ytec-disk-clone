#include "ytec/bootrepair/esp_bcd_xml_transaction.h"

#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;

void check(bool condition,const char* message) {
  if(!condition)throw std::runtime_error(message);
}
bootrepair::WinReMetadataFile file(unsigned id,std::uint64_t length,
    std::uint64_t volume=71U) {
  bootrepair::WinReMetadataFile value;
  value.identity.volume_serial_number=volume;
  value.identity.file_id[0]=std::byte{static_cast<std::uint8_t>(id)};
  value.identity.length=length;
  value.identity.last_write_time=100U;
  value.identity.change_time=100U;
  value.sha256[0]=std::byte{static_cast<std::uint8_t>(id)};
  return value;
}
bootrepair::EspBcdXmlPreparation preparation() {
  bootrepair::EspBcdXmlPreparation p;
  p.transaction_id[0]=std::byte{17};
  p.target.stable_identity_sha256[0]=std::byte{19};
  p.target.disk_size_bytes=16ULL*1024ULL*1024ULL*1024ULL;
  p.target.disk_guid[0]=std::byte{11};
  for(unsigned i=0;i<3U;++i)p.target.partitions[i].partition_guid[0]=
      std::byte{static_cast<std::uint8_t>(i+1U)};
  p.target.partitions[0].offset_bytes=1024ULL*1024ULL;
  p.target.partitions[0].length_bytes=260ULL*1024ULL*1024ULL;
  p.target.partitions[1].offset_bytes=512ULL*1024ULL*1024ULL;
  p.target.partitions[1].length_bytes=8ULL*1024ULL*1024ULL*1024ULL;
  p.target.partitions[2].offset_bytes=9ULL*1024ULL*1024ULL*1024ULL;
  p.target.partitions[2].length_bytes=1024ULL*1024ULL*1024ULL;
  p.prior_bcd[0]=file(1,8192);
  p.prior_bcd[1]=file(2,0);
  p.prior_bcd[2]=file(3,4096);
  p.staged_bcd[0]=file(5,8192);
  p.staged_bcd[3]=file(8,4096);
  p.prior_xml=file(9,2048,72);
  p.staged_xml=file(10,2048,72);
  return p;
}
struct Session final:bootrepair::IEspBcdXmlSession {
  bootrepair::EspBcdXmlSnapshot items{};
  unsigned fail_after_move_once{};
  unsigned corrupt_xml_after_move_once{};
  bool corrupt_xml_on_first_flush{};
  unsigned move_count{};
  std::function<void()> on_observe;
  explicit Session(const bootrepair::EspBcdXmlPreparation& p) {
    for(std::size_t i=0;i<4U;++i){items[i][0]=p.prior_bcd[i];items[i][1]=p.staged_bcd[i];}
    items[4][0]=p.prior_xml;items[4][1]=p.staged_xml;
    if(p.recovery_xml){
      check(items.size()==6U,"Observe Recovery XML as its own transaction role");
      items.at(5)[0]=p.recovery_xml->prior;
      items.at(5)[1]=p.recovery_xml->staged;
    }
  }
  clonecore::Result<bootrepair::EspBcdXmlSnapshot> observe() override {
    if (on_observe) on_observe();
    return clonecore::Result<bootrepair::EspBcdXmlSnapshot>::success(items);
  }
  clonecore::Status move_no_replace(bootrepair::EspBcdXmlRole role,
      bootrepair::EspBcdXmlPosition from,bootrepair::EspBcdXmlPosition to,
      const bootrepair::WinReMetadataFile& expected) override {
    auto& row=items[static_cast<std::size_t>(role)];
    auto& old=row[static_cast<std::size_t>(from)];
    auto& next=row[static_cast<std::size_t>(to)];
    if(!old || next || old->identity.file_id!=expected.identity.file_id)
      return clonecore::Status::failure({.code=clonecore::ErrorCode::verification_failed});
    next=std::move(old);old.reset();
    ++move_count;
    if(move_count==corrupt_xml_after_move_once) {
      corrupt_xml_after_move_once=0U;
      items[4][0]->sha256[0]=std::byte{0xee};
    }
    if(move_count==fail_after_move_once) {
      fail_after_move_once=0U;
      return clonecore::Status::failure({.code=clonecore::ErrorCode::io_failed});
    }
    return clonecore::success_status();
  }
  clonecore::Status flush_owned() override {
    if(corrupt_xml_on_first_flush){
      corrupt_xml_on_first_flush=false;
      items[4][0]->sha256[0]=std::byte{0xed};
    }
    return clonecore::success_status();
  }
};
struct Records final:bootrepair::IEspBcdXmlRecordStore {
  std::optional<bootrepair::EspBcdXmlRecord> current;
  std::function<void()> on_prepare;
  clonecore::Status create_prepared(const bootrepair::EspBcdXmlPreparation& p) override {
    if(current)return clonecore::Status::failure({.code=clonecore::ErrorCode::invalid_data});
    current=bootrepair::EspBcdXmlRecord{p,bootrepair::EspBcdXmlRecordState::prepared,true};
    if (on_prepare) on_prepare();
    return clonecore::success_status();
  }
  clonecore::Result<std::optional<bootrepair::EspBcdXmlRecord>> read() override {
    return clonecore::Result<std::optional<bootrepair::EspBcdXmlRecord>>::success(current);
  }
  clonecore::Status set_terminal(const bootrepair::EspBcdXmlPreparation&,
      bootrepair::EspBcdXmlRecordState state) override {
    if(!current)return clonecore::Status::failure({.code=clonecore::ErrorCode::invalid_data});
    current->state=state;return clonecore::success_status();
  }
};
struct Guard final:bootrepair::IWinReRegistrationTargetGuard {
  std::function<bool()> lose_owner;
  clonecore::Status revalidate_target() override {
    if (lose_owner && lose_owner())
      return clonecore::Status::failure({.code=clonecore::ErrorCode::identity_mismatch});
    return clonecore::success_status();
  }
};
void commits_optional_log_changes_as_one_set() {
  auto p=preparation();Session session(p);Records records;Guard guard;
  auto result=bootrepair::publish_esp_bcd_xml_set(p,session,records,guard);
  check(result.has_value(),"A valid prepared set should return a report");
  check(result.value().outcome==bootrepair::EspBcdXmlOutcome::committed &&
      result.value().terminal_record_verified &&
      result.value().replacement_set_verified,
      "The whole BCD/LOG/XML set needs a durable committed result");
  check(session.items[1][0]==std::nullopt && session.items[1][2].has_value() &&
      session.items[3][0].has_value() && session.items[3][2]==std::nullopt &&
      session.items[4][0].has_value() && session.items[4][2].has_value(),
      "Absent and present LOG roles must publish with XML while backups remain");
}
void ambiguous_move_failure_rolls_back_all_five_roles() {
  for(unsigned failed_move=1U;failed_move<=7U;++failed_move){
    auto p=preparation();Session session(p);Records records;Guard guard;
    const auto initial=session.items;
    session.fail_after_move_once=failed_move;
    auto result=bootrepair::publish_esp_bcd_xml_set(p,session,records,guard);
    check(result.has_value() && result.value().outcome==bootrepair::EspBcdXmlOutcome::rolled_back &&
        result.value().original_set_verified && result.value().terminal_record_verified &&
        result.value().primary_failure.has_value(),
        "Every ambiguous publication move must restore the whole old set");
    for(std::size_t i=0;i<session.items.size();++i)
      for(std::size_t j=0;j<session.items[i].size();++j)
        check(session.items[i][j].has_value()==initial[i][j].has_value() &&
            (!initial[i][j] ||
             session.items[i][j]->identity.file_id==initial[i][j]->identity.file_id),
            "Every live, staged and backup name must return to its initial object");
    check(records.current && records.current->state==bootrepair::EspBcdXmlRecordState::rolled_back,
        "Rollback must have a durable terminal record");
  }
}
void invalid_record_state_never_proves_rollback() {
  auto p=preparation();Session session(p);Records records;Guard guard;
  records.current=bootrepair::EspBcdXmlRecord{
      p,static_cast<bootrepair::EspBcdXmlRecordState>(99U),true};
  auto result=bootrepair::recover_esp_bcd_xml_set(p,session,records,guard);
  check(result.has_value() &&
      result.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
      !result.value().terminal_record_verified &&
      result.value().recovery_failure.has_value(),
      "Unknown record state must not be read as durable rollback");
}
void foreign_xml_after_first_move_stops_next_move() {
  auto p=preparation();Session session(p);Records records;Guard guard;
  session.corrupt_xml_after_move_once=1U;
  auto result=bootrepair::publish_esp_bcd_xml_set(p,session,records,guard);
  check(result.has_value() &&
      result.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
      session.move_count==1U && !result.value().terminal_record_verified,
      "Foreign XML seen after first BCD move must stop before the next mutation");
}
void drift_during_preparation_flush_never_creates_record() {
  auto p=preparation();Session session(p);Records records;Guard guard;
  session.corrupt_xml_on_first_flush=true;
  auto result=bootrepair::publish_esp_bcd_xml_set(p,session,records,guard);
  check(!result.has_value() && !records.current && session.move_count==0U,
      "A drift during preflight flush must refuse before durable preparation and moves");
}
void prepared_record_preserves_duplicate_fat_names() {
  auto plan=preparation();
  Session session(plan);Records records;Guard guard;
  session.items[0][2]=session.items[0][0];
  records.current=bootrepair::EspBcdXmlRecord{
      plan,bootrepair::EspBcdXmlRecordState::prepared,true};
  auto result=bootrepair::recover_esp_bcd_xml_set(plan,session,records,guard);
  check(result && result.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
      !result.value().terminal_record_verified && session.move_count==0U && records.current &&
      records.current->state==bootrepair::EspBcdXmlRecordState::prepared,
      "The original BCD under both live and backup names must never authorize rollback");
}
void prepared_record_refuses_out_of_order_states() {
  auto plan=preparation();
  plan.recovery_xml=bootrepair::EspRecoveryXmlReplacement{file(11,1024,73),file(12,1536,73)};
  // Two partially renamed rows, or one installed XML after untouched rows,
  // cannot be produced by the ordered publication or its reverse rollback.
  for(const bool both_retired:{false,true}){
    Session session(plan);
    auto& windows=session.items[4];
    auto& recovery=session.items[5];
    recovery[2]=recovery[0];
    recovery[0].reset();
    if(both_retired){
      for(std::size_t i=0;i<4U;++i){
        auto& row=session.items[i];
        row[2]=row[0];row[0]=row[1];row[1].reset();
      }
      windows[2]=windows[0];
      windows[0].reset();
    }else{
      recovery[0]=recovery[1];
      recovery[1].reset();
    }
    Records records;
    records.current=bootrepair::EspBcdXmlRecord{plan,bootrepair::EspBcdXmlRecordState::prepared,true};
    Guard guard;
    const auto report=bootrepair::recover_esp_bcd_xml_set(plan,session,records,guard);
    check(report && report.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
        report.value().recovery_failure && !report.value().terminal_record_verified &&
        records.current->state==bootrepair::EspBcdXmlRecordState::prepared && session.move_count==0U,
        "An out-of-order prepared state must refuse before the first recovery move");
  }
}

void prepared_record_restarts_at_every_move_boundary(bool dual_xml,bool neutral_log=false) {
  using Role=bootrepair::EspBcdXmlRole;
  using Position=bootrepair::EspBcdXmlPosition;
  struct Move final {Role role;Position from;Position to;bootrepair::WinReMetadataFile file;};
  auto p=preparation();
  std::vector<Move> moves{
      {Role::bcd,Position::live,Position::backup,*p.prior_bcd[0]},
      {Role::bcd,Position::staged,Position::live,*p.staged_bcd[0]},
      {Role::log,Position::live,Position::backup,*p.prior_bcd[1]},
      {Role::log1,Position::live,Position::backup,*p.prior_bcd[2]},
      {Role::log2,Position::staged,Position::live,*p.staged_bcd[3]},
      {Role::xml,Position::live,Position::backup,p.prior_xml},
      {Role::xml,Position::staged,Position::live,p.staged_xml}};
  if(neutral_log){
    p.prior_bcd[1].reset();
    std::erase_if(moves,[](const Move& move){return move.role==Role::log;});
  }
  if(dual_xml){
    p.recovery_xml=bootrepair::EspRecoveryXmlReplacement{file(11,1024,73),file(12,1536,73)};
    const auto recovery_role=Role::recovery_xml;
    moves.push_back({recovery_role,Position::live,Position::backup,p.recovery_xml->prior});
    moves.push_back({recovery_role,Position::staged,Position::live,p.recovery_xml->staged});
    Session session(p);Records records;Guard guard;
    const auto published=bootrepair::publish_esp_bcd_xml_set(p,session,records,guard);
    check(published && published.value().outcome==bootrepair::EspBcdXmlOutcome::committed &&
        session.items.at(5)[0] && session.items.at(5)[0]->sha256==p.recovery_xml->staged.sha256 &&
        session.items.at(5)[2] && session.items.at(5)[2]->sha256==p.recovery_xml->prior.sha256,
        "Durable commit must include both independently prepared XML files");
    Session foreign(p);Records empty;
    foreign.items.at(5)[1]->sha256[0]^=std::byte{1};
    check(!bootrepair::publish_esp_bcd_xml_set(p,foreign,empty,guard) &&
        !empty.current && foreign.move_count==0U,"Foreign Recovery XML refuses before any move");
    session.items.at(5)[0]->identity.file_id[0]^=std::byte{1};
    const auto replacement=bootrepair::recover_esp_bcd_xml_set(p,session,records,guard);
    check(replacement && replacement.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
        !replacement.value().terminal_record_verified,
        "A different NTFS file ID with identical contents must not prove a committed record");
  }
  for(std::size_t prefix=0;prefix<=moves.size();++prefix){
    Session session(p);Records records;Guard guard;
    const auto initial=session.items;
    records.current=bootrepair::EspBcdXmlRecord{
        p,bootrepair::EspBcdXmlRecordState::prepared,true};
    for(std::size_t i=0;i<prefix;++i)
      check(session.move_no_replace(moves[i].role,moves[i].from,moves[i].to,
          moves[i].file).has_value(),"Synthetic interrupted move must be valid");
    // Inject an ambiguous failure at every reverse rename and retry from
    // the surviving namespace. Count actual moves to catch duplicate writes.
    for(std::size_t distance=1;distance<=prefix;++distance){
      auto retry=session;
      auto pending=records;
      retry.fail_after_move_once=static_cast<unsigned>(prefix+distance);
      auto interrupted=bootrepair::recover_esp_bcd_xml_set(p,retry,pending,guard);
      check(interrupted && interrupted.value().outcome==bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
          pending.current->state==bootrepair::EspBcdXmlRecordState::prepared,
          "An interrupted rollback must leave its prepared record");
      auto finished=bootrepair::recover_esp_bcd_xml_set(p,retry,pending,guard);
      check(finished && finished.value().outcome==bootrepair::EspBcdXmlOutcome::rolled_back &&
          finished.value().original_set_verified && retry.move_count==2U*prefix,
          "Retry must perform only the remaining reverse renames");
    }
    auto result=bootrepair::recover_esp_bcd_xml_set(p,session,records,guard);
    check(result.has_value() &&
        result.value().outcome==bootrepair::EspBcdXmlOutcome::rolled_back &&
        result.value().terminal_record_verified && result.value().original_set_verified,
        "Every prepared record prefix must recover to the old set");
    for(std::size_t i=0;i<session.items.size();++i)
      for(std::size_t j=0;j<session.items[i].size();++j)
        check(session.items[i][j].has_value()==initial[i][j].has_value() &&
            (!initial[i][j] ||
             session.items[i][j]->identity.file_id==initial[i][j]->identity.file_id),
            "Prepared recovery must restore every original object");
  }
}
void ownership_loss_at_publication_boundaries() {
  using State = bootrepair::EspBcdXmlRecordState;
  using Outcome = bootrepair::EspBcdXmlOutcome;
  auto plan = preparation();
  plan.recovery_xml = bootrepair::EspRecoveryXmlReplacement{file(11,1024,73), file(12,1536,73)};
  for (unsigned stop : {0U, 1U, 5U, 8U}) {
    Session session(plan);
    Records records;
    Guard guard;
    bool lost = false;
    guard.lose_owner = [&] {
      if (!lost && records.current && session.move_count == stop) {
        lost = true;
        return true;
      }
      return false;
    };
    const auto result = bootrepair::publish_esp_bcd_xml_set(plan, session, records, guard);
    check(lost && result && result.value().outcome == Outcome::recovery_incomplete &&
          !result.value().terminal_record_verified && records.current->state == State::prepared &&
          session.move_count == stop,
          "Losing the owner even once must preserve the exact move boundary and prepared journal");
  }
  Session terminal(plan);
  Records records;
  Guard guard;
  bool lost = false;
  terminal.on_observe = [&] { lost = records.current && records.current->state == State::committed; };
  guard.lose_owner = [&] { return lost; };
  const auto finished = bootrepair::publish_esp_bcd_xml_set(plan, terminal, records, guard);
  check(lost && finished && records.current->state == State::committed &&
        finished.value().outcome == Outcome::recovery_incomplete &&
        !finished.value().terminal_record_verified && !finished.value().replacement_set_verified,
        "Loss during the last file readback preserves COMMITTED without certifying completion");
}
void changed_recovery_xml_after_prepared_prevents_first_rename() {
  auto plan = preparation();
  plan.recovery_xml = bootrepair::EspRecoveryXmlReplacement{file(11,1024,73), file(12,1536,73)};
  Session session(plan);
  Records records;
  Guard guard;
  records.on_prepare = [&] { session.items[5][0]->sha256[0] ^= std::byte{1}; };
  const auto result = bootrepair::publish_esp_bcd_xml_set(plan, session, records, guard);
  check(result && result.value().prepared_record_verified &&
        result.value().outcome == bootrepair::EspBcdXmlOutcome::recovery_incomplete &&
        records.current->state == bootrepair::EspBcdXmlRecordState::prepared && session.move_count == 0,
        "Recheck every original after PREPARED and before the first live rename");
}
} // namespace
int main(){
  try{ownership_loss_at_publication_boundaries();changed_recovery_xml_after_prepared_prevents_first_rename();
    commits_optional_log_changes_as_one_set();ambiguous_move_failure_rolls_back_all_five_roles();
    invalid_record_state_never_proves_rollback();foreign_xml_after_first_move_stops_next_move();
    drift_during_preparation_flush_never_creates_record();
    prepared_record_preserves_duplicate_fat_names();
    prepared_record_refuses_out_of_order_states();
    prepared_record_restarts_at_every_move_boundary(false);
    prepared_record_restarts_at_every_move_boundary(true);
    prepared_record_restarts_at_every_move_boundary(true,true);
    std::cout<<"ESP BCD XML transaction: PASS\n";return 0;}
  catch(const std::exception& e){std::cerr<<"ESP BCD XML transaction: FAIL: "<<e.what()<<'\n';return 1;}
}
