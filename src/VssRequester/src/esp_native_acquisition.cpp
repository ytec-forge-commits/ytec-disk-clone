#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winioctl.h>
#include "esp_native_acquisition.h"
#include "esp_acquisition_memory.h"
#include "esp_captured_bcd.h"
#include "esp_loaded_bcd.h"
#include "esp_native_files.h"
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
#include "esp_native_ntfs.h"
#include "esp_winre_registration.h"
#endif
#include "esp_native_completion.h"
#include "esp_source_observation.h"
#include "ytec/clonecore/fat32_snapshot.h"
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
namespace ytec::vssrequester::detail { class EspNtfsInputs; }
namespace esp_native_acquisition::detail {
using esp_native_io::detail::classify_completion;
using esp_native_io::detail::Completion;
using ytec::vssrequester::detail::EspDiskIdentity;
using ytec::vssrequester::detail::EspPartition;
using ytec::vssrequester::detail::EspSourceObservation;
using ytec::vssrequester::detail::EspBcdTree;
using ytec::vssrequester::detail::EspBcdRegistryHandles;
using ytec::vssrequester::detail::EspLoadedBcdView;
using ytec::vssrequester::detail::EspFileLedger;
using ytec::vssrequester::detail::EspFileViewStage;
using ytec::vssrequester::detail::EspLedgerResult;
using ytec::vssrequester::detail::EspNativeFileResources;
using ytec::vssrequester::detail::EspNtfsSnapshotSet;
namespace ytec_ntfs = ytec::vssrequester::detail;
namespace {
constexpr std::size_t esp_limit = 100U << 20;
constexpr std::size_t esp_chunk = 1U << 20;
constexpr std::size_t max_partitions = 128;
constexpr auto layout_header_size = offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry);
constexpr auto layout_capacity = layout_header_size + max_partitions * sizeof(PARTITION_INFORMATION_EX);

class Block final {
 public:
  Block(std::shared_ptr<esp_memory::Domain> domain, esp_memory::Category category,
        std::size_t size, std::size_t alignment = alignof(std::byte))
      : domain_(std::move(domain)), category_(category), size_(size), alignment_(alignment),
        data_(static_cast<std::byte*>(domain_->resource(category_)->allocate(size_, alignment_))) {}
  ~Block() { domain_->resource(category_)->deallocate(data_, size_, alignment_); }
  Block(const Block&) = delete;
  Block& operator=(const Block&) = delete;
  std::span<std::byte> bytes() noexcept { return {data_, size_}; }

 private:
  std::shared_ptr<esp_memory::Domain> domain_;
  esp_memory::Category category_;
  std::size_t size_;
  std::size_t alignment_;
  std::byte* data_;
};

enum class SlotState {empty,live,closing,closed,uncertain};
struct Slot {HANDLE handle{};SlotState state{};};
struct Bank final {
 std::shared_ptr<esp_memory::Domain> domain;
 // The direct disk/event pair, 12 registry slots and 114 file slots sum to 128.
 std::array<Slot,2> slots{};
 EspBcdRegistryHandles registry;
 EspNativeFileResources files;
 explicit Bank(std::shared_ptr<esp_memory::Domain> d):domain(std::move(d)){}
};
enum class Gate {idle,active,poisoned,parked};
struct Runtime final {
 alignas(std::shared_ptr<Bank>) std::byte storage[sizeof(std::shared_ptr<Bank>)]{};
 std::atomic<Gate> state{Gate::idle};
 bool registered{};std::byte padding[3]{};
 auto& bank()noexcept{return *std::launder(reinterpret_cast<std::shared_ptr<Bank>*>(storage));}
 bool claim()noexcept{auto old=Gate::idle;return state.compare_exchange_strong(old,Gate::active);}
 void attach(const std::shared_ptr<Bank>& b)noexcept{
  ::new(static_cast<void*>(storage))std::shared_ptr<Bank>(b);registered=true;
 }
 void release()noexcept{
  if(registered){std::destroy_at(&bank());registered=false;}state.store(Gate::idle);
 }
};
static_assert(sizeof(Runtime)<=256&&std::is_trivially_destructible_v<Runtime>);
Runtime runtime; // One translation-unit owner; no external reset or native handle adoption.
struct Workspace final {
 OVERLAPPED ov{};
 Block io;
 Workspace(std::shared_ptr<esp_memory::Domain> d,std::size_t n,std::size_t alignment)
     :io(std::move(d),esp_memory::Category::IO,n,alignment){}
 Workspace(const Workspace&)=delete;
};
}
class Frame final {
 Control& control_;
 std::shared_ptr<esp_memory::Domain> domain_;
 std::shared_ptr<Bank> bank_;
 std::shared_ptr<Workspace> workspace_;
 std::shared_ptr<Block> capture_;
 Receipt receipt_{};
 std::size_t fat_files_{};
 std::size_t fat_directories_{};
 std::size_t bcd_bytes_{};
 std::size_t bcd_keys_{};
 std::size_t bcd_values_{};
 std::vector<std::byte> staged_bcd_;
 std::vector<std::byte>* retained_bcd_{};
 EspNtfsEvidence* ntfs_evidence_{};
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
 std::optional<EspNtfsEvidence> staged_ntfs_;
#endif
 DWORD transferred_{};
 HANDLE io_handle_{};
 bool eof_expected_{};
 bool uncompared_log_{};
 bool ntfs_inputs_{};
 bool winre_registration_{};
 bool claimed_{},done_{},active_{};
 std::uint64_t deadline_{};
 void phase(Phase p)noexcept{control_.phase_.store(p);}
 std::uint64_t ordinal()const noexcept{return domain_?domain_->usage().ordinal:0;}
 Record record(Code c,Api a,DWORD error,std::uint32_t slot=0)const noexcept{
  return {c,control_.phase(),a,error,slot,bank_?1ULL:0ULL,ordinal()};
 }
 void fail(Code c,Api a,DWORD error,std::uint32_t slot=0)noexcept{
  if(receipt_.primary.code==Code::none)receipt_.primary=record(c,a,error,slot);
  if(domain_)domain_->revoke();
 }
 void quarantine(std::uint32_t index, Api api, DWORD error) noexcept {
  bank_->slots[index].state=SlotState::uncertain;
  ++receipt_.outstanding;
  if(receipt_.cleanup.code==Code::none)receipt_.cleanup=record(Code::cleanup,api,error,index);
  if(receipt_.primary.code==Code::none)receipt_.primary=receipt_.cleanup;
 }
 [[noreturn]]void park(Api api,DWORD error)noexcept{
  fail(Code::indeterminate,api,error);phase(Phase::indeterminate);
  runtime.state.store(Gate::parked);
  // No return, stack unwind, handle retry, or destruction of the in-flight buffer.
  for(;;)Sleep(1000);
 }
 bool expired()noexcept{
  if(control_.cancelled_.load()){fail(Code::cancelled,Api::none,ERROR_CANCELLED);return true;}
  if(GetTickCount64()>=deadline_){fail(Code::deadline,Api::none,ERROR_TIMEOUT);return true;}
  return false;
 }
 void cancel()noexcept{
  if(!active_||receipt_.cancel_sent)return;
  receipt_.cancel_sent=true;
  if(!CancelIoEx(io_handle_,&workspace_->ov))receipt_.cancel_error=GetLastError();
 }
 void drain()noexcept{
  while(active_){
   if(expired())cancel();
   const DWORD wait=WaitForSingleObject(bank_->slots[1].handle,10);
   if(wait==WAIT_TIMEOUT)continue;
   if(wait!=WAIT_OBJECT_0)park(Api::wait,wait==WAIT_FAILED?GetLastError():ERROR_INVALID_DATA);
   DWORD n=0;
   const BOOL ok=GetOverlappedResult(io_handle_,&workspace_->ov,&n,FALSE);
   const DWORD error=ok?ERROR_SUCCESS:GetLastError();
   // The dedicated event plus the matching operation supplies completion evidence.
   // Unknown/query-invalid outcomes remain parked instead of guessing that I/O ended.
   if(classify_completion(wait,ok,error)!=Completion::terminal)
    park(Api::result,error);
   active_=false;receipt_.terminal=true;transferred_=n;phase(Phase::terminal);
   if(!ok&&!(eof_expected_&&error==ERROR_HANDLE_EOF))fail(Code::read,Api::result,error);
  }
 }

 void finish(bool verified = false, std::span<std::byte> destination = {}) noexcept {
  if(done_||!claimed_)return;
  if(domain_)domain_->revoke();
  if(active_){cancel();drain();}
  if(bank_){
   const auto registry=bank_->registry.cleanup_failure();
   if(registry.outstanding!=0){
    receipt_.outstanding+=registry.outstanding;
    if(receipt_.cleanup.code==Code::none)
     receipt_.cleanup=record(Code::cleanup,Api::registry_close,registry.error,registry.slot+2);
    if(receipt_.primary.code==Code::none)receipt_.primary=receipt_.cleanup;
   }
   const auto files=bank_->files.cleanup_failure();
   if(files.outstanding!=0){
    receipt_.outstanding+=files.outstanding;
    if(receipt_.cleanup.code==Code::none)
     receipt_.cleanup=record(Code::cleanup,Api::file_cleanup,files.error,files.slot+14);
    if(receipt_.primary.code==Code::none)receipt_.primary=receipt_.cleanup;
   }
   for(std::uint32_t i=0;i<2;++i){auto& slot=bank_->slots[i];
    if(slot.state!=SlotState::live)continue;
    slot.state=SlotState::closing;
    ++receipt_.close_calls;
    if(CloseHandle(slot.handle)){slot.state=SlotState::closed;slot.handle=nullptr;}
    else quarantine(i,Api::close,GetLastError());
   }
  }
  receipt_.allocations=ordinal();
  if(verified&&receipt_.primary.code==Code::none&&!expired()){
   if(!destination.empty())
    std::copy_n(capture_->bytes().begin(),destination.size(),destination.begin());
   receipt_.bytes=static_cast<DWORD>(capture_->bytes().size());
   receipt_.ok=true;
  }
  workspace_.reset();
  capture_.reset();
  bank_.reset();
  domain_.reset();
  if(receipt_.outstanding)runtime.state.store(Gate::poisoned);
  else runtime.release();
  done_=true;
  phase(Phase::finished);
 }
 bool begin_io(HANDLE handle,std::uint64_t offset,bool eof_expected=false) noexcept {
  if(expired())return false;
  const auto event=bank_->slots[1].handle;
  // This is reached only before first issue or after the previous read drained.
  if(!ResetEvent(event)){
   const DWORD error=GetLastError();
   fail(Code::read,Api::reset_event,error,1);
   // The operation is terminal, but an invalid event is unsafe to close again.
   if(error==ERROR_INVALID_HANDLE)quarantine(1,Api::reset_event,error);
   return false;
  }
  workspace_->ov={};
  workspace_->ov.hEvent=event;
  workspace_->ov.Offset=static_cast<DWORD>(offset);
  workspace_->ov.OffsetHigh=static_cast<DWORD>(offset>>32);
  transferred_=0;
  io_handle_=handle;
  eof_expected_=eof_expected;
  receipt_.terminal=false;
  active_=true;
  return true;
 }
 bool complete_io(BOOL immediate, DWORD issue_error, Api issuer) noexcept {
  if(immediate){
   const BOOL ok=GetOverlappedResult(io_handle_,&workspace_->ov,&transferred_,FALSE);
   const DWORD error=ok?ERROR_SUCCESS:GetLastError();
   if(classify_completion(WAIT_OBJECT_0,ok,error)!=Completion::terminal)park(Api::result,error);
   active_=false;receipt_.terminal=true;phase(Phase::terminal);
   if(!ok&&!(eof_expected_&&error==ERROR_HANDLE_EOF))fail(Code::read,Api::result,error);
  }else if(issue_error==ERROR_IO_PENDING){
   receipt_.was_pending=true;
   phase(Phase::pending);
   drain();
  }else{
   active_=false;receipt_.terminal=true;phase(Phase::terminal);
   if(!(eof_expected_&&issue_error==ERROR_HANDLE_EOF))fail(Code::read,issuer,issue_error);
  }
  return !expired()&&receipt_.primary.code==Code::none;
 }
 bool read_file(HANDLE file,std::uint64_t offset,std::size_t length,bool eof=false) noexcept {
  const std::size_t request=eof?1:length;
  if(request==0||request>workspace_->io.bytes().size()||request>MAXDWORD){
   fail(Code::read,Api::read_file,ERROR_INVALID_PARAMETER);
   return false;
  }
  if(!begin_io(file,offset,eof))return false;
  const BOOL immediate=ReadFile(file,workspace_->io.bytes().data(),
      static_cast<DWORD>(request),nullptr,&workspace_->ov);
  const DWORD error=immediate?ERROR_SUCCESS:GetLastError();
  if(!complete_io(immediate,error,Api::read_file))return false;
  if(transferred_!=length){
   fail(eof?Code::changed:Code::short_read,Api::result,eof?ERROR_INVALID_DATA:ERROR_HANDLE_EOF);
   return false;
  }
  return true;
 }
 bool read_range(ReadRange range) noexcept {
  return read_file(bank_->slots[0].handle,range.offset,range.length);
 }
 bool query_disk(DWORD request,std::size_t capacity) noexcept {
  if(!begin_io(bank_->slots[0].handle,0))return false;
  const BOOL immediate=DeviceIoControl(bank_->slots[0].handle,request,nullptr,0,
      workspace_->io.bytes().data(),static_cast<DWORD>(capacity),nullptr,&workspace_->ov);
  const DWORD error=immediate?ERROR_SUCCESS:GetLastError();
  return complete_io(immediate,error,Api::device_control);
 }
 template<class T>
 bool query_record(DWORD request,T& record) noexcept {
  if(!query_disk(request,sizeof(record)))return false;
  if(transferred_!=sizeof(record))return refuse_identity();
  std::memcpy(&record,workspace_->io.bytes().data(),sizeof(record));
  return true;
 }
 bool refuse_identity() noexcept {
  fail(Code::identity,Api::device_control,ERROR_INVALID_DATA);
  return false;
 }
 bool verify_disk(const EspSourceObservation* expected) noexcept {
  if(!expected)return true;
  STORAGE_DEVICE_NUMBER device{};
  GET_LENGTH_INFORMATION length{};
  DISK_GEOMETRY geometry{};
  if(!query_record(IOCTL_STORAGE_GET_DEVICE_NUMBER,device)||
     !query_record(IOCTL_DISK_GET_LENGTH_INFO,length)||
     !query_record(IOCTL_DISK_GET_DRIVE_GEOMETRY,geometry)||
     !query_disk(IOCTL_DISK_GET_DRIVE_LAYOUT_EX,layout_capacity))return false;
  if(device.DeviceType!=FILE_DEVICE_DISK||length.Length.QuadPart<=0||
     transferred_<layout_header_size||transferred_>layout_capacity)return refuse_identity();

  const auto raw=workspace_->io.bytes();
  DRIVE_LAYOUT_INFORMATION_EX header{};
  std::memcpy(&header,raw.data(),layout_header_size);
  const auto count=static_cast<std::size_t>(header.PartitionCount);
  if(header.PartitionStyle!=PARTITION_STYLE_GPT||count!=expected->layout.size()||
     count>max_partitions||count>(transferred_-layout_header_size)/sizeof(PARTITION_INFORMATION_EX))
   return refuse_identity();

  std::array<EspPartition,max_partitions> layout{};
  for(std::size_t i=0;i<count;++i){
   PARTITION_INFORMATION_EX entry{};
   std::memcpy(&entry,raw.data()+layout_header_size+i*sizeof(entry),sizeof(entry));
   if(entry.PartitionStyle!=PARTITION_STYLE_GPT||entry.StartingOffset.QuadPart<=0||
      entry.PartitionLength.QuadPart<=0)return refuse_identity();
   layout[i]={
       entry.Gpt.PartitionId,entry.Gpt.PartitionType,entry.PartitionNumber,
       static_cast<std::uint64_t>(entry.StartingOffset.QuadPart),
       static_cast<std::uint64_t>(entry.PartitionLength.QuadPart),entry.Gpt.Attributes};
  }
  const EspDiskIdentity wanted{expected->esp.disk_number,expected->disk_id,
      expected->disk_length,expected->logical_sector};
  const EspDiskIdentity actual{device.DeviceNumber,header.Gpt.DiskId,
      static_cast<std::uint64_t>(length.Length.QuadPart),geometry.BytesPerSector};
  if(!matches_bound_esp_disk(wanted,expected->layout,actual,std::span(layout).first(count)))
   return refuse_identity();
  return true;
 }
 bool capture_pass(std::span<const ReadRange> ranges, bool compare,
                   std::size_t& completed) noexcept {
  auto remaining=capture_->bytes();
  for(const auto range:ranges){
   if(!read_range(range))return false;
   auto previous=remaining.first(range.length);
   const auto sample=workspace_->io.bytes().first(range.length);
   control_.completed_reads_.store(++completed);
   if(compare){
    if(!std::equal(sample.begin(),sample.end(),previous.begin())){
     fail(Code::changed,Api::none,ERROR_INVALID_DATA);
     return false;
    }
   }else{
    std::copy(sample.begin(),sample.end(),previous.begin());
   }
   remaining=remaining.subspan(range.length);
  }
  return true;
 }
 static bool active_checkpoint(void* state) noexcept {
  return !static_cast<Frame*>(state)->expired();
 }
 bool collect_loaded_bcd(std::wstring_view alias, EspLoadedBcdView& view) {
  const DWORD status=read_loaded_esp_bcd(alias,bank_->registry,view,active_checkpoint,this);
  if(status==ERROR_SUCCESS)return true;
  fail(Code::invalid_bcd,Api::registry_read,status);
  return false;
 }
 static bool read_native_file(void* state,HANDLE file,std::uint64_t offset,
                              std::size_t length,bool eof) noexcept {
  return static_cast<Frame*>(state)->read_file(file,offset,length,eof);
 }
 bool collect_files(const EspSourceObservation& expected,std::wstring_view alias,
                    EspFileLedger& ledger,bool second) {
  EspFileViewStage stage=EspFileViewStage::unstarted;
  const auto status=collect_esp_file_view(alias,expected.volume_serial,ledger,second,bank_->files,
      *domain_->resource(esp_memory::Category::Ledger),workspace_->io.bytes(),
      read_native_file,active_checkpoint,this,stage);
  if(status==ERROR_SUCCESS)return true;
  fail(Code::invalid_ledger,Api::file_observation,status,
      static_cast<std::uint32_t>(stage)+(second?100U:0U)+
      1000U*static_cast<std::uint32_t>(ledger.first_issue()));
  return false;
 }
 bool verify_fat_and_bcd(const EspSourceObservation& expected, std::wstring_view alias,
                         const EspLoadedBcdView& before,EspFileLedger& ledger,
                         const ytec_ntfs::EspNtfsInputs* ntfs) {
  struct Context {
    Frame& frame;
    ytec::vssrequester::detail::EspCapturedBcd bcd;
    std::span<const std::byte> held_esp;
    EspFileLedger& ledger;
    std::size_t files{};
    std::size_t directories{};
    bool bcd_refused{};
    bool ledger_refused{};
    bool active() noexcept { return !frame.expired(); }
    static bool checkpoint(void* state) noexcept {
      return static_cast<Context*>(state)->active();
    }
  } context{*this,ytec::vssrequester::detail::EspCapturedBcd(
      *domain_->resource(esp_memory::Category::Bcd)),capture_->bytes(),ledger};
  const auto inspect=[](void* state,const ytec::clonecore::Fat32SnapshotNodeView& node) {
   auto& counters=*static_cast<Context*>(state);
   if(node.directory)++counters.directories;
   else ++counters.files;
   counters.ledger_refused=!counters.ledger.bind(node);
   if(counters.ledger_refused)return false;
   counters.bcd_refused=!counters.bcd.observe(node,counters.held_esp,Context::checkpoint,state);
   return !counters.bcd_refused;
  };
  if(!ytec::clonecore::visit_fat32_snapshot(context.held_esp,expected.logical_sector,
      *domain_->resource(esp_memory::Category::Fat),inspect,&context,Context::checkpoint)) {
   if(domain_->revoked())fail(Code::allocation,Api::allocate,ERROR_NOT_ENOUGH_MEMORY);
   else if(context.ledger_refused)fail(Code::invalid_ledger,Api::file_observation,
       ERROR_INVALID_DATA,static_cast<std::uint32_t>(EspFileViewStage::fat_binding));
   else fail(context.bcd_refused?Code::invalid_bcd:Code::invalid_fat,Api::none,ERROR_INVALID_DATA);
   return false;
  }
  auto& bcd_memory=*domain_->resource(esp_memory::Category::Bcd);
  EspBcdTree disk(bcd_memory);
  if(context.bcd.bytes().empty()||
     !parse_esp_bcd_hive(context.bcd.bytes(),disk,active_checkpoint,this)) {
   fail(Code::invalid_bcd,Api::none,ERROR_INVALID_DATA);
   return false;
  }
  EspLoadedBcdView after(bcd_memory);
  if(!collect_loaded_bcd(alias,after))return false;
  if(!equal_esp_bcd_observations(before,disk,after,active_checkpoint,this)) {
   fail(Code::invalid_bcd,Api::none,ERROR_INVALID_DATA);
   return false;
  }
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
  if (ntfs) {
   const auto expected_registration=ntfs->registration();
   if (!expected_registration || !ytec_ntfs::verify_esp_winre_registration(
       disk,*expected_registration,active_checkpoint,this)) {
    fail(Code::invalid_bcd,Api::none,ERROR_INVALID_DATA);
    return false;
   }
   winre_registration_=true;
  }
#else
  static_cast<void>(ntfs);
#endif
  if(!collect_files(expected,alias,ledger,true))return false;
  const auto result=ledger.finish(true,true);
  if(result==EspLedgerResult::refused){
   fail(Code::invalid_ledger,Api::file_observation,ERROR_INVALID_DATA,
       static_cast<std::uint32_t>(EspFileViewStage::completion));
   return false;
  }
  if(result==EspLedgerResult::diagnostic_uncompared_log){
#ifndef YTEC_VSS_ESP_ALLOW_LOCKED_LOG_DIAGNOSTIC
   fail(Code::uncompared_log,Api::file_observation,ERROR_SHARING_VIOLATION);
   return false;
#else
   uncompared_log_=true;
#endif
  }
  fat_files_=context.files;
  fat_directories_=context.directories;
  bcd_bytes_=context.bcd.bytes().size();
  bcd_keys_=disk.key_count();
  bcd_values_=disk.value_count();
  if(retained_bcd_)
   staged_bcd_.assign(context.bcd.bytes().begin(),context.bcd.bytes().end());
  return true;
 }
public:
 explicit Frame(Control& control):control_(control){}
 Frame(const Frame&)=delete;
 Frame& operator=(const Frame&)=delete;
 ~Frame(){finish();}
 AcquisitionReceipt run(const wchar_t* path,std::span<const ReadRange> ranges,
     std::span<std::byte> destination,std::uint32_t timeout,std::size_t fault,
     CaptureMode mode,std::size_t capture_size,const EspSourceObservation* expected=nullptr,
     std::wstring_view source_alias={},const EspNtfsSnapshotSet* ntfs=nullptr,
     std::vector<std::byte>* retained_bcd=nullptr,
     EspNtfsEvidence* ntfs_evidence=nullptr) noexcept {
  retained_bcd_=retained_bcd;
  ntfs_evidence_=ntfs_evidence;
  if(!runtime.claim()){
   receipt_.primary=record(Code::busy,Api::none,ERROR_BUSY);
   return {receipt_,0};
  }
  claimed_=true;
  control_.completed_reads_.store(0);
  phase(Phase::opening);
  const auto now=GetTickCount64();
  std::size_t remaining=capture_size;
  std::size_t maximum=0;
  bool valid=path&&!ranges.empty()&&remaining&&remaining<=esp_limit&&
      timeout<=120000&&now<=UINT64_MAX-timeout&&
      (!expected||destination.empty()||destination.size()==capture_size)&&
      (!ntfs_evidence_||ntfs)&&
      (mode==CaptureMode::single_pass||mode==CaptureMode::compare_second_pass);
#ifndef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
  valid=valid&&ntfs==nullptr;
#endif
  if(valid){
   for(const auto range:ranges){
    if(!range.length||range.length>(4ULL<<20)||range.length>remaining||
       range.offset>UINT64_MAX-range.length){
     valid=false;
     break;
    }
    remaining-=range.length;
    maximum=(std::max)(maximum,range.length);
   }
  }
  if(!valid||remaining){
   fail(Code::admission,Api::none,ERROR_INVALID_PARAMETER);
   finish();
   return {receipt_,0};
  }
  deadline_=now+timeout;
  if(expired()){finish();return {receipt_,0};}
  std::size_t completed=0;
  bool verified=false;
  try {
   domain_=esp_memory::Domain::create({},std::pmr::new_delete_resource(),fault,256);
   bank_=esp_memory::control<Bank>(domain_,domain_);runtime.attach(bank_);
   const DWORD sharing=FILE_SHARE_READ|FILE_SHARE_WRITE|(expected?0:FILE_SHARE_DELETE);
   const HANDLE file=CreateFileW(path,GENERIC_READ,sharing,
       nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
   if(file==INVALID_HANDLE_VALUE){
    fail(Code::open,Api::create_file,GetLastError());
   }else{
    bank_->slots[0]={file,SlotState::live};
    const auto scratch_size=expected?(std::max)(maximum,layout_capacity):maximum;
    constexpr std::size_t disk_buffer_alignment=4096;
    workspace_=esp_memory::control<Workspace>(domain_,domain_,scratch_size,
        expected?disk_buffer_alignment:alignof(std::byte));
    capture_=esp_memory::control<Block>(domain_,domain_,esp_memory::Category::Raw,capture_size);
    const HANDLE event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!event)fail(Code::open,Api::create_event,GetLastError(),1);
    else {
     bank_->slots[1]={event,SlotState::live};
     if(expected) {
      EspLoadedBcdView before(*domain_->resource(esp_memory::Category::Bcd));
      EspFileLedger ledger(*domain_->resource(esp_memory::Category::Ledger),capture_->bytes());
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
      using ytec::vssrequester::detail::EspNtfsInputs;
      using ytec::vssrequester::detail::EspNtfsStage;
      std::shared_ptr<EspNtfsInputs> held_ntfs;
      if (ntfs && verify_disk(expected)) {
       held_ntfs=esp_memory::control<EspNtfsInputs>(domain_,bank_->files,domain_,*expected,*ntfs,
           workspace_->io.bytes(),read_native_file,active_checkpoint,this);
       const auto status=held_ntfs->acquire();
       if (status!=ERROR_SUCCESS)
        fail(Code::invalid_ntfs,Api::file_observation,status,static_cast<std::uint32_t>(held_ntfs->stage()));
      }
#endif
      verified=receipt_.primary.code==Code::none&&verify_disk(expected)&&collect_loaded_bcd(source_alias,before)&&
          collect_files(*expected,source_alias,ledger,false)&&
          capture_pass(ranges,false,completed)&&verify_disk(expected)&&
          capture_pass(ranges,true,completed)&&verify_disk(expected)&&
          verify_fat_and_bcd(*expected,source_alias,before,ledger,
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
              held_ntfs.get()
#else
              nullptr
#endif
          )&&verify_disk(expected);
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
      if (verified && held_ntfs) {
       const auto status=held_ntfs->revalidate();
       ntfs_inputs_=status==ERROR_SUCCESS;
       if (!ntfs_inputs_)
        fail(Code::invalid_ntfs,Api::file_observation,status,static_cast<std::uint32_t>(EspNtfsStage::final_check));
       verified=ntfs_inputs_;
       if (verified && ntfs_evidence_) {
        staged_ntfs_=held_ntfs->evidence();
        if (!staged_ntfs_) {
         fail(Code::invalid_ntfs,Api::file_observation,ERROR_INVALID_DATA,
             static_cast<std::uint32_t>(EspNtfsStage::final_check));
         verified=false;
        }
       }
      }
#endif
     } else {
      verified=capture_pass(ranges,false,completed)&&
          (mode==CaptureMode::single_pass||capture_pass(ranges,true,completed));
     }
    }
   }
  }catch(const esp_memory::Failure& e){
   const bool busy=e.error==esp_memory::Error::busy;
   fail(busy?Code::busy:Code::allocation,Api::allocate,busy?ERROR_BUSY:ERROR_NOT_ENOUGH_MEMORY);
  }catch(...){fail(Code::allocation,Api::allocate,ERROR_NOT_ENOUGH_MEMORY);}
  finish(verified,destination);
  if(receipt_.ok&&retained_bcd_)retained_bcd_->swap(staged_bcd_);
#ifdef YTEC_VSS_ESP_NTFS_DIAGNOSTIC
  if(receipt_.ok&&ntfs_evidence_&&staged_ntfs_) *ntfs_evidence_=*staged_ntfs_;
#endif
  return {receipt_,completed,receipt_.ok?fat_files_:0,receipt_.ok?fat_directories_:0,
      receipt_.ok?bcd_bytes_:0,receipt_.ok?bcd_keys_:0,receipt_.ok?bcd_values_:0,
      receipt_.ok&&uncompared_log_,receipt_.ok&&ntfs_inputs_,
      receipt_.ok&&winre_registration_};
 }
};
}
namespace esp_native_acquisition {
AcquisitionReceipt read_acquisition(const wchar_t* path,std::span<const ReadRange> ranges,
    std::span<std::byte> destination,Control& control,std::uint32_t timeout,std::size_t fault,
    CaptureMode mode) noexcept {
 detail::Frame frame(control);
 return frame.run(path,ranges,destination,timeout,fault,mode,destination.size());
}

Receipt read_exact(const wchar_t* path,std::uint64_t offset,std::span<std::byte> destination,
    Control& control,std::uint32_t timeout,std::size_t fault) noexcept {
 const ReadRange range{offset,destination.size()};
 return read_acquisition(path,std::span(&range,1),destination,control,timeout,fault).io;
}

static AcquisitionReceipt read_bound_esp_impl(
    const ytec::vssrequester::detail::EspSourceObservation& expected,
    std::span<std::byte> destination, Control& control, std::wstring_view source_alias,
    const ytec::vssrequester::detail::EspNtfsSnapshotSet* ntfs,
    bool export_capture,std::vector<std::byte>* retained_bcd,
    EspNtfsEvidence* ntfs_evidence) noexcept {
  using namespace detail;
  const auto& esp=expected.esp.partition;
  if(esp.length>esp_limit||(export_capture&&destination.size()!=esp.length)||
      (!export_capture&&(retained_bcd||ntfs_evidence))||(ntfs_evidence&&!ntfs)||
      source_alias.empty()||expected.layout.size()>max_partitions||
      !matches_esp_source(expected.esp,expected.volumes,expected.esp.disk_number,
          expected.disk_id,expected.disk_length,expected.logical_sector,expected.layout)) {
    return {.io={.primary={Code::admission,Phase::idle,Api::none,ERROR_INVALID_DATA}}};
  }
  try {
    std::array<ReadRange,esp_limit/esp_chunk> ranges{};
    std::size_t used=0;
    const auto size=static_cast<std::size_t>(esp.length);
    for(std::size_t offset=0;offset<size;offset+=esp_chunk)
      ranges[used++]={esp.offset+offset,(std::min)(esp_chunk,size-offset)};
    const auto path=L"\\\\.\\PhysicalDrive"+std::to_wstring(expected.esp.disk_number);
    Frame frame(control);
    return frame.run(path.c_str(),std::span(ranges).first(used),destination,120000,0,
        CaptureMode::compare_second_pass,size,&expected,source_alias,ntfs,
        retained_bcd,ntfs_evidence);
  } catch (...) {
    return {.io={.primary={Code::allocation,Phase::idle,Api::allocate,ERROR_NOT_ENOUGH_MEMORY}}};
  }
}
AcquisitionReceipt read_bound_esp(
    const ytec::vssrequester::detail::EspSourceObservation& expected,
    Control& control, std::wstring_view source_alias,
    const ytec::vssrequester::detail::EspNtfsSnapshotSet* ntfs) noexcept {
  return read_bound_esp_impl(expected,{},control,source_alias,ntfs,false,nullptr,nullptr);
}
AcquisitionReceipt read_bound_esp_into(
    const ytec::vssrequester::detail::EspSourceObservation& expected,
    std::span<std::byte> destination,Control& control,std::wstring_view source_alias,
    const ytec::vssrequester::detail::EspNtfsSnapshotSet* ntfs,
    std::vector<std::byte>* retained_bcd,EspNtfsEvidence* ntfs_evidence) noexcept {
  return read_bound_esp_impl(expected,destination,control,source_alias,ntfs,true,
      retained_bcd,ntfs_evidence);
}
}
