// Explicit destructive acceptance on a new synthetic virtual disk only.
// Never register this executable with CTest or run it on the development host.
#include "ytec/windowsapp/online_image_restore_resume.h"
#include "ytec/windowsapp/resume_slot_product.h"
#include "ytec/operationcore/windows_resume_slot_platform.h"
#include "ytec/clonecore/mbr.h"
#include "ytec/imageformat/partition_snapshot.h"
#include "ytec/imageformat/tsumugi_image_service.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace ytec;
constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
constexpr std::uint64_t kSourceBytes = 64U * kMiB;
constexpr std::uint64_t kTargetBytes = 128U * kMiB;
constexpr std::uint64_t kPayloadOffset = 2U * kMiB;
constexpr std::uint64_t kPayloadBytes = 32U * kMiB;
constexpr std::uint32_t kChunkBytes = 4U * 1024U * 1024U;
constexpr wchar_t kImageDirectory[] = L"P:\\Y-TEC-Restore-Resume-Acceptance-v3";
constexpr wchar_t kImagePath[] = L"P:\\Y-TEC-Restore-Resume-Acceptance-v3\\synthetic.tsumugi";

void require(const bool value, const char* stage) {
  if (!value) { throw std::runtime_error(stage); }
}
template <typename T> T take(clonecore::Result<T> result, const char* stage) {
  if (!result) {
    std::cerr << "native failure at " << stage << ": " << result.error().native_code << '\n';
    throw std::runtime_error(stage);
  }
  return result.take_value();
}
imageformat::Sha256Digest fixture_digest(const std::byte seed) {
  imageformat::Sha256Digest digest{}; digest[0] = seed; return digest;
}
template <typename T> void write_little(std::vector<std::byte>& bytes, std::size_t offset, T value) {
  std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

class SyntheticSource final : public imageformat::ITsumugiImageSourceSession {
 public:
  SyntheticSource() : bytes_(static_cast<std::size_t>(kSourceBytes), std::byte{}) {
    write_little(bytes_, 440U, std::uint32_t{0x13572468U});
    bytes_[450U] = std::byte{0x07};
    write_little(bytes_, 454U, static_cast<std::uint32_t>(kPayloadOffset / 512U));
    write_little(bytes_, 458U, static_cast<std::uint32_t>(kPayloadBytes / 512U));
    bytes_[510U] = std::byte{0x55}; bytes_[511U] = std::byte{0xaa};
    for (std::uint64_t index = kPayloadOffset; index < kPayloadOffset + kPayloadBytes; ++index) {
      bytes_[static_cast<std::size_t>(index)] = static_cast<std::byte>((index * 17U + 31U) & 0xffU);
    }
  }
  std::uint64_t size_bytes() const noexcept override { return kSourceBytes; }
  std::uint32_t logical_sector_size() const noexcept override { return 512U; }
  imageformat::Sha256Digest source_model_hash() const noexcept override { return fixture_digest(std::byte{0x21}); }
  imageformat::Sha256Digest source_serial_hash() const noexcept override { return fixture_digest(std::byte{0x34}); }
  imageformat::Sha256Digest source_state_hash() const noexcept override { return fixture_digest(std::byte{0x55}); }
  clonecore::Result<std::vector<std::byte>> read(std::uint64_t offset, std::size_t length) const override {
    if (offset > bytes_.size() || length > bytes_.size() - offset) {
      return clonecore::Result<std::vector<std::byte>>::failure({.code=clonecore::ErrorCode::invalid_argument,
        .native_code=ERROR_INVALID_PARAMETER,.operation=L"Synthetic source range",.message=L"Out of range"});
    }
    const auto first = bytes_.begin() + static_cast<std::ptrdiff_t>(offset);
    return clonecore::Result<std::vector<std::byte>>::success({first, first + static_cast<std::ptrdiff_t>(length)});
  }
 private:
  std::vector<std::byte> bytes_;
};

void create_fixture_image() {
  require(CreateDirectoryW(kImageDirectory, nullptr) != FALSE, "fresh owned image directory");
  SyntheticSource source;
  imageformat::TsumugiManifest manifest{
    .mode=imageformat::TsumugiManifestMode::exact,
    .partition_style=imageformat::TsumugiManifestPartitionStyle::mbr,
    .source_disk_size=kSourceBytes,.logical_sector_size=512U,.physical_sector_size=4096U,
    .source_model_hash=source.source_model_hash(),.source_serial_hash=source.source_serial_hash(),
    .source_state_hash=source.source_state_hash(),.created_utc="2026-10-13T00:00:00Z",.app_version="2.0.0",
    .partition_snapshot=take(imageformat::capture_partition_snapshot_v1(source,imageformat::PartitionTableStyle::mbr),"source snapshot")};
  imageformat::TsumugiManifestPartition partition{
    .source_table_index=1U,.source_partition_number=1U,
    .role=imageformat::TsumugiManifestPartitionRole::data,.file_system=imageformat::TsumugiManifestFileSystem::ntfs,
    .flags=imageformat::TsumugiManifestPartitionFlags::selected,.source_offset=kPayloadOffset,.source_size=kPayloadBytes,
    .used_bytes=kPayloadBytes,.minimum_target_bytes=kPayloadBytes,.planned_target_bytes=kPayloadBytes,
    .payload_logical_offset=kPayloadOffset,.payload_logical_length=kPayloadBytes};
  partition.type_id[0]=std::byte{0x07}; manifest.partitions.push_back(std::move(partition));
  imageformat::TsumugiImageCreateRequest request{
    .final_path=kImagePath,.storage_file_system=imageformat::TsumugiImageStorageFileSystem::ntfs,
    .manifest=std::move(manifest),.compression=imageformat::ImageCompression::none,.chunk_size=imageformat::kImageChunkSize16MiB,
    .verification_block_bytes=kChunkBytes,.source_session=&source};
  for (std::uint64_t offset=kPayloadOffset;offset<kPayloadOffset+kPayloadBytes;offset+=kChunkBytes) {
    request.chunks.push_back({.logical_offset=offset,.logical_length=kChunkBytes,.source_offset=offset,.source=&source});
  }
  auto created=take(imageformat::create_tsumugi_image_v1(request),"complete synthetic image creation");
  require(created.complete_verification_passed && created.stream.committed,"image creation gates");
}

diskmodel::DiskInfo selected_synthetic_target(const bool new_target) {
  std::vector<wchar_t> module(32768U);
  const DWORD length=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
  require(length!=0U && length<module.size(),"actual executable path");
  require(take(diskmodel::query_single_disk_number_for_local_path(std::wstring(module.data(),length)),"actual checkpoint disk")==0U &&
    take(diskmodel::query_single_disk_number_for_local_path(L"P:\\synthetic-location-probe.tsumugi"),"actual image disk")==1U,
    "actual C checkpoint and P image physical placement");
  auto inventory=diskmodel::make_windows_disk_inventory_provider();require(inventory != nullptr,"inventory factory");
  auto report=take(inventory->enumerate(),"inventory");
  require(report.issues.empty() && report.disks.size()==3U,"exact synthetic disk topology");
  const auto system=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& disk){
    return disk.disk_number==0U && disk.size_bytes==80U*1024U*kMiB && disk.is_system_disk;});
  const auto pagefile=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& disk){
    return disk.disk_number==1U && disk.size_bytes==4U*1024U*kMiB;});
  const auto target=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& disk){
    return disk.disk_number==2U && disk.size_bytes==kTargetBytes && disk.logical_sector_size==512U &&
      disk.bus_type==L"SATA" && !disk.is_system_disk && disk.read_only==false && disk.removable==false;});
  require(system!=report.disks.end() && pagefile!=report.disks.end() && target!=report.disks.end(),"exact synthetic disk roles");
  if (new_target) {require(target->partition_style==diskmodel::PartitionStyle::raw && target->partitions.empty(),"fresh RAW target only");}
  return *target;
}

std::optional<operationcore::ResumeSlotRecord> inspect_fixed_record() {
  auto storage=take(windowsapp::make_online_restore_resume_windows_storage_platform_v1(),"native storage factory");
  auto platform=take(operationcore::make_current_executable_windows_resume_slot_platform(storage.storage.prove_data_backing),"fixed slot factory");
  operationcore::SingleResumeSlot slot(*platform);
  return take(slot.inspect(),"fixed record inspect");
}

void verify_all_payload_and_layout(const clonecore::StableDiskIdentity& identity) {
  auto opened=take(diskmodel::open_verified_read_only_physical_disk_with_windows_apis(identity),"final read-only target");
  require(opened.observed.observed.offline==true,"independent final target offline state");
  auto digest=take(imageformat::sha256_from_reader(kPayloadBytes,kChunkBytes,[&](std::uint64_t offset,std::size_t length){
    return opened.reader->read(kPayloadOffset+offset,length);}),"final independent payload hash");
  constexpr char hex[]="0123456789abcdef";std::string actual;
  for (auto byte:digest) {const auto value=std::to_integer<unsigned int>(byte);actual.push_back(hex[value>>4U]);actual.push_back(hex[value&15U]);}
  // Independently derived with Python hashlib over the declared 32MiB fixture.
  require(actual=="2330ec4aae3b0911c12af996594ad49c364f6de340e9cd83f5cb626f188aa3f7","independent literal payload SHA256");
  auto mbr=take(clonecore::parse_mbr(*opened.reader),"final published MBR");
  require(mbr.partitions.size()==1U && mbr.partitions[0].type==0x07U && !mbr.partitions[0].active &&
    mbr.partitions[0].first_lba==4096U && mbr.partitions[0].sector_count==65536U &&
    mbr.disk_signature!=0U && mbr.disk_signature!=0x13572468U,"independent final MBR layout");
}

int acceptance(const bool resume,const bool prepare_ui=false) {
  auto host=take(windowsapp::observe_online_restore_resume_windows_host_storage_v1(),"actual native host");
  require(host.administrator && host.protected_storage.size()==2U,"OS and pagefile protected");
  auto disk=selected_synthetic_target(!resume);
  auto identity=take(diskmodel::make_stable_disk_identity(disk,false),"stable selected target");
  auto existing=inspect_fixed_record();
  if (resume) {
    require(existing && existing->checkpoint.checkpoint.environment==operationcore::OperationEnvironment::windows &&
      existing->checkpoint.checkpoint.verified_work_bytes==8U*kMiB && existing->checkpoint.checkpoint.verified_chunk_count==2U &&
      existing->checkpoint.checkpoint.target && existing->checkpoint.checkpoint.preparation_evidence,"durable two-chunk checkpoint");
    auto matching=clonecore::validate_stable_identity(*existing->checkpoint.checkpoint.target,identity,L"Synthetic durable target");
    require(matching.has_value(),"stable durable target selection");
  } else {require(!existing,"initial slot empty");if(!prepare_ui){create_fixture_image();}}
  imageformat::TsumugiImageVerifyRequest image{.image_path=kImagePath,.storage_file_system=imageformat::TsumugiImageStorageFileSystem::ntfs,
    .verification_block_bytes=kChunkBytes};
  auto verified=take(imageformat::verify_tsumugi_image_v1(image),"complete image review");
  if(prepare_ui) {
    require(verified.manifest.mode==imageformat::TsumugiManifestMode::exact &&
      verified.manifest.source_disk_size==kSourceBytes && verified.manifest.logical_sector_size==512U &&
      verified.manifest.partitions.size()==1U && verified.manifest.partitions[0].source_offset==kPayloadOffset &&
      verified.manifest.partitions[0].source_size==kPayloadBytes && verified.container.records.size()==8U,
      "existing owned synthetic fixture geometry");
    std::vector<std::byte> expected(kChunkBytes);
    for(std::size_t index=0;index<expected.size();++index){expected[index]=static_cast<std::byte>((index*17U+31U)&0xffU);}
    const auto hash=take(imageformat::sha256(expected),"synthetic expected chunk hash");
    for(std::size_t index=0;index<verified.container.records.size();++index){const auto& chunk=verified.container.records[index];
      require(chunk.logical_offset==kPayloadOffset+index*kChunkBytes && chunk.logical_length==kChunkBytes &&
        chunk.plaintext_hash==hash,"existing synthetic fixture payload before first write");}
  }
  auto layout=resume ? existing->checkpoint.checkpoint.preparation_evidence->initial_layout_hash :
    take(imageformat::hash_tsumugi_physical_restore_target_layout_v1(disk),"initial target layout");
  windowsapp::OnlineImageRestoreRequest request{
    .image=image,.expected_image_global_hash=verified.container.global_hash,.expected_source_state_hash=verified.manifest.source_state_hash,
    .expected_target=identity,.expected_target_layout_hash=layout,.confirmation={.first_step_acknowledged=true,.typed_token=L"OK"},.administrator=true};
  windowsapp::OnlineImageRestoreResumeCommand command;
  command.action=resume ? restoreresume::DirectImageRestoreResumeAction::resume_existing : restoreresume::DirectImageRestoreResumeAction::start_new;
  if (resume) {command.reviewed_existing_slot=take(operationcore::make_resume_slot_binding(*existing),"reviewed exact slot binding");}
  else {command.new_operation_id=take(windowsapp::make_windows_resume_slot_admission_operation_id_with_windows_apis(),"new operation ID");
    request.callbacks.safe_boundary=[](const clonecore::DiskOperationSafeBoundary& boundary){
      return boundary.stage==clonecore::DiskOperationStage::copying_data && boundary.kind==clonecore::DiskOperationSafeBoundaryKind::verified_chunk &&
        boundary.completed_units>=2U ? clonecore::DiskOperationControlDecision::cancel_operation : clonecore::DiskOperationControlDecision::continue_operation;};}
  auto result=windowsapp::execute_online_image_restore_resume_with_windows_apis_v1(request,command);
  if (!resume) {
    if (result || result.error().code!=clonecore::ErrorCode::cancelled) {
      if (!result) {std::cerr<<"unexpected start native code "<<result.error().native_code<<'\n';}
      throw std::runtime_error("expected durable cancellation");
    }
    auto retained=inspect_fixed_record();require(retained && retained->checkpoint.checkpoint.verified_work_bytes==8U*kMiB &&
      retained->checkpoint.checkpoint.verified_chunk_count==2U && retained->checkpoint.checkpoint.phase==operationcore::CheckpointPhase::prepared,
      "durable verified prefix retained");
    auto target=take(diskmodel::open_verified_read_only_physical_disk_with_windows_apis(identity),"cancelled read-only target");
    auto first=take(target.reader->read(0U,512U),"withheld MBR readback");
    require(std::all_of(first.begin(),first.end(),[](std::byte b){return b==std::byte{};}),"MBR withheld on cancellation");
    auto prefix=take(target.reader->read(kPayloadOffset,static_cast<std::size_t>(8U*kMiB)),"verified prefix readback");
    for (std::size_t index=0;index<prefix.size();++index) {
      require(prefix[index]==static_cast<std::byte>((index*17U+31U)&0xffU),"cancelled target prefix contents");
    }
    std::cout<<"{\"result\":\"PASS\",\"stage\":\"interrupted\",\"process_id\":"<<GetCurrentProcessId()<<",\"verified_bytes\":8388608,\"verified_chunks\":2,\"checkpoint_retained\":true,\"layout_withheld\":true}\n";
    return 0;
  }
  auto completed=take(std::move(result),"native resumed transfer");
  require(completed.kind==restoreresume::DirectImageRestoreResumeOutcomeKind::completed && completed.transfer && !completed.partial_loss && !completed.rescue_mode,
    "normal completed native outcome");
  const auto& report=*completed.transfer;
  require(report.resumed_verified_logical_bytes==8U*kMiB && report.resumed_verified_chunk_count==2U &&
    report.final_verified_logical_bytes==kPayloadBytes && report.final_verified_chunk_count==8U &&
    report.full_image_reverified_on_same_handle_before_first_write && report.target_and_incomplete_layout_reidentified_before_first_write &&
    report.verified_prefix_was_not_rewritten && report.every_new_chunk_flushed_and_read_back && report.final_layout_committed && report.target_left_offline,
    "native resume report gates");
  require(!inspect_fixed_record(),"completed checkpoint cleanup");
  verify_all_payload_and_layout(identity);
  std::cout<<"{\"result\":\"PASS\",\"stage\":\"resumed\",\"process_id\":"<<GetCurrentProcessId()<<",\"resumed_bytes\":8388608,\"final_bytes\":33554432,\"verified_chunks\":8,\"independent_payload_hash\":true,\"independent_mbr_layout\":true,\"checkpoint_cleared\":true,\"target_left_offline\":true}\n";
  return 0;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
  std::array<wchar_t,MAX_COMPUTERNAME_LENGTH+1U> computer{};DWORD length=static_cast<DWORD>(computer.size());
  if (!GetComputerNameW(computer.data(),&length) || std::wstring_view(computer.data(),length)!=L"YTDCLONE-W10" || argc!=2 ||
      (std::wstring_view(argv[1])!=L"start" && std::wstring_view(argv[1])!=L"resume" &&
       std::wstring_view(argv[1])!=L"prepare-ui" && std::wstring_view(argv[1])!=L"verify-ui")) {
    std::cerr<<"Authorized synthetic VM with explicit start/resume only\n";return 2;
  }
  try {
    if(std::wstring_view(argv[1])==L"verify-ui") {
      auto host=take(windowsapp::observe_online_restore_resume_windows_host_storage_v1(),"actual verifier host");
      require(host.administrator && host.protected_storage.size()==2U,"actual verifier protection");
      auto disk=selected_synthetic_target(false);
      auto identity=take(diskmodel::make_stable_disk_identity(disk,false),"verifier stable target");
      require(!inspect_fixed_record(),"GUI completed checkpoint cleanup");
      verify_all_payload_and_layout(identity);
      std::cout<<"{\"result\":\"PASS\",\"stage\":\"gui-verified\",\"process_id\":"<<GetCurrentProcessId()
        <<",\"independent_payload_hash\":true,\"independent_mbr_layout\":true,\"checkpoint_cleared\":true,\"target_left_offline\":true}\n";
      return 0;
    }
    return acceptance(std::wstring_view(argv[1])==L"resume",std::wstring_view(argv[1])==L"prepare-ui");
  }
  catch(const std::exception& error) {std::cout<<"{\"result\":\"FAIL\",\"stage\":\""<<error.what()<<"\"}\n";return 1;}
}
