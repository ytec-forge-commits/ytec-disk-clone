#include "ytec/bootrepair/winre_bcd_stage_windows.h"
#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/bootrepair/system_volume_mount.h"
#include "ytec/diskmodel/physical_disk.h"
#include "ytec/imageformat/sha256.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <winioctl.h>
#include <objbase.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec::bootrepair;
using ytec::clonecore::UniqueHandle;
using ytec::clonecore::Status;
void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
std::string bytes(const std::filesystem::path& p){
  // The production transaction retains DELETE access for no-replace renames.
  // An independent reader must share that access even though it only reads.
  UniqueHandle f(CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
  if(!f)std::wcerr<<L"Independent read: "<<p.wstring()<<L" code="<<GetLastError()<<L'\n';
  check(static_cast<bool>(f),"Independent synthetic file read");
  LARGE_INTEGER length{};check(GetFileSizeEx(f.get(),&length)&&length.QuadPart>=0&&length.QuadPart<=64LL*1024*1024,"Bounded independent fixture and SDI read");
  std::string content(static_cast<std::size_t>(length.QuadPart),'\0');DWORD count{};
  check(ReadFile(f.get(),content.data(),static_cast<DWORD>(content.size()),&count,nullptr)&&count==content.size(),"Complete independent fixture read");
  return content;
}
WinReMetadataFile review(const std::filesystem::path& p){
  auto fs=make_windows_bcd_store_file_system();auto id=fs->observe_regular_file_identity(p.wstring());
  check(id&&id.value(),"Review exact fixture file");const auto raw=bytes(p);auto hash=ytec::imageformat::sha256(std::as_bytes(std::span(raw)));
  check(static_cast<bool>(hash),"Hash synthetic fixture");return {*id.value(),hash.value()};
}
class Guard final:public IWinReRegistrationTargetGuard {
 public:bool reject{};unsigned calls{};
  Status revalidate_target() override {++calls;if(reject)return Status::failure({.code=ytec::clonecore::ErrorCode::identity_mismatch,.native_code=1167U,.operation=L"Synthetic guard loss",.message=L"Injected"});return ytec::clonecore::success_status();}
};
struct Fixture {
  WindowsWinReBcdStageRequest request;
  std::filesystem::path directory,live,stage,work;
  Fixture(const std::filesystem::path& root,unsigned n,const WindowsWinReBcdStageRequest& prototype):request(prototype){
    directory=root/(L"case-"+std::to_wstring(n));check(std::filesystem::create_directory(directory),"Fresh owned fixture directory");
    live=directory/L"BCD";check(CopyFileW((root/L"input.bcd").c_str(),live.c_str(),TRUE)!=FALSE,"Fresh synthetic BCD copy");
    request.transaction_id[0]=static_cast<std::byte>(n);request.directories[0].relative_directory=directory.wstring().substr(3U);request.reviewed_bcd=review(live);
    const wchar_t* hex=L"0123456789abcdef";std::wstring tx(32U,L'0');tx[0]=hex[n>>4U];tx[1]=hex[n&15U];
    stage=directory/(L".ytec-winre-"+tx+L"-BCD.new");
    work=directory/(L".ytec-winre-"+tx+L"-BCD.work");
  }
};
class Runner final:public IProcessRunner {
 public:std::unique_ptr<IProcessRunner> native=make_windows_servicing_process_runner();unsigned calls{},fail_on{};std::function<void()> after;
  ytec::clonecore::Result<ProcessResult> run(const std::wstring& exe,const std::vector<std::wstring>& args,const std::wstring& cwd) override {
    ++calls;check(args.size()>3U&&args[0]==L"/store"&&args[1].starts_with(L"\\\\?\\Volume{"),"Every native child must name exact stage /store");
    if(calls==fail_on)return ytec::clonecore::Result<ProcessResult>::failure({.code=ytec::clonecore::ErrorCode::io_failed,.native_code=5U,.operation=L"Synthetic command failure",.message=L"Injected"});
    auto result=native->run(exe,args,cwd);if(after)after();return result;
  }
};
class DenyTrust final:public IExecutableTrustVerifier {public:Status verify_microsoft_signed(const std::wstring&) override {return Status::failure({.code=ytec::clonecore::ErrorCode::verification_failed,.native_code=5U,.operation=L"Synthetic trust denial",.message=L"Injected"});}};
void write_new(const std::filesystem::path& path,std::string_view data){
  UniqueHandle file(CreateFileW(path.c_str(),GENERIC_WRITE,0U,nullptr,CREATE_NEW,0U,nullptr));DWORD n{};
  check(file&&WriteFile(file.get(),data.data(),static_cast<DWORD>(data.size()),&n,nullptr)&&n==data.size()&&FlushFileBuffers(file.get()),"Fresh sealed synthetic XML fixture");
}
void recovery_inputs(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  const auto directory=root/L"recovery-inputs";
  check(std::filesystem::create_directory(directory),"Fresh synthetic recovery inputs");
  const std::array<std::filesystem::path,3> paths{directory/L"ReAgent.xml",directory/L"Winre.wim",directory/L"boot.sdi"};
  const std::array<std::string,3> content{"<WindowsRE version=\"2.0\"/>","synthetic-WIM-not-bootable","synthetic-SDI-not-bootable"};
  WindowsWinReRecoveryInputsRequest request;request.target=prototype.target;
  request.directories={prototype.directories[0],prototype.directories[0]};
  for(auto& binding:request.directories)binding.relative_directory=directory.wstring().substr(3U);
  for(std::size_t i=0;i<paths.size();++i){write_new(paths[i],content[i]);request.reviewed[i]=review(paths[i]);}
  Guard guard;
  auto held=open_windows_winre_recovery_inputs(request,guard);
  check(static_cast<bool>(held),"Reviewed XML WIM SDI must acquire a continuous read-only physically bound input context");
  const auto xml=held.value()->xml_snapshot();
  check(xml.size()==content[0].size()&&std::memcmp(xml.data(),content[0].data(),xml.size())==0,"XML snapshot must be the exact reviewed bytes");
  check(static_cast<bool>(held.value()->revalidate()),"Held recovery inputs must revalidate");
  for(const auto& path:paths){
    UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!writer&&!DeleteFileW(path.c_str()),"Each held recovery input must deny competing writes and deletion");
  }
  check(!MoveFileW(directory.c_str(),(directory.wstring()+L"-foreign").c_str()),"Recovery input ancestors must remain held");
  guard.reject=true;check(!held.value()->revalidate(),"Recovery context must retain the same target guard");guard.reject=false;
  held.value().reset();
  for(std::size_t i=0;i<paths.size();++i)check(bytes(paths[i])==content[i],"Read-only acquisition must preserve all input bytes");
  for(unsigned scenario=0U;scenario<13U;++scenario){
    auto wrong=request;Guard denied;
    if(scenario==0U)wrong.reviewed[1].sha256[0]^=std::byte{1};
    if(scenario==1U)++wrong.reviewed[2].identity.change_time;
    if(scenario==2U)++wrong.directories[1].volume_serial_number;
    if(scenario==3U)wrong.directories[1].location.starting_offset+=512U;
    if(scenario==4U)wrong.target.is_system_disk=true;
    if(scenario==5U)denied.reject=true;
    if(scenario==6U)wrong.reviewed[1]=wrong.reviewed[2];
    if(scenario==7U)wrong.directories[1].relative_directory+=L"\\..\\recovery-inputs";
    if(scenario==8U)wrong.reviewed[0].identity.length=65537U;
    if(scenario==9U)wrong.reviewed[1].identity.length=32ULL*1024ULL*1024ULL*1024ULL+1U;
    if(scenario==10U)wrong.reviewed[2].identity.length=64ULL*1024ULL*1024ULL+1U;
    if(scenario==11U)wrong.reviewed[0].identity.length=0U;
    UniqueHandle competing_writer;
    if(scenario==12U){
      competing_writer=UniqueHandle(CreateFileW(paths[1].c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
      check(static_cast<bool>(competing_writer),"Synthetic pre-existing writer");
    }
    check(!open_windows_winre_recovery_inputs(wrong,denied),"Changed reviewed input, binding, system target, guard or alias must refuse");
  }
  const auto alias=root/L"recovery-inputs-alias";
  check(CreateSymbolicLinkW(alias.c_str(),directory.c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY)!=FALSE,"Synthetic directory reparse fixture");
  auto wrong=request;wrong.directories[1].relative_directory=alias.wstring().substr(3U);
  check(!open_windows_winre_recovery_inputs(wrong,guard),"A directory reparse alias must not replace the reviewed ancestry");
  {std::ofstream changed(paths[0],std::ios::binary|std::ios::app);changed<<"drift";check(changed.good(),"Synthetic stale reviewed XML");}
  check(!open_windows_winre_recovery_inputs(request,guard),"Changed bytes after review must refuse even when the object is the same");
  request.reviewed[0]=review(paths[0]);
  check(CreateHardLinkW((directory/L"foreign-wim-link").c_str(),paths[1].c_str(),nullptr)!=FALSE,"Synthetic input hardlink fixture");
  check(!open_windows_winre_recovery_inputs(request,guard),"A reviewed hash cannot authorize a hardlinked recovery image");
  std::cout<<"PASS native recovery inputs exact3 read-only holds snapshot physical guard and16 refusal cases\n";
}
void actual_recovery_inputs(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  const auto directory=root/L"actual-inputs";
  if(!std::filesystem::exists(directory))return;
  WindowsWinReRecoveryInputsRequest request;request.target=prototype.target;
  request.directories={prototype.directories[0],prototype.directories[0]};
  for(auto& binding:request.directories)binding.relative_directory=directory.wstring().substr(3U);
  const std::array<std::filesystem::path,3> paths{directory/L"ReAgent.xml",directory/L"Winre.wim",directory/L"boot.sdi"};
  for(std::size_t i=0;i<paths.size();++i){
    if(i!=1U){request.reviewed[i]=review(paths[i]);continue;}
    auto image=observe_winre_registration_image_with_windows_apis(paths[i].wstring());check(static_cast<bool>(image),"Review actual VM-only recovery input");
    const auto& v=image.value();
    request.reviewed[i]={{v.volume_serial_number,v.file_id,v.length,v.last_write_time,v.change_time},v.sha256};
  }
  check(request.reviewed[1].identity.length>256ULL*1024ULL*1024ULL&&request.reviewed[2].identity.length>1024ULL*1024ULL,"Actual Windows recovery payload sizes, no tiny synthetic substitute");
  Guard guard;auto held=open_windows_winre_recovery_inputs(request,guard);
  check(static_cast<bool>(held),"Actual VM WIM SDI XML must be held with full streaming hashes");
  const auto original=bytes(paths[0]);const auto snapshot=held.value()->xml_snapshot();
  check(snapshot.size()==original.size()&&std::memcmp(snapshot.data(),original.data(),snapshot.size())==0,"Actual original XML snapshot");
  for(const auto& path:paths){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!writer&&!DeleteFileW(path.c_str()),"All actual input objects must stay protected");}
  check(static_cast<bool>(held.value()->revalidate()),"Actual retained recovery input identities and extents");
  std::cout<<"PASS native actual VM WIM SDI XML full streaming hash and continuous read-only holds\n";
}
struct PairFixture {
  Fixture bcd;
  std::array<WinReMetadataDirectoryBinding,2> bindings;
  std::filesystem::path xml,xml_stage,bcd_backup,xml_backup,journal;
  WinReMetadataPlan plan;
  PairFixture(const std::filesystem::path& root,unsigned n,const WindowsWinReBcdStageRequest& prototype):bcd(root,n,prototype){
    auto xml_dir=bcd.directory/L"xml";check(std::filesystem::create_directory(xml_dir),"Fresh XML parent");
    const auto prefix=bcd.stage.filename().wstring().substr(0U,45U); // .ytec-winre-<32hex>-
    xml=xml_dir/L"ReAgent.xml";xml_stage=xml_dir/(prefix+L"ReAgent.xml.new");xml_backup=xml_dir/(prefix+L"ReAgent.xml.old");
    bcd_backup=bcd.directory/(prefix+L"BCD.old");journal=bcd.directory/(prefix+L"BCD.journal");
    write_new(xml,"<SyntheticOld/>");write_new(xml_stage,"<SyntheticNew/>");
    bindings={bcd.request.directories[0],bcd.request.directories[0]};bindings[1].relative_directory=xml_dir.wstring().substr(3U);
    plan.transaction_id=bcd.request.transaction_id;plan.files[1]={review(xml),review(xml_stage)};
  }
};
void handoff_publication(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  PairFixture f(root,14U,prototype);const auto original=bytes(f.bcd.live);Guard guard;
  auto prepared=prepare_windows_winre_bcd_stage(f.bcd.request,guard);check(static_cast<bool>(prepared),"Prepare native handoff fixture");
  f.plan.files[0]={prepared.value()->prior(),prepared.value()->replacement()};const auto profile=prepared.value()->plan();
  // Keeping the preparation holds and reopening the same BCD must fail. A
  // successful handoff therefore has to transfer ownership of the held objects.
  check(!open_windows_winre_metadata_transaction(f.plan,f.bcd.request.target,f.bindings,guard),"Opening a second writer cannot replace continuous BCD holds");
  auto transaction=handoff_windows_winre_bcd_stage(prepared.take_value(),f.plan,f.bcd.request.target,f.bindings,guard);
  if(!transaction)std::wcerr<<transaction.error().operation<<L" code="<<transaction.error().native_code<<L'\n';
  check(static_cast<bool>(transaction),"Native stage handles must transfer directly to publication without sharing violation");
  UniqueHandle writer(CreateFileW(f.bcd.stage.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
  check(!writer&&!DeleteFileW(f.bcd.live.c_str())&&!MoveFileW(f.bcd.directory.c_str(),(f.bcd.directory.wstring()+L"-foreign").c_str()),"Transferred stage live and ancestors stay protected");
  auto published=publish_winre_metadata_pair(f.plan,*transaction.value(),transaction.value()->record_store(),guard);
  check(published&&published.value().outcome==WinReMetadataOutcome::committed&&published.value().prepared_record_verified&&published.value().replacement_pair_verified&&published.value().terminal_record_verified,"Transferred native context must publish both files with owned durable journal");
  auto observed=transaction.value()->observe();check(observed&&observed.value()[0][0]&&observed.value()[1][0]&&!observed.value()[0][1]&&!observed.value()[1][1]&&observed.value()[0][0]->identity.file_id==f.plan.files[0].replacement.identity.file_id&&observed.value()[1][0]->identity.file_id==f.plan.files[1].replacement.identity.file_id,"Published names track original transferred object IDs");
  guard.reject=true;check(!transaction.value()->observe()&&!transaction.value()->flush_owned(),"Transferred physical guard remains active after publication");guard.reject=false;
  check(static_cast<bool>(transaction.value()->observe()),"Published context uses new positions rather than stale preparation names");transaction.value().reset();
  const auto live_bytes=bytes(f.bcd.live);
  check(bytes(f.bcd_backup)==original&&bytes(f.xml)=="<SyntheticNew/>"&&bytes(f.xml_backup)=="<SyntheticOld/>"&&validate_prepared_winre_bcd_stage(std::as_bytes(std::span(live_bytes)),profile),"Independent reopening proves original backup synthetic XML and complete generated BCD profile");
  const auto journal=bytes(f.journal);auto record=parse_winre_metadata_journal(std::as_bytes(std::span(journal)));
  check(journal.size()==768U&&record&&record.value().state==WinReMetadataRecordState::committed,"Independent durable two-record committed journal");
  std::cout<<"PASS native prepare to pair publication continuous handles durable journal and postrename guard\n";
}
class ForeignStage final:public IWindowsWinReBcdStage {
 public:explicit ForeignStage(std::unique_ptr<IWindowsWinReBcdStage> held):held_(std::move(held)){}
  const WinReBcdStagePlan& plan() const noexcept override{return held_->plan();}
  const WinReMetadataFile& prior() const noexcept override{return held_->prior();}
  const WinReMetadataFile& replacement() const noexcept override{return held_->replacement();}
  const std::wstring& stage_path() const noexcept override{return held_->stage_path();}
  Status revalidate() override{return held_->revalidate();}
 private:std::unique_ptr<IWindowsWinReBcdStage> held_;
};
class ForeignRecoveryInputs final:public IWindowsWinReRecoveryInputs {
 public:explicit ForeignRecoveryInputs(std::unique_ptr<IWindowsWinReRecoveryInputs> held):held_(std::move(held)){}
  std::span<const std::byte> xml_snapshot() const noexcept override{return held_->xml_snapshot();}
  Status revalidate() override{return held_->revalidate();}
 private:std::unique_ptr<IWindowsWinReRecoveryInputs> held_;
};
void handoff_negatives(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  for(unsigned n=15U;n<=24U;++n){
    PairFixture f(root,n,prototype);const auto original=bytes(f.bcd.live);Guard guard,other;
    auto prepared=prepare_windows_winre_bcd_stage(f.bcd.request,guard);check(static_cast<bool>(prepared),"Prepare negative handoff fixture");
    const auto replacement=prepared.value()->replacement();f.plan.files[0]={prepared.value()->prior(),replacement};auto target=f.bcd.request.target;
    auto* selected=&guard;
    if(n==15U)f.plan.transaction_id[1]=std::byte{1};
    if(n==16U)++target.logical_sector_size;
    if(n==17U)selected=&other;
    if(n==18U)f.bindings[0].relative_directory+=L"\\xml";
    if(n==19U)++f.plan.files[0].prior->identity.change_time;
    if(n==20U)f.plan.files[0].replacement.sha256[0]^=std::byte{1};
    if(n==21U){std::ofstream changed(f.xml_stage,std::ios::binary|std::ios::app);changed<<"changed";check(changed.good(),"Change synthetic XML after review");}
    if(n==22U)guard.reject=true;
    if(n==23U)prepared.value()=std::make_unique<ForeignStage>(prepared.take_value());
    if(n==24U)prepared.value().reset();
    auto transferred=handoff_windows_winre_bcd_stage(prepared.take_value(),f.plan,target,f.bindings,*selected);
    check(!transferred,"Foreign context or mismatched operation target guard parent identity or XML must refuse handoff");
    check(bytes(f.bcd.live)==original&&review(f.bcd.stage).sha256==replacement.sha256&&bytes(f.xml)=="<SyntheticOld/>"&&!std::filesystem::exists(f.bcd_backup)&&!std::filesystem::exists(f.xml_backup)&&!std::filesystem::exists(f.journal),"Rejected handoff must preserve stages original names and leave journal absent");
  }
  std::cout<<"PASS native10 handoff operation target guard parent identity XML drift and foreign context gates\n";
}
class FailXmlPublication final:public IWinReMetadataSession {
 public:explicit FailXmlPublication(IWinReMetadataSession& native):native_(native){}
  ytec::clonecore::Result<WinReMetadataSnapshot> observe() override{return native_.observe();}
  Status flush_owned() override{return native_.flush_owned();}
  Status move_no_replace(WinReMetadataRole role,WinReMetadataPosition from,WinReMetadataPosition to,const WinReMetadataFile& file) override{
    if(!failed_&&role==WinReMetadataRole::xml&&from==WinReMetadataPosition::staged&&to==WinReMetadataPosition::live){
      failed_=true;return Status::failure({.code=ytec::clonecore::ErrorCode::io_failed,.native_code=5U,.operation=L"Synthetic XML publication failure",.message=L"Injected"});}
    return native_.move_no_replace(role,from,to,file);
  }
 private:IWinReMetadataSession& native_;bool failed_{};
};
void handoff_rollback(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  PairFixture f(root,25U,prototype);const auto original=bytes(f.bcd.live);Guard guard;
  auto prepared=prepare_windows_winre_bcd_stage(f.bcd.request,guard);check(static_cast<bool>(prepared),"Prepare native reverse-publication fixture");
  f.plan.files[0]={prepared.value()->prior(),prepared.value()->replacement()};
  auto transaction=handoff_windows_winre_bcd_stage(prepared.take_value(),f.plan,f.bcd.request.target,f.bindings,guard);check(static_cast<bool>(transaction),"Transfer native reverse-publication fixture");
  FailXmlPublication injected(*transaction.value());auto published=publish_winre_metadata_pair(f.plan,injected,transaction.value()->record_store(),guard);
  check(published&&published.value().outcome==WinReMetadataOutcome::rolled_back&&published.value().primary_failure&&published.value().original_pair_verified&&published.value().terminal_record_verified,"XML failure after real BCD publication must reverse both roles through the same held context");
  auto observed=transaction.value()->observe();check(observed&&observed.value()[0][0]&&observed.value()[0][1]&&observed.value()[1][0]&&observed.value()[1][1]&&!observed.value()[0][2]&&!observed.value()[1][2]&&observed.value()[0][0]->identity.file_id==f.plan.files[0].prior->identity.file_id&&observed.value()[0][1]->identity.file_id==f.plan.files[0].replacement.identity.file_id,"Native rollback restores original IDs and retains generated stage IDs");
  transaction.value().reset();check(bytes(f.bcd.live)==original&&bytes(f.xml)=="<SyntheticOld/>"&&bytes(f.xml_stage)=="<SyntheticNew/>","Independent native rollback retains original and generated contents");
  const auto journal=bytes(f.journal);auto record=parse_winre_metadata_journal(std::as_bytes(std::span(journal)));
  check(journal.size()==768U&&record&&record.value().state==WinReMetadataRecordState::rolled_back,"Independent durable rolled-back journal");
  std::cout<<"PASS native transferred context reverses real BCD publication on injected XML failure\n";
}
std::wstring fresh_transaction(Fixture& f){
  GUID transaction{};check(SUCCEEDED(CoCreateGuid(&transaction)),"Fresh independent transaction");
  memcpy(f.request.transaction_id.data(),&transaction,16U);
  const wchar_t* hex=L"0123456789abcdef";std::wstring prefix=L".ytec-winre-";
  for(auto value:f.request.transaction_id){const auto n=std::to_integer<unsigned>(value);prefix+=hex[n>>4U];prefix+=hex[n&15U];}
  prefix+=L"-";f.stage=f.directory/(prefix+L"BCD.new");f.work=f.directory/(prefix+L"BCD.work");return prefix;
}
void coherent_preparation(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  if(!std::filesystem::exists(root/L"coherent-expected.txt"))return;
  std::ifstream expected(root/L"coherent-expected.txt");std::array<std::string,5> fields;
  for(auto& field:fields)check(static_cast<bool>(std::getline(expected,field)),"Independent reviewed prior XML fields");
  const auto wide=[](const std::string& text){return std::wstring(text.begin(),text.end());};
  const WinReXmlBinding before{wide(fields[0]),wide(fields[1]),static_cast<std::uint32_t>(std::stoul(fields[2])),std::stoull(fields[3]),wide(fields[4])};
  const std::filesystem::path xml=L"R:\\Windows\\System32\\Recovery\\ReAgent.xml";
  const std::filesystem::path wim=L"R:\\Recovery\\WindowsRE\\Winre.wim",sdi=L"R:\\Recovery\\WindowsRE\\boot.sdi";
  const auto original=bytes(xml);
  WindowsWinReRecoveryInputsRequest request;request.target=prototype.target;request.directories={prototype.directories[1],prototype.directories[2]};
  request.directories[0].relative_directory=L"Windows\\System32\\Recovery";request.directories[1].relative_directory=L"Recovery\\WindowsRE";
  auto actual=observe_winre_registration_image_with_windows_apis(wim.wstring());check(static_cast<bool>(actual),"Review actual retained WIM for coherent publication");const auto& value=actual.value();
  request.reviewed={review(xml),WinReMetadataFile{{value.volume_serial_number,value.file_id,value.length,value.last_write_time,value.change_time},value.sha256},review(sdi)};

  // Omitting native ownership, guard identity, prior-XML matching or absence
  // checks would incorrectly accept at least one of these real native cases.
  for(unsigned n=27U;n<=36U;++n){
    Guard guard,other;Fixture f(root,n,prototype);const auto prefix=fresh_transaction(f);const auto original_bcd=bytes(f.live);
    auto stage=prepare_windows_winre_bcd_stage(f.request,guard);check(static_cast<bool>(stage),"Prepare coherent refusal BCD");
    const auto replacement=stage.value()->replacement();auto inputs=open_windows_winre_recovery_inputs(request,guard);check(static_cast<bool>(inputs),"Hold coherent refusal payloads");
    auto prior=before;auto* selected=&guard;std::filesystem::path foreign;
    if(n==27U)prior.partition_offset+=512U;
    if(n==28U)selected=&other;
    if(n==29U)guard.reject=true;
    if(n==30U)stage.value()=std::make_unique<ForeignStage>(stage.take_value());
    if(n==31U)stage.value().reset();
    if(n==32U)inputs.value()=std::make_unique<ForeignRecoveryInputs>(inputs.take_value());
    if(n==33U)inputs.value().reset();
    if(n==34U)foreign=xml.parent_path()/(prefix+L"ReAgent.xml.new");
    if(n==35U)foreign=xml.parent_path()/(prefix+L"ReAgent.xml.old");
    if(n==36U)foreign=f.directory/(prefix+L"BCD.journal");
    if(!foreign.empty()){std::ofstream file(foreign,std::ios::binary);file<<"foreign-owned";check(file.good(),"Fresh foreign refusal marker");}
    auto rejected=prepare_windows_winre_metadata_pair(stage.take_value(),inputs.take_value(),prior,*selected);
    check(!rejected,"Coherent preparation must refuse wrong prior guard foreign/null contexts or existing stage backup journal");
    check(bytes(xml)==original&&bytes(f.live)==original_bcd&&review(f.stage).sha256==replacement.sha256,"Coherent refusal must preserve both live objects and the prepared BCD");
    if(!foreign.empty())check(bytes(foreign)=="foreign-owned","Foreign stage backup or journal must not be adopted or replaced");
    for(const auto& path:{wim,sdi}){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
      check(static_cast<bool>(writer),"Consumed refusal contexts release payload handles without editing payloads");}
  }
  std::cout<<"PASS native10 coherent prior guard ownership and foreign stage backup journal refusal gates\n";
  {
    Guard guard;Fixture f(root,37U,prototype);const auto prefix=fresh_transaction(f);const auto original_bcd=bytes(f.live);
    auto stage=prepare_windows_winre_bcd_stage(f.request,guard);check(static_cast<bool>(stage),"Prepare coherent rollback BCD");
    auto inputs=open_windows_winre_recovery_inputs(request,guard);check(static_cast<bool>(inputs),"Hold coherent rollback payloads");
    auto candidate=prepare_windows_winre_metadata_pair(stage.take_value(),inputs.take_value(),before,guard);check(static_cast<bool>(candidate),"Prepare actual XML for coherent rollback");
    const auto plan=candidate.value().plan;auto& native=*candidate.value().transaction;FailXmlPublication injected(native);
    const auto result=publish_winre_metadata_pair(plan,injected,native.record_store(),guard);
    check(result&&result.value().outcome==WinReMetadataOutcome::rolled_back&&result.value().primary_failure&&result.value().original_pair_verified&&result.value().terminal_record_verified,"Actual XML failure must roll back the real published BCD and XML names");
    const auto observed=native.observe();check(observed&&observed.value()[0][0]&&observed.value()[1][0]&&observed.value()[0][1]&&observed.value()[1][1]&&!observed.value()[0][2]&&!observed.value()[1][2]&&observed.value()[0][0]->identity.file_id==plan.files[0].prior->identity.file_id&&observed.value()[1][0]->identity.file_id==plan.files[1].prior->identity.file_id,"Coherent rollback restores original objects and retains both generated stages");
    for(const auto& path:{wim,sdi}){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
      check(!writer&&!DeleteFileW(path.c_str()),"Payload holds must survive coherent rollback");}
    candidate.value().transaction.reset();
    check(bytes(xml)==original&&bytes(f.live)==original_bcd&&std::filesystem::exists(f.stage)&&std::filesystem::exists(xml.parent_path()/(prefix+L"ReAgent.xml.new")),"Independent reopening verifies exact original content after coherent rollback");
    const auto raw=bytes(f.directory/(prefix+L"BCD.journal"));const auto record=parse_winre_metadata_journal(std::as_bytes(std::span(raw)));
    check(raw.size()==768U&&record&&record.value().state==WinReMetadataRecordState::rolled_back,"Independent coherent rolled-back durable journal");
  }
  std::cout<<"PASS native coherent real XML rollback retains WIM SDI original IDs stages and durable terminal record\n";
  // Rollback preserves bytes and file ID, but owned renames update NTFS times.
  // A new operation must independently review that new metadata observation.
  request.reviewed[0]=review(xml);
  Guard guard;Fixture f(root,26U,prototype);const auto prefix=fresh_transaction(f);
  auto prepared=prepare_windows_winre_bcd_stage(f.request,guard);check(static_cast<bool>(prepared),"Prepare native BCD for coherent recovery input publication");
  const auto bcd_profile=prepared.value()->plan();
  auto inputs=open_windows_winre_recovery_inputs(request,guard);check(static_cast<bool>(inputs),"Hold actual3 recovery inputs for coherent preparation");
  auto candidate=prepare_windows_winre_metadata_pair(prepared.take_value(),inputs.take_value(),before,guard);
  if(!candidate)std::wcerr<<candidate.error().operation<<L" code="<<candidate.error().native_code<<L'\n';
  check(static_cast<bool>(candidate),"Held actual inputs must produce a coherent staged XML and continuously held publication transaction");
  const auto plan=candidate.value().plan;const auto xml_stage=xml.parent_path()/(prefix+L"ReAgent.xml.new");
  check(bytes(xml)==original&&!std::filesystem::exists(f.directory/(prefix+L"BCD.journal"))&&std::filesystem::exists(xml_stage),"Preparation must preserve live XML and leave journal absent");
  for(const auto& path:{xml,wim,sdi,xml_stage}){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!writer&&!DeleteFileW(path.c_str()),"Both XML objects and actual recovery payloads must remain held before publication");}
  auto& native=*candidate.value().transaction;
  const auto published=publish_winre_metadata_pair(plan,native,native.record_store(),guard);
  check(published&&published.value().outcome==WinReMetadataOutcome::committed&&published.value().replacement_pair_verified&&published.value().terminal_record_verified,"Actual recovery input context must publish coherent BCD and generated XML with durable journal");
  for(const auto& path:{wim,sdi}){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!writer&&!DeleteFileW(path.c_str()),"Recovery payload holds must survive metadata publication");}
  guard.reject=true;check(!native.observe()&&!native.flush_owned(),"Coherent publication retains target guard");guard.reject=false;
  const auto current=native.observe();check(current&&current.value()[1][0]&&current.value()[1][0]->identity.file_id==plan.files[1].replacement.identity.file_id,"Published XML is the same generated file object");
  candidate.value().transaction.reset();
  const auto content=bytes(xml);GUID disk{};const auto& gpt=std::get<BcdGptPartitionReference>(prototype.logical.recovery_partition);memcpy(&disk,gpt.disk_guid.data(),16U);wchar_t disk_text[39]{};check(StringFromGUID2(disk,disk_text,39)==39,"Independent native disk GUID format");
  const WinReXmlBinding literal{f.request.logical.new_recovery_guid,L"\\Recovery\\WindowsRE",0U,prototype.directories[2].location.starting_offset,disk_text};
  const auto bcd_content=bytes(f.live);
  check(rewrite_winre_xml_for_target(std::as_bytes(std::span(content)),literal,literal)&&validate_prepared_winre_bcd_stage(std::as_bytes(std::span(bcd_content)),bcd_profile),"Independent reopening must prove XML literal fields and the complete generated BCD profile");
  check(bytes(xml.parent_path()/(prefix+L"ReAgent.xml.old"))==original,"Original XML preserved as exact backup");
  std::cout<<"PASS native coherent actual XML WIM SDI preparation and pair publication with retained payload holds\n";
}

void cloned_preparation(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  const std::filesystem::path xml=L"R:\\Windows\\System32\\Recovery\\ReAgent.xml";
  const std::filesystem::path wim=L"R:\\Recovery\\WindowsRE\\Winre.wim",sdi=L"R:\\Recovery\\WindowsRE\\boot.sdi";
  check(std::filesystem::exists(xml)&&std::filesystem::exists(wim)&&std::filesystem::exists(sdi),"Actual owned recovery inputs required for cloned preparation");
  for(unsigned n=40;n<=41;++n){
    Guard guard;Fixture f(root,n,prototype);const auto prefix=fresh_transaction(f);
    const auto old_xml=bytes(xml),old_bcd=bytes(f.live);
    WindowsClonedWinRePreparationRequest request{f.request.transaction_id,f.request.target,f.request.directories,f.request.logical,{}};
    request.source.source=f.request.target;request.source.source.disk_number=0;
    request.source.source.model=L"Synthetic source policy";request.source.source.serial_suffix="99999999";
    request.source.source.device_instance_id=L"SYNTHETIC\\SOURCE";request.source.source.is_system_disk=true;
    request.source.enablement=WinReEnablement::enabled;
    request.source.windows_partition_offset=request.directories[1].location.starting_offset;
    request.source.registered_partition_offset=request.directories[2].location.starting_offset;
    request.source.registered_path_kind=WinReRegisteredPathKind::recovery_windows_re;
    {auto unknown=request;unknown.source.enablement=WinReEnablement::unknown;Guard no_io;
      check(!prepare_windows_cloned_winre_metadata(unknown,no_io)&&no_io.calls==0,"Unknown clone source cannot inspect a target");}
    {auto missing=request;missing.source.registered_path_kind=WinReRegisteredPathKind::windows_system32_recovery;
      missing.logical.recovery_directory=L"\\Windows\\System32\\Recovery";
      check(!prepare_windows_cloned_winre_metadata(missing,guard)&&bytes(xml)==old_xml&&bytes(f.live)==old_bcd&&!std::filesystem::exists(f.stage),
          "Missing fixed WIM in fallback placement must stop before a stage or live mutation");}
    std::vector<wchar_t> native(32768U);check(QueryDosDeviceW(L"R:",native.data(),32768U)>0,"Independent exact runtime native name");
    auto logical=request.logical;logical.windows_native_volume=native.data();logical.recovery_native_volume=native.data();
    const auto profile=build_winre_bcd_stage_plan(std::as_bytes(std::span(old_bcd)),logical);
    check(static_cast<bool>(profile),"Independent expected cloned BCD profile");
    auto prepared=prepare_windows_cloned_winre_metadata(request,guard);
    if(!prepared)std::wcerr<<prepared.error().operation<<L" code="<<prepared.error().native_code<<L'\n';
    check(static_cast<bool>(prepared),"Bound clone preparation must collect exact input reviews and retain a coherent native transaction");
    const auto plan=prepared.value().plan;
    check(plan.transaction_id==request.transaction_id&&bytes(xml)==old_xml&&bytes(f.live)==old_bcd&&
        !std::filesystem::exists(f.directory/(prefix+L"BCD.journal")),"Preparation preserves both live files without a journal");
    for(const auto& path:{xml,wim,sdi,f.stage}){UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
      check(!writer&&!DeleteFileW(path.c_str()),"Clone preparation holds all exact inputs and generated files");}
    auto& transaction=*prepared.value().transaction;
    if(n==40U){FailXmlPublication fault(transaction);const auto result=publish_winre_metadata_pair(plan,fault,transaction.record_store(),guard);
      check(result&&result.value().outcome==WinReMetadataOutcome::rolled_back&&result.value().original_pair_verified&&result.value().terminal_record_verified,
          "New clone preparation must support complete durable rollback");
      check(bytes(xml)==old_xml&&bytes(f.live)==old_bcd,"New clone preparation rollback restores original bytes");
    }else{const auto result=publish_winre_metadata_pair(plan,transaction,transaction.record_store(),guard);
      check(result&&result.value().outcome==WinReMetadataOutcome::committed&&result.value().prepared_record_verified&&result.value().replacement_pair_verified&&result.value().terminal_record_verified,
          "New clone preparation must support complete durable commit");
      prepared.value().transaction.reset();
      const auto committed_bcd=bytes(f.live);
      check(validate_prepared_winre_bcd_stage(std::as_bytes(std::span(committed_bcd)),profile.value()).has_value(),"Independent readback of committed cloned BCD profile");
      const auto new_xml=bytes(xml);const auto binding=inspect_winre_xml_binding(std::as_bytes(std::span(new_xml)));
      check(binding&&_wcsicmp(binding.value().recovery_bcd_guid.c_str(),profile.value().binding.recovery_loader_guid.c_str())==0&&
          binding.value().partition_offset==request.directories[2].location.starting_offset,"Independent cloned XML binds the new recovery BCD and target extent");
    }
  }
  std::cout<<"PASS native clone entry fixed reviews policy refusal payload holds durable rollback commit and independent readback\n";
}
void positive(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  Fixture f(root,1U,prototype);const auto original=bytes(f.live);Guard guard;auto result=prepare_windows_winre_bcd_stage(f.request,guard);
  if(!result)std::wcerr<<result.error().operation<<L" code="<<result.error().native_code<<L" message="<<result.error().message<<L'\n';
  check(static_cast<bool>(result),"Native owned BCD stage must prepare and seal successfully");
  check(result.value()->plan().command_tails.size()==18U&&result.value()->plan().resume_loader_guid&&guard.calls>=38U,"Native workflow must check guard around every child and preserve associated resume");
  check(result.value()->stage_path()==f.request.directories[0].volume_name+f.request.directories[0].relative_directory+L"\\"+f.stage.filename().wstring(),"Fixed transaction-derived exact Volume GUID stage path");
  check(result.value()->prior().identity.file_id==f.request.reviewed_bcd.identity.file_id&&result.value()->replacement().identity.file_id!=f.request.reviewed_bcd.identity.file_id,"Stage must be a new object, prior must remain exact");
  check(static_cast<bool>(result.value()->revalidate()),"Returned native context must retain physical and file bindings");
  UniqueHandle foreign(CreateFileW(f.stage.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
  check(!foreign&&!DeleteFileW(f.stage.c_str())&&!MoveFileW(f.directory.c_str(),(f.directory.wstring()+L"-foreign").c_str()),"Sealed file and ancestor holds must refuse competing mutation");
  const auto expected=result.value()->plan().binding;result.value().reset();
  check(bytes(f.live)==original&&validate_winre_bcd_bindings_from_hive(f.stage.wstring(),expected).has_value(),"Independent reopening must prove new graph and unmodified live BCD");
  check(!std::filesystem::exists(f.directory/L"BCD.old"),"Preparation must not publish or retire live BCD");
  std::cout<<"PASS native owned stage create copy signed18commands targetguard seal flush hashes and retained holds\n";
}
void negatives(const std::filesystem::path& root,const WindowsWinReBcdStageRequest& prototype){
  for(unsigned n=2U;n<9U;++n){Fixture f(root,n,prototype);const auto original=bytes(f.live);Guard guard;
    if(n==2U)f.request.target.is_system_disk=true;
    if(n==3U)f.request.directories[0].location.starting_offset+=512U;
    if(n==4U)++f.request.directories[0].volume_serial_number;
    if(n==5U)f.request.reviewed_bcd.sha256[0]^=std::byte{1};
    if(n==6U)guard.reject=true;
    if(n==7U)f.request.directories[0].relative_directory+=L"\\..\\case-7";
    if(n==8U)f.request.transaction_id={};
    check(!prepare_windows_winre_bcd_stage(f.request,guard),"Wrong target/binding/hash/guard/path/transaction must fail closed");
    check(bytes(f.live)==original&&!std::filesystem::exists(f.stage),"Rejected input must not create a stage or mutate prior");
  }
  std::cout<<"PASS native7 invalid target binding hash guard path transaction gates\n";
  {Fixture f(root,9U,prototype);check(CopyFileW((root/L"input.bcd").c_str(),f.stage.c_str(),TRUE)!=FALSE,"Foreign fixed-name stage fixture");const auto foreign=bytes(f.stage);Guard guard;
    check(!prepare_windows_winre_bcd_stage(f.request,guard)&&bytes(f.stage)==foreign,"Existing even matching stage must never be adopted or overwritten");}
  std::cout<<"PASS native existing stage preserved without adoption\n";
  {Fixture f(root,10U,prototype);const auto original=bytes(f.live);Guard guard;DenyTrust trust;Runner runner;
    check(!prepare_windows_winre_bcd_stage(f.request,guard,trust,runner)&&runner.calls==0U&&!std::filesystem::exists(f.stage)&&bytes(f.live)==original,"Trust refusal must precede stage creation and child launch");}
  std::cout<<"PASS native trust failure before creation and child\n";
  {Fixture f(root,11U,prototype);const auto original=bytes(f.live);Guard guard;auto trust=make_windows_authenticode_verifier();Runner runner;runner.fail_on=3U;
    check(!prepare_windows_winre_bcd_stage(f.request,guard,*trust,runner)&&runner.calls==3U&&std::filesystem::exists(f.work/L"BCD")&&!std::filesystem::exists(f.stage)&&bytes(f.live)==original,"Failed child must stop further commands and retain private partial, never publish");}
  std::cout<<"PASS native terminal child failure retains partial and original\n";
  {Fixture f(root,12U,prototype);const auto original=bytes(f.live);Guard guard;auto trust=make_windows_authenticode_verifier();Runner runner;runner.after=[&]{guard.reject=true;};
    check(!prepare_windows_winre_bcd_stage(f.request,guard,*trust,runner)&&runner.calls==1U&&std::filesystem::exists(f.work/L"BCD")&&!std::filesystem::exists(f.stage)&&bytes(f.live)==original,"Guard loss after first real child must prevent next command and publication");}
  std::cout<<"PASS native guard loss after mutation prevents next child\n";
  {Fixture f(root,13U,prototype);const auto original=bytes(f.live);check(CreateHardLinkW((f.directory/L"foreign-link").c_str(),f.live.c_str(),nullptr)!=FALSE,"Synthetic hardlink after review");Guard guard;
    check(!prepare_windows_winre_bcd_stage(f.request,guard)&&!std::filesystem::exists(f.stage)&&bytes(f.live)==original,"Matching reviewed bytes cannot authorize a hardlinked BCD");}
  std::cout<<"PASS native prior hardlink refused before stage creation\n";
}
}
int wmain(){
  wchar_t module[1024]{};if(!GetModuleFileNameW(nullptr,module,1024U))return 2;
  const auto executable=std::filesystem::path(module),root=executable.parent_path();const auto leaf=root.filename().wstring();const std::wstring prefix=L"WinRE-BCD-Stage-";
  if(executable.filename()!=L"tests.exe"||root.parent_path()!=L"R:\\Y-TEC-Test"||!leaf.starts_with(prefix)||leaf.size()!=prefix.size()+32U||leaf.substr(prefix.size()).find_first_not_of(L"0123456789abcdef")!=std::wstring::npos)return 2;
  try{
    UniqueHandle raw_volume(CreateFileW(L"\\\\.\\R:",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(static_cast<bool>(raw_volume),"Scratch independent volume handle");std::array<std::byte,1024U> extent_bytes{};DWORD returned{};
    check(DeviceIoControl(raw_volume.get(),IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,nullptr,0U,extent_bytes.data(),static_cast<DWORD>(extent_bytes.size()),&returned,nullptr)!=FALSE&&returned<=extent_bytes.size(),"Scratch independent volume query");
    const auto decoded=ytec::diskmodel::decode_single_physical_volume_extent(std::span(extent_bytes).first(returned));check(static_cast<bool>(decoded),"Scratch single physical extent");
    const auto extent=ytec::clonecore::Result<BootRepairVolumeLocation>::success({decoded.value().disk_number,decoded.value().offset_bytes,decoded.value().length_bytes,L"NTFS"});
    auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();auto disks=inventory->enumerate();check(static_cast<bool>(disks),"Scratch independent inventory");
    WindowsWinReBcdStageRequest prototype;bool found=false;BcdGptPartitionReference gpt{};
    for(const auto& d:disks.value().disks)if(d.disk_number==extent.value().disk_number){
      check(!d.is_system_disk&&d.offline==false&&d.read_only==false&&d.removable==false&&d.size_bytes==8ULL*1024ULL*1024ULL*1024ULL&&d.serial_suffix=="00000001"&&d.model==L"VMware Virtual SATA Hard Drive","Authorized non-system synthetic 8GiB R only");
      auto id=ytec::diskmodel::make_stable_disk_identity(d,false);check(static_cast<bool>(id),"Stable R target");prototype.target=id.value();GUID disk_guid{};
      check(SUCCEEDED(CLSIDFromString(d.disk_identifier.c_str(),&disk_guid)),"Actual scratch GPT disk GUID");memcpy(gpt.disk_guid.data(),&disk_guid,16U);
      for(const auto& p:d.partitions)if(p.offset_bytes==extent.value().starting_offset&&p.size_bytes==extent.value().extent_length){GUID pg{};check(SUCCEEDED(CLSIDFromString(p.identifier.c_str(),&pg)),"Actual scratch GPT partition GUID");memcpy(gpt.partition_guid.data(),&pg,16U);found=true;}
    }
    check(found,"Unique actual R partition");wchar_t volume[64]{};check(GetVolumeNameForVolumeMountPointW(L"R:\\",volume,64U)!=FALSE,"Actual R Volume GUID");
    UniqueHandle dir(CreateFileW(L"R:\\",FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));FILE_ID_INFO id{};
    check(dir&&GetFileInformationByHandleEx(dir.get(),FileIdInfo,&id,sizeof(id)),"Actual R volume serial");dir.reset();
    const WinReMetadataDirectoryBinding binding{volume,extent.value(),id.VolumeSerialNumber,{}};prototype.directories={binding,binding,binding};
    prototype.logical={.windows_partition=gpt,.recovery_partition=gpt,.new_recovery_guid=L"{f14365ac-1234-4567-89ab-000000000003}",.new_options_guid=L"{f14365ac-1234-4567-89ab-000000000004}"};
    coherent_preparation(root,prototype);recovery_inputs(root,prototype);actual_recovery_inputs(root,prototype);positive(root,prototype);negatives(root,prototype);handoff_publication(root,prototype);handoff_negatives(root,prototype);handoff_rollback(root,prototype);cloned_preparation(root,prototype);return 0;
  }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
