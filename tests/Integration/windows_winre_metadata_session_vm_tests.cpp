#include "ytec/bootrepair/winre_metadata_windows.h"
#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/bootrepair/system_volume_mount.h"
#include "ytec/diskmodel/physical_disk.h"
#include "ytec/imageformat/sha256.h"
#include "ytec/clonecore/unique_handle.h"

#include <Windows.h>
#include <winioctl.h>
#include <Aclapi.h>
#include <Sddl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec::bootrepair;
using ytec::clonecore::Status;
using ytec::clonecore::UniqueHandle;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
class ScratchGuard final : public IWinReRegistrationTargetGuard {
 public:
  ytec::clonecore::StableDiskIdentity expected;
  bool reject{};
  Status revalidate_target() override {
    if(reject)return Status::failure({.code=ytec::clonecore::ErrorCode::identity_mismatch,
      .native_code=1167U,.operation=L"Synthetic target drift",.message=L"Injected"});
    auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();
    auto found=ytec::diskmodel::reidentify_read_only_physical_disk(expected,*inventory);
    if(!found)return Status::failure(found.error());
    const auto& d=found.value().observed;
    check(!d.is_system_disk && d.offline==false && d.read_only==false &&
          d.removable==false && d.size_bytes==8ULL*1024ULL*1024ULL*1024ULL,
          "The exact non-system fixed 8GiB scratch target must remain online and writable");
    return ytec::clonecore::success_status();
  }
};
std::string read_bytes(const std::filesystem::path& p){
  std::ifstream f(p,std::ios::binary);check(f.good(),"Independent native file read");
  return {(std::istreambuf_iterator<char>(f)),std::istreambuf_iterator<char>()};
}
void write_new(const std::filesystem::path& path,const std::string& bytes){
  UniqueHandle f(CreateFileW(path.c_str(),GENERIC_WRITE,0U,nullptr,CREATE_NEW,0U,nullptr));
  check(static_cast<bool>(f),"Fresh synthetic file creation only");DWORD n{};
  check(WriteFile(f.get(),bytes.data(),static_cast<DWORD>(bytes.size()),&n,nullptr) &&
        n==bytes.size() && FlushFileBuffers(f.get()),"Sealed synthetic test bytes");
}
WinReMetadataFile reviewed(const std::filesystem::path& p){
  auto api=make_windows_bcd_store_file_system();auto identity=api->observe_regular_file_identity(p.wstring());
  check(identity && identity.value(),"Review synthetic file identity");const auto bytes=read_bytes(p);
  auto hash=ytec::imageformat::sha256(std::as_bytes(std::span(bytes)));
  check(static_cast<bool>(hash),"Independent synthetic content digest");return {*identity.value(),hash.value()};
}
std::array<std::wstring,3> names(unsigned id,unsigned role){
  static constexpr wchar_t hex[]=L"0123456789abcdef";
  std::wstring tx(32U,L'0');tx[0]=hex[id>>4U];tx[1]=hex[id&15U];
  const std::wstring live=role==0U?L"BCD":L"ReAgent.xml";
  const auto base=L".ytec-winre-"+tx+L"-"+live;
  return {live,base+L".new",base+L".old"};
}
struct Fixture {
  WinReMetadataPlan plan;
  std::array<WinReMetadataDirectoryBinding,2> bindings;
  std::array<std::array<std::filesystem::path,3>,2> paths;
  Fixture(const std::filesystem::path& root,unsigned id,
          const WinReMetadataDirectoryBinding& volume,bool absent=false){
    plan.transaction_id[0]=static_cast<std::byte>(id);
    for(unsigned i=0;i<2U;++i){
      const auto directory=root/(L"case-"+std::to_wstring(id))/(i==0U?L"bcd":L"xml");
      check(std::filesystem::create_directories(directory),"Fresh fixture case directories");
      bindings[i]=volume;bindings[i].relative_directory=directory.wstring().substr(3U);
      auto ns=names(id,i);for(unsigned j=0;j<3U;++j)paths[i][j]=directory/ns[j];
      if(!absent){write_new(paths[i][0],i==0U?"old BCD bytes":"old XML bytes");plan.files[i].prior=reviewed(paths[i][0]);}
      write_new(paths[i][1],i==0U?"new BCD bytes":"new XML bytes");
      plan.files[i].replacement=reviewed(paths[i][1]);
    }
  }
};
void move_pair(IWinReMetadataSession& session,const WinReMetadataPlan& p){
  for(unsigned i=0;i<2U;++i){
    if(p.files[i].prior)check(static_cast<bool>(session.move_no_replace(static_cast<WinReMetadataRole>(i),
      WinReMetadataPosition::live,WinReMetadataPosition::backup,*p.files[i].prior)),"Native prior retirement");
    check(static_cast<bool>(session.move_no_replace(static_cast<WinReMetadataRole>(i),
      WinReMetadataPosition::staged,WinReMetadataPosition::live,p.files[i].replacement)),"Native staged publication");
  }
  check(static_cast<bool>(session.flush_owned()),"Native owned file and target-only filesystem flush");
}
class PreparedRecord final : public IWinReMetadataRecordStore {
 public:
  WinReMetadataRecord record;
  Status create_prepared(const WinReMetadataPlan&) override {throw std::runtime_error("Not a journal creation trial");}
  ytec::clonecore::Result<std::optional<WinReMetadataRecord>> read() override {
    return ytec::clonecore::Result<std::optional<WinReMetadataRecord>>::success(record);
  }
  Status set_terminal(const WinReMetadataPlan&,WinReMetadataRecordState state) override {
    record.state=state;return ytec::clonecore::success_status();
  }
};
void native_session_publication_and_reopen_rollback(const std::filesystem::path& root,
    const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,1U,volume);auto opened=open_windows_winre_metadata_session(f.plan,guard.expected,f.bindings,guard);
  if(!opened)std::wcerr<<opened.error().operation<<L" code="<<opened.error().native_code<<L'\n';
  check(static_cast<bool>(opened),"Native session must acquire the exact reviewed scratch files");
  UniqueHandle competing(CreateFileW(f.paths[0][0].c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
    nullptr,OPEN_EXISTING,0U,nullptr));check(!competing,"Held live file must reject competing writes");
  check(!DeleteFileW(f.paths[0][0].c_str()),"Held live file must reject competing deletion");
  const auto parent=f.paths[0][0].parent_path();
  check(!MoveFileW(parent.c_str(),(parent.wstring()+L"-foreign").c_str()),"Held ancestor must reject rename");
  move_pair(*opened.value(),f.plan);
  const auto snapshot=opened.value()->observe();check(snapshot && snapshot.value()[0][0] &&
    snapshot.value()[0][0]->sha256==f.plan.files[0].replacement.sha256 &&
    snapshot.value()[1][0]->identity.file_id==f.plan.files[1].replacement.identity.file_id,
    "Native observations must follow the exact held objects across renames");
  opened.value().reset();
  check(read_bytes(f.paths[0][0])=="new BCD bytes" && read_bytes(f.paths[1][0])=="new XML bytes" &&
        read_bytes(f.paths[0][2])=="old BCD bytes" && read_bytes(f.paths[1][2])=="old XML bytes",
        "Independent reopen must see complete new live and old backup bytes");
  auto reopened=open_windows_winre_metadata_session(f.plan,guard.expected,f.bindings,guard);
  check(static_cast<bool>(reopened),"Native session must reopen an installed pair by trusted plan");
  PreparedRecord record;record.record={f.plan,WinReMetadataRecordState::prepared,true};
  const auto recovered=recover_winre_metadata_pair(f.plan,*reopened.value(),record,guard);
  check(recovered && recovered.value().outcome==WinReMetadataOutcome::rolled_back,
        "Real file session must support the observed core reverse sequence");
  reopened.value().reset();check(read_bytes(f.paths[0][0])=="old BCD bytes" &&
    read_bytes(f.paths[1][0])=="old XML bytes" && read_bytes(f.paths[0][1])=="new BCD bytes" &&
    !std::filesystem::exists(f.paths[1][2]),"Independent native rollback bytes and retained stages");
  std::cout<<"PASS native publication locks flush reopen rollback (synthetic record, not durable journal)\n";
}
void native_binding_must_match_the_reviewed_stable_target(const std::filesystem::path& root,
    const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,2U,volume);auto wrong=guard.expected;wrong.disk_number+=100U;
  auto opened=open_windows_winre_metadata_session(f.plan,wrong,f.bindings,guard);
  check(!opened,"Directory extents must bind to the explicit reviewed stable target, even with a valid different guard");
  check(read_bytes(f.paths[0][0])=="old BCD bytes" && read_bytes(f.paths[1][1])=="new XML bytes",
        "Stable target disagreement must preserve every reviewed file");
  std::cout<<"PASS native stable target binding disagreement rejected\n";
}
void native_invalid_bindings_and_changed_reviewed_bytes_refuse_acquisition(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,3U,volume);
  for(unsigned mutation=0U;mutation<9U;++mutation){
    auto bindings=f.bindings;auto p=f.plan;auto target=guard.expected;
    if(mutation==0U)bindings[0].relative_directory+=L"\\..\\bcd";
    if(mutation==1U)bindings[0].relative_directory+=L":stream";
    if(mutation==2U)bindings[0].relative_directory+=L"\\";
    if(mutation==3U)bindings[0].location.starting_offset+=512U;
    if(mutation==4U)++bindings[0].volume_serial_number;
    if(mutation==5U)bindings[0].volume_name=L"R:\\";
    if(mutation==6U)p.files[0].replacement.sha256[0]^=std::byte{1U};
    if(mutation==7U)p.transaction_id={};
    if(mutation==8U)target.is_system_disk=true;
    auto opened=open_windows_winre_metadata_session(p,target,bindings,guard);
    check(!opened,"Unreviewed volume/extent/serial/path/hash/operation/system-target must fail closed");
  }
  check(read_bytes(f.paths[0][0])=="old BCD bytes" && read_bytes(f.paths[1][1])=="new XML bytes" &&
    !std::filesystem::exists(f.paths[0][2]),"Rejected native acquisition must leave complete original objects");
  std::cout<<"PASS native malformed binding hash drift and system-target gates\n";
}
void native_hardlinks_and_reparse_ancestors_are_not_adopted(const std::filesystem::path& root,
    const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture hard(root,4U,volume);const auto link=root/L"stage-extra-hardlink";
  check(CreateHardLinkW(link.c_str(),hard.paths[0][1].c_str(),nullptr)!=FALSE,"Synthetic NTFS hardlink fixture");
  check(!open_windows_winre_metadata_session(hard.plan,guard.expected,hard.bindings,guard),
        "A matching file ID and digest must not authorize a multiply-linked object");
  Fixture reparse(root,5U,volume);const auto alias=root/L"parent-alias";
  check(CreateSymbolicLinkW(alias.c_str(),reparse.paths[0][0].parent_path().c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY)!=FALSE,
        "Synthetic administrator directory symlink fixture");
  auto bindings=reparse.bindings;bindings[0].relative_directory=alias.wstring().substr(3U);
  check(!open_windows_winre_metadata_session(reparse.plan,guard.expected,bindings,guard),
        "A matching final target must not authorize a reparse ancestor");
  check(read_bytes(reparse.paths[0][0])=="old BCD bytes" && !std::filesystem::exists(reparse.paths[0][2]),
        "Reparse rejection must preserve its real target");
  std::cout<<"PASS native hardlink and reparse ancestor refusal\n";
}
void native_guard_loss_and_foreign_namespace_stop_before_moves(const std::filesystem::path& root,
    const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture drift(root,6U,volume);auto held=open_windows_winre_metadata_session(drift.plan,guard.expected,drift.bindings,guard);
  check(static_cast<bool>(held),"Acquire guard-loss fixture");
  check(!held.value()->move_no_replace(static_cast<WinReMetadataRole>(255U),WinReMetadataPosition::live,
      WinReMetadataPosition::backup,*drift.plan.files[0].prior),"Invalid role must never index held state");
  guard.reject=true;
  check(!held.value()->move_no_replace(WinReMetadataRole::bcd,WinReMetadataPosition::live,
      WinReMetadataPosition::backup,*drift.plan.files[0].prior) && !held.value()->flush_owned(),
      "Target loss must block both rename and filesystem flush");
  guard.reject=false;held.value().reset();
  check(read_bytes(drift.paths[0][0])=="old BCD bytes" && !std::filesystem::exists(drift.paths[0][2]),
        "Target-loss refusal must preserve the original namespace");
  Fixture foreign(root,7U,volume);held=open_windows_winre_metadata_session(foreign.plan,guard.expected,foreign.bindings,guard);
  check(static_cast<bool>(held),"Acquire foreign-namespace fixture");write_new(foreign.paths[1][2],"foreign backup bytes");
  check(!held.value()->observe() && !held.value()->move_no_replace(WinReMetadataRole::bcd,
      WinReMetadataPosition::live,WinReMetadataPosition::backup,*foreign.plan.files[0].prior),
      "An unexpected XML object must stop a BCD move too");
  held.value().reset();check(read_bytes(foreign.paths[1][2])=="foreign backup bytes" &&
    read_bytes(foreign.paths[0][0])=="old BCD bytes" && !std::filesystem::exists(foreign.paths[0][2]),
    "All foreign and original bytes must remain untouched");
  std::cout<<"PASS native guard loss and foreign namespace preservation\n";
}
void native_absent_priors_recover_to_absence_without_deletion(const std::filesystem::path& root,
    const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,8U,volume,true);auto held=open_windows_winre_metadata_session(f.plan,guard.expected,f.bindings,guard);
  check(static_cast<bool>(held),"Acquire initially absent prior pair");move_pair(*held.value(),f.plan);
  PreparedRecord record;record.record={f.plan,WinReMetadataRecordState::prepared,true};
  const auto recovered=recover_winre_metadata_pair(f.plan,*held.value(),record,guard);
  check(recovered && recovered.value().outcome==WinReMetadataOutcome::rolled_back,
        "Native prepared recovery must restore absent priors");
  held.value().reset();check(!std::filesystem::exists(f.paths[0][0]) && !std::filesystem::exists(f.paths[1][0]) &&
    read_bytes(f.paths[0][1])=="new BCD bytes" && read_bytes(f.paths[1][1])=="new XML bytes",
    "Absence rollback must retain new stages and never delete their data");
  std::cout<<"PASS native absent prior recovery retains staged bytes\n";
}
void native_stable_identity_and_volume_number_cannot_name_different_disks(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,9U,volume);
  auto volumes=enumerate_windows_boot_volumes_read_only();check(static_cast<bool>(volumes),"Read-only negative fixture volume enumeration");
  bool exercised=false;
  for(const auto& candidate:volumes.value()){
    // Existing 3GiB synthetic image-input disk. No directories or files are
    // created there. Its non-existent random test parent ensures that even
    // the broken implementation can only open/query the volume/root.
    if(candidate.location.disk_number==guard.expected.disk_number ||
        candidate.location.extent_length>3ULL*1024ULL*1024ULL*1024ULL ||
        candidate.location.extent_length<2ULL*1024ULL*1024ULL*1024ULL ||
        candidate.location.file_system!=L"NTFS")continue;
    auto bindings=f.bindings;
    const auto missing=candidate.volume_name+bindings[0].relative_directory;
    const auto attributes=GetFileAttributesW(missing.c_str());const auto absent_error=GetLastError();
    check(attributes==INVALID_FILE_ATTRIBUTES && (absent_error==ERROR_FILE_NOT_FOUND || absent_error==ERROR_PATH_NOT_FOUND),
          "Negative disk-binding trial must not name an existing foreign parent");
    UniqueHandle root_handle(CreateFileW(candidate.volume_name.c_str(),FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));FILE_ID_INFO id{};
    check(root_handle && GetFileInformationByHandleEx(root_handle.get(),FileIdInfo,&id,sizeof(id)),"Read-only foreign volume serial");
    for(auto& binding:bindings){binding.volume_name=candidate.volume_name;
      binding.location=candidate.location;binding.volume_serial_number=id.VolumeSerialNumber;}
    auto inconsistent=guard.expected;inconsistent.disk_number=candidate.location.disk_number;
    auto opened=open_windows_winre_metadata_session(f.plan,inconsistent,bindings,guard);
    check(!opened && opened.error().code==ytec::clonecore::ErrorCode::identity_mismatch,
          "Stable identity A plus volume/disk number B must fail at identity binding before file lookup");
    exercised=true;break;
  }
  check(exercised,"Known synthetic foreign-volume binding fixture must be exercised, not skipped");
  check(read_bytes(f.paths[0][0])=="old BCD bytes" && !std::filesystem::exists(f.paths[0][2]),
        "Cross-disk binding rejection must preserve reviewed scratch files");
  std::cout<<"PASS native stable identity and disk-number cross-binding refused before lookup\n";
}
void native_created_journal_publishes_a_durable_pair_without_reversing_commit(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,10U,volume);
  auto opened=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
  check(static_cast<bool>(opened),"Native journal context must acquire reviewed pair");
  auto& context=*opened.value();auto& records=context.record_store();
  auto absent=records.read();check(absent && !absent.value(),"Fresh owned journal must initially be absent");
  const auto report=publish_winre_metadata_pair(f.plan,context,records,guard);
  if(!report)std::wcerr<<report.error().operation<<L" code="<<report.error().native_code<<L'\n';
  check(report && report.value().outcome==WinReMetadataOutcome::committed &&
        report.value().prepared_record_verified && report.value().terminal_record_verified,
        "Real journal and held session must complete core publication with durable record readback");
  const auto state=records.read();check(state && state.value() && state.value()->durability_verified &&
        state.value()->state==WinReMetadataRecordState::committed,"Owned read must prove exact committed journal durability");
  const auto prefix=f.paths[0][1].wstring();const auto journal=prefix.substr(0,prefix.size()-4U)+L".journal";
  UniqueHandle competing(CreateFileW(journal.c_str(),GENERIC_WRITE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
  check(!competing && !DeleteFileW(journal.c_str()),"Owned journal must exclude competing writes and deletion");
  check(!records.set_terminal(f.plan,WinReMetadataRecordState::rolled_back),"A proven committed journal must never become rolled back");
  const auto recovered=recover_winre_metadata_pair(f.plan,context,records,guard);
  check(recovered && recovered.value().outcome==WinReMetadataOutcome::committed,
        "Same-context recovery must verify a commit instead of reversing it");
  opened.value().reset();
  const auto bytes=read_bytes(journal);
  check(bytes.size()==768U && static_cast<unsigned char>(bytes[32])==0U &&
        static_cast<unsigned char>(bytes[384U+32U])==1U &&
        read_bytes(f.paths[0][0])=="new BCD bytes" && read_bytes(f.paths[1][0])=="new XML bytes" &&
        read_bytes(f.paths[0][2])=="old BCD bytes" && read_bytes(f.paths[1][2])=="old XML bytes",
        "Independent reopen must see prepared+committed bytes and complete retained live/backup files");
  auto parsed=parse_winre_metadata_journal(std::as_bytes(std::span(bytes)));
  check(parsed && !parsed.value().durability_verified,"Persisted bytes alone must not restore runtime durability authority");
  auto unowned=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
  check(unowned && !unowned.value()->record_store().read(),"A new context must not adopt even the exact old owned journal");
  std::cout<<"PASS native created journal publication durable readback and immutable commit\n";
}
std::filesystem::path journal_path(const Fixture& f){
  const auto stage=f.paths[0][1].wstring();return stage.substr(0U,stage.size()-4U)+L".journal";
}
class MoveFault final : public IWinReMetadataSession {
 public:
  IWinReMetadataSession& inner;unsigned fail_at;bool after;unsigned calls{};
  MoveFault(IWinReMetadataSession& session,unsigned point,bool applied):inner(session),fail_at(point),after(applied){}
  ytec::clonecore::Result<WinReMetadataSnapshot> observe() override{return inner.observe();}
  Status flush_owned() override{return inner.flush_owned();}
  Status move_no_replace(WinReMetadataRole role,WinReMetadataPosition from,
      WinReMetadataPosition to,const WinReMetadataFile& expected) override {
    const bool fail=++calls==fail_at;
    if(!fail || after){auto moved=inner.move_no_replace(role,from,to,expected);if(!moved)return moved;}
    if(fail)return Status::failure({.code=ytec::clonecore::ErrorCode::io_failed,.native_code=ERROR_WRITE_FAULT,
      .operation=L"Synthetic move boundary fault",.message=L"Injected before/after native effect"});
    return ytec::clonecore::success_status();
  }
};
void native_journal_rolls_back_each_before_and_after_move_failure(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  unsigned id=11U;
  for(unsigned move=1U;move<=4U;++move)for(bool after:{false,true}){
    Fixture f(root,id++,volume);auto opened=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
    check(static_cast<bool>(opened),"Acquire native move-fault pair");
    MoveFault fault(*opened.value(),move,after);auto& records=opened.value()->record_store();
    const auto report=publish_winre_metadata_pair(f.plan,fault,records,guard);
    check(report && report.value().outcome==WinReMetadataOutcome::rolled_back &&
          report.value().original_pair_verified && report.value().terminal_record_verified && report.value().primary_failure,
          "Each native before/after publication fault must durably roll back both roles");
    const auto state=records.read();check(state && state.value() && state.value()->durability_verified &&
      state.value()->state==WinReMetadataRecordState::rolled_back,"Rollback terminal must have native persistence proof");
    opened.value().reset();const auto bytes=read_bytes(journal_path(f));
    check(bytes.size()==768U && static_cast<unsigned char>(bytes[384U+32U])==2U &&
      read_bytes(f.paths[0][0])=="old BCD bytes" && read_bytes(f.paths[1][0])=="old XML bytes" &&
      read_bytes(f.paths[0][1])=="new BCD bytes" && read_bytes(f.paths[1][1])=="new XML bytes" &&
      !std::filesystem::exists(f.paths[0][2]) && !std::filesystem::exists(f.paths[1][2]),
      "Independent reopen must see rolled-back journal, original live files and complete retained stages");
  }
  std::cout<<"PASS native journal rollback across all four moves before and after effects\n";
}
void native_prepared_journal_survives_guard_loss_and_restores_absence(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,20U,volume,true);auto opened=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
  check(static_cast<bool>(opened),"Acquire native absent-prior journal pair");auto& records=opened.value()->record_store();
  auto wrong=f.plan;wrong.transaction_id[1]=std::byte{1U};
  check(!records.create_prepared(wrong) && !std::filesystem::exists(journal_path(f)),
        "A different plan must fail before journal creation");
  guard.reject=true;const auto denied=records.create_prepared(f.plan);guard.reject=false;
  check(!denied && !std::filesystem::exists(journal_path(f)),"Guard loss must prevent even initial journal creation");
  check(static_cast<bool>(records.create_prepared(f.plan)),"Create exact owned prepared journal");
  check(opened.value()->move_no_replace(WinReMetadataRole::bcd,WinReMetadataPosition::staged,
    WinReMetadataPosition::live,f.plan.files[0].replacement).has_value(),"Publish one absent-prior role natively");
  const auto before=read_bytes(journal_path(f));
  guard.reject=true;const auto unreadable=records.read();const auto terminal=records.set_terminal(f.plan,WinReMetadataRecordState::committed);
  guard.reject=false;
  check(!unreadable && !terminal && read_bytes(journal_path(f))==before,
        "Lost target authority must prevent proof and terminal mutation, preserving prepared bytes");
  const auto recovered=recover_winre_metadata_pair(f.plan,*opened.value(),records,guard);
  check(recovered && recovered.value().outcome==WinReMetadataOutcome::rolled_back && recovered.value().terminal_record_verified,
        "Same-context prepared journal must recover after target reproof");
  opened.value().reset();const auto bytes=read_bytes(journal_path(f));
  check(bytes.size()==768U && static_cast<unsigned char>(bytes[384U+32U])==2U &&
    !std::filesystem::exists(f.paths[0][0]) && !std::filesystem::exists(f.paths[1][0]) &&
    read_bytes(f.paths[0][1])=="new BCD bytes" && read_bytes(f.paths[1][1])=="new XML bytes",
    "Absent priors must be restored without deleting new stages");
  std::cout<<"PASS native journal target-loss refusal and absence rollback after reproof\n";
}
void native_existing_journals_are_preserved_without_adoption(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  for(unsigned kind=0U;kind<3U;++kind){
    Fixture f(root,21U+kind,volume);auto opened=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
    check(static_cast<bool>(opened),"Acquire unowned-journal fixture");
    auto encoded=serialize_winre_metadata_record({f.plan,WinReMetadataRecordState::prepared,false});
    check(static_cast<bool>(encoded),"Canonical unowned prepared fixture");
    std::string bytes(reinterpret_cast<const char*>(encoded.value().data()),encoded.value().size());
    if(kind==1U)bytes.push_back('x'); // A torn terminal append is not a prepare.
    if(kind==2U)bytes="unrecognized foreign journal bytes";
    write_new(journal_path(f),bytes);auto& records=opened.value()->record_store();
    check(!records.read() && !records.create_prepared(f.plan) && !records.set_terminal(f.plan,WinReMetadataRecordState::rolled_back),
      "Matching, torn and unknown pre-existing journals must never confer ownership or be overwritten");
    const auto report=publish_winre_metadata_pair(f.plan,*opened.value(),records,guard);
    check(!report,"Foreign journal must stop publication before preparation or live-file changes");
    opened.value().reset();check(read_bytes(journal_path(f))==bytes && read_bytes(f.paths[0][0])=="old BCD bytes" &&
      read_bytes(f.paths[1][1])=="new XML bytes" && !std::filesystem::exists(f.paths[0][2]),
      "Unknown existing bytes and all metadata must be retained exactly");
  }
  std::cout<<"PASS native matching torn and foreign journals refused without modification\n";
}
class JournalReadDeny final {
 public:
  explicit JournalReadDeny(const std::filesystem::path& path){
    handle_=UniqueHandle(CreateFileW(path.c_str(),READ_CONTROL|WRITE_DAC,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(static_cast<bool>(handle_),"Open only synthetic journal security descriptor");
    check(GetSecurityInfo(handle_.get(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&original_acl_,nullptr,
      &original_)==ERROR_SUCCESS,"Save original synthetic journal DACL");
    SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision{};
    check(GetSecurityDescriptorControl(original_,&control,&revision)!=FALSE,"Read original DACL inheritance state");
    restore_flags_=DACL_SECURITY_INFORMATION|((control&SE_DACL_PROTECTED)?PROTECTED_DACL_SECURITY_INFORMATION:UNPROTECTED_DACL_SECURITY_INFORMATION);
  }
  void deny_new_read_handles(){
    PSECURITY_DESCRIPTOR denied{};check(ConvertStringSecurityDescriptorToSecurityDescriptorW(
      L"D:P(D;;FR;;;WD)",SDDL_REVISION_1,&denied,nullptr)!=FALSE,"Construct synthetic read-denial DACL");
    PACL acl{};BOOL present{},defaulted{};
    const bool parsed=GetSecurityDescriptorDacl(denied,&present,&acl,&defaulted)!=FALSE && present;
    const auto status=parsed?SetSecurityInfo(handle_.get(),SE_FILE_OBJECT,
      DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,nullptr,nullptr,acl,nullptr):ERROR_INVALID_ACL;
    LocalFree(denied);check(status==ERROR_SUCCESS,"Apply synthetic read-denial DACL");
  }
  void restore(){check(SetSecurityInfo(handle_.get(),SE_FILE_OBJECT,restore_flags_,nullptr,nullptr,original_acl_,nullptr)==ERROR_SUCCESS,
    "Restore original synthetic DACL");}
  ~JournalReadDeny(){if(original_){SetSecurityInfo(handle_.get(),SE_FILE_OBJECT,restore_flags_,nullptr,nullptr,original_acl_,nullptr);LocalFree(original_);}}
 private:
  UniqueHandle handle_;PSECURITY_DESCRIPTOR original_{};PACL original_acl_{};DWORD restore_flags_{DACL_SECURITY_INFORMATION};
};
void native_readback_access_failure_cannot_return_cached_durability(
    const std::filesystem::path& root,const WinReMetadataDirectoryBinding& volume,ScratchGuard& guard){
  Fixture f(root,24U,volume);auto opened=open_windows_winre_metadata_transaction(f.plan,guard.expected,f.bindings,guard);
  check(static_cast<bool>(opened),"Acquire native readback-error fixture");auto& records=opened.value()->record_store();
  check(static_cast<bool>(records.create_prepared(f.plan)),"Prepare readback-error fixture");
  const auto bytes=read_bytes(journal_path(f));JournalReadDeny access(journal_path(f));access.deny_new_read_handles();
  const auto unreadable=records.read();const auto refused=records.set_terminal(f.plan,WinReMetadataRecordState::committed);
  access.restore();
  check(!unreadable && unreadable.error().native_code==ERROR_ACCESS_DENIED && !refused,
    "Actual independent-read access denial must fail, never return cached persistence or append terminal");
  check(read_bytes(journal_path(f))==bytes,"Readback failure must preserve prepared bytes");
  const auto proved=records.read();check(proved && proved.value() && proved.value()->durability_verified &&
    proved.value()->state==WinReMetadataRecordState::prepared,"Restored reader access must reflush and independently reprove preparation");
  const auto recovered=recover_winre_metadata_pair(f.plan,*opened.value(),records,guard);
  check(recovered && recovered.value().outcome==WinReMetadataOutcome::rolled_back,
    "After readback reproof, same-process prepared state may safely roll back");
  std::cout<<"PASS native independent read access failure rejects cached durability and terminal write\n";
}
}  // namespace

int wmain(){
  wchar_t module[1024]{};if(!GetModuleFileNameW(nullptr,module,1024U))return 2;
  const std::filesystem::path executable(module);const auto root=executable.parent_path();
  const auto leaf=root.filename().wstring();const std::wstring prefix=L"WinRE-Metadata-Session-";
  if(executable.filename()!=L"tests.exe" || root.parent_path()!=L"R:\\Y-TEC-Test" ||
      !leaf.starts_with(prefix) || leaf.size()!=prefix.size()+32U ||
      leaf.substr(prefix.size()).find_first_not_of(L"0123456789abcdef")!=std::wstring::npos)return 2;
  try{
    UniqueHandle volume(CreateFileW(L"\\\\.\\R:",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(static_cast<bool>(volume),"Synthetic R volume required");std::array<std::byte,1024U> buffer{};DWORD n{};
    check(DeviceIoControl(volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0U,buffer.data(),
      static_cast<DWORD>(buffer.size()),&n,nullptr)!=FALSE,"Independent scratch extent query");
    const auto extent=ytec::diskmodel::decode_single_physical_volume_extent(std::span(buffer).first(n));
    check(static_cast<bool>(extent),"Scratch must have one physical extent");
    auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();auto report=inventory->enumerate();
    check(static_cast<bool>(report),"Read-only VM inventory");ScratchGuard guard;bool matched=false;
    for(const auto& d:report.value().disks)if(d.disk_number==extent.value().disk_number){
      // The device-descriptor serial differs from the WWN UniqueId checked by
      // the VM controller. This is the observed minimized descriptor token.
      check(d.serial_suffix=="00000001" && d.model==L"VMware Virtual SATA Hard Drive",
            "Only the pre-authorized synthetic scratch identity is accepted");
      auto identity=ytec::diskmodel::make_stable_disk_identity(d,false);check(static_cast<bool>(identity),"Stable scratch identity");
      guard.expected=identity.value();matched=true;
    }
    check(matched && static_cast<bool>(guard.revalidate_target()),"Stable synthetic target guard");
    wchar_t guid[64]{};check(GetVolumeNameForVolumeMountPointW(L"R:\\",guid,64U)!=FALSE,"Scratch Volume GUID");
    UniqueHandle directory(CreateFileW(L"R:\\",FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
      nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));FILE_ID_INFO id{};
    check(directory && GetFileInformationByHandleEx(directory.get(),FileIdInfo,&id,sizeof(id)),"Reviewed scratch volume serial");
    const WinReMetadataDirectoryBinding binding{guid,{extent.value().disk_number,extent.value().offset_bytes,
      extent.value().length_bytes,L"NTFS"},id.VolumeSerialNumber,{}};
    native_session_publication_and_reopen_rollback(root,binding,guard);
    native_binding_must_match_the_reviewed_stable_target(root,binding,guard);
    native_invalid_bindings_and_changed_reviewed_bytes_refuse_acquisition(root,binding,guard);
    native_hardlinks_and_reparse_ancestors_are_not_adopted(root,binding,guard);
    native_guard_loss_and_foreign_namespace_stop_before_moves(root,binding,guard);
    native_absent_priors_recover_to_absence_without_deletion(root,binding,guard);
    native_stable_identity_and_volume_number_cannot_name_different_disks(root,binding,guard);
    native_created_journal_publishes_a_durable_pair_without_reversing_commit(root,binding,guard);
    native_journal_rolls_back_each_before_and_after_move_failure(root,binding,guard);
    native_prepared_journal_survives_guard_loss_and_restores_absence(root,binding,guard);
    native_existing_journals_are_preserved_without_adoption(root,binding,guard);
    native_readback_access_failure_cannot_return_cached_durability(root,binding,guard);
    return 0;
  }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
