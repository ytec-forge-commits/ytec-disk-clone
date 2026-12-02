// Dedicated offline synthetic-VM fixture and read-only verifier. Never CTest.
// This executable creates a regular image file, never a physical disk writer.
#include "ytec/windowsapp/online_restore_resume_storage.h"
#include "ytec/windowsapp/resume_slot_product.h"
#include "ytec/operationcore/windows_resume_slot_platform.h"
#include "ytec/imageformat/partition_snapshot.h"
#include "ytec/imageformat/tsumugi_image_service.h"
#include "ytec/clonecore/mbr.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace ytec;
constexpr std::uint64_t kMiB=1024U*1024U;
constexpr std::uint64_t kSourceBytes=1024U*kMiB;
constexpr std::uint64_t kTargetBytes=2048U*kMiB;
constexpr std::uint64_t kOffset=2U*kMiB;
constexpr std::uint64_t kPayloadBytes=512U*kMiB;
constexpr std::uint32_t kChunkBytes=4U*1024U*1024U;
constexpr wchar_t kDirectory[]=L"P:\\Y-TEC-Restore-Product-Fixture-v1";
constexpr wchar_t kImage[]=L"P:\\Y-TEC-Restore-Product-Fixture-v1\\synthetic-large.tsumugi";
void require(bool value,const char* stage){if(!value){throw std::runtime_error(stage);}}
template<typename T> T take(clonecore::Result<T> value,const char* stage){
  if(!value){std::cerr<<stage<<": "<<value.error().native_code<<'\n';throw std::runtime_error(stage);}
  return value.take_value();
}
imageformat::Sha256Digest fixture_hash(std::byte seed){imageformat::Sha256Digest hash{};hash[0]=seed;return hash;}
std::string hex(const imageformat::Sha256Digest& hash){
  constexpr char chars[]="0123456789abcdef";std::string value;
  for(auto byte:hash){auto n=std::to_integer<unsigned int>(byte);value.push_back(chars[n>>4U]);value.push_back(chars[n&15U]);}
  return value;
}
class Source final:public imageformat::ITsumugiImageSourceSession {
 public:
  Source(){
    const std::uint32_t signature=0x24681357U,first=static_cast<std::uint32_t>(kOffset/512U),count=static_cast<std::uint32_t>(kPayloadBytes/512U);
    std::memcpy(mbr_.data()+440U,&signature,sizeof(signature));mbr_[450U]=std::byte{0x07};
    std::memcpy(mbr_.data()+454U,&first,sizeof(first));std::memcpy(mbr_.data()+458U,&count,sizeof(count));
    mbr_[510U]=std::byte{0x55};mbr_[511U]=std::byte{0xaa};
  }
  std::uint64_t size_bytes() const noexcept override{return kSourceBytes;}
  std::uint32_t logical_sector_size() const noexcept override{return 512U;}
  imageformat::Sha256Digest source_model_hash() const noexcept override{return fixture_hash(std::byte{0x31});}
  imageformat::Sha256Digest source_serial_hash() const noexcept override{return fixture_hash(std::byte{0x42});}
  imageformat::Sha256Digest source_state_hash() const noexcept override{return fixture_hash(std::byte{0x53});}
  clonecore::Result<std::vector<std::byte>> read(std::uint64_t offset,std::size_t length) const override{
    if(offset>kSourceBytes || length>kSourceBytes-offset || length>kChunkBytes){
      return clonecore::Result<std::vector<std::byte>>::failure({.code=clonecore::ErrorCode::invalid_argument,
        .native_code=ERROR_INVALID_PARAMETER,.operation=L"Synthetic bounded source",.message=L"Out of range"});
    }
    std::vector<std::byte> bytes(length);
    for(std::size_t index=0;index<length;++index){const auto position=offset+index;
      if(position<mbr_.size()){bytes[index]=mbr_[static_cast<std::size_t>(position)];}
      else if(position>=kOffset && position<kOffset+kPayloadBytes){bytes[index]=static_cast<std::byte>((position*29U+7U)&0xffU);}
    }
    return clonecore::Result<std::vector<std::byte>>::success(std::move(bytes));
  }
 private:std::array<std::byte,512U> mbr_{};
};
diskmodel::DiskInfo guarded_target(bool fresh){
  auto host=take(windowsapp::observe_online_restore_resume_windows_host_storage_v1(),"actual protected host");
  require(host.administrator && host.protected_storage.size()==2U,"actual OS and pagefile protected");
  std::vector<wchar_t> module(32768U);const auto length=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
  require(length>0 && length<module.size(),"actual fixture path");
  require(take(diskmodel::query_single_disk_number_for_local_path(std::wstring(module.data(),length)),"fixture storage")==0U &&
    take(diskmodel::query_single_disk_number_for_local_path(L"P:\\synthetic-location-probe.tsumugi"),"image storage")==1U,"actual image/data storage separation");
  auto provider=diskmodel::make_windows_disk_inventory_provider();require(provider!=nullptr,"inventory provider");
  auto report=take(provider->enumerate(),"actual synthetic inventory");
  require(report.issues.empty() && report.disks.size()==3U,"dedicated three-disk topology");
  const auto system=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& d){return d.disk_number==0U && d.size_bytes==80U*1024U*kMiB && d.is_system_disk;});
  const auto pagefile=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& d){return d.disk_number==1U && d.size_bytes==4U*1024U*kMiB;});
  const auto target=std::find_if(report.disks.begin(),report.disks.end(),[](const auto& d){return d.disk_number==2U && d.size_bytes==kTargetBytes &&
    d.logical_sector_size==512U && d.bus_type==L"SATA" && !d.is_system_disk && d.read_only==false && d.removable==false;});
  require(system!=report.disks.end() && pagefile!=report.disks.end() && target!=report.disks.end(),"exact virtual disk roles");
  if(fresh){require(target->partition_style==diskmodel::PartitionStyle::raw && target->partitions.empty(),"fresh RAW target");}
  return *target;
}
std::optional<operationcore::ResumeSlotRecord> record(){
  auto native=take(windowsapp::make_online_restore_resume_windows_storage_platform_v1(),"native fixture storage");
  auto platform=take(operationcore::make_current_executable_windows_resume_slot_platform(native.storage.prove_data_backing),"actual fixed slot");
  operationcore::SingleResumeSlot slot(*platform);return take(slot.inspect(),"current fixed slot");
}
void create_image(){
  require(CreateDirectoryW(kDirectory,nullptr)!=FALSE,"fresh owned image directory");Source source;
  imageformat::TsumugiManifest manifest{.mode=imageformat::TsumugiManifestMode::exact,.partition_style=imageformat::TsumugiManifestPartitionStyle::mbr,
    .source_disk_size=kSourceBytes,.logical_sector_size=512U,.physical_sector_size=4096U,
    .source_model_hash=source.source_model_hash(),.source_serial_hash=source.source_serial_hash(),.source_state_hash=source.source_state_hash(),
    .created_utc="2026-10-13T00:00:00Z",.app_version="2.0.0",
    .partition_snapshot=take(imageformat::capture_partition_snapshot_v1(source,imageformat::PartitionTableStyle::mbr),"synthetic MBR snapshot")};
  imageformat::TsumugiManifestPartition p{.source_table_index=1U,.source_partition_number=1U,.role=imageformat::TsumugiManifestPartitionRole::data,
    .file_system=imageformat::TsumugiManifestFileSystem::ntfs,.flags=imageformat::TsumugiManifestPartitionFlags::selected,
    .source_offset=kOffset,.source_size=kPayloadBytes,.used_bytes=kPayloadBytes,.minimum_target_bytes=kPayloadBytes,
    .planned_target_bytes=kPayloadBytes,.payload_logical_offset=kOffset,.payload_logical_length=kPayloadBytes};
  p.type_id[0]=std::byte{0x07};manifest.partitions.push_back(std::move(p));
  imageformat::TsumugiImageCreateRequest request{.final_path=kImage,.storage_file_system=imageformat::TsumugiImageStorageFileSystem::ntfs,
    .manifest=std::move(manifest),.compression=imageformat::ImageCompression::none,.chunk_size=imageformat::kImageChunkSize16MiB,
    .verification_block_bytes=kChunkBytes,.source_session=&source};
  for(std::uint64_t offset=kOffset;offset<kOffset+kPayloadBytes;offset+=kChunkBytes){request.chunks.push_back({.logical_offset=offset,.logical_length=kChunkBytes,.source_offset=offset,.source=&source});}
  auto created=take(imageformat::create_tsumugi_image_v1(request),"large regular image creation");
  require(created.complete_verification_passed && created.stream.committed,"large complete image gates");
}
void verify_owned_image(){
  imageformat::TsumugiImageVerifyRequest request{.image_path=kImage,
    .storage_file_system=imageformat::TsumugiImageStorageFileSystem::ntfs,.verification_block_bytes=kChunkBytes};
  auto verified=take(imageformat::verify_tsumugi_image_v1(request),"existing owned image complete verification");
  require(verified.manifest.mode==imageformat::TsumugiManifestMode::exact &&
    verified.manifest.partition_style==imageformat::TsumugiManifestPartitionStyle::mbr &&
    verified.manifest.source_disk_size==kSourceBytes && verified.manifest.logical_sector_size==512U &&
    verified.manifest.partitions.size()==1U && verified.manifest.partitions[0].source_offset==kOffset &&
    verified.manifest.partitions[0].source_size==kPayloadBytes && verified.container.records.size()==128U,
    "existing owned image geometry");
  Source source;const auto hash=take(imageformat::sha256(take(source.read(kOffset,kChunkBytes),"expected pattern")),"expected chunk hash");
  for(std::size_t index=0;index<verified.container.records.size();++index){const auto& chunk=verified.container.records[index];
    require(chunk.logical_offset==kOffset+index*kChunkBytes && chunk.logical_length==kChunkBytes &&
      chunk.plaintext_hash==hash,"existing owned image payload");
  }
}
int run(std::wstring_view mode){
  const bool prepare=mode==L"prepare" || mode==L"prepare-existing";
  const auto disk=guarded_target(prepare);auto identity=take(diskmodel::make_stable_disk_identity(disk,false),"fixture target identity");
  auto existing=record();
  if(prepare){
    require(!existing,"fresh product slot");
    if(mode==L"prepare"){create_image();}else{verify_owned_image();}
    std::cout<<"{\"result\":\"PASS\",\"stage\":\"prepared\",\"source_bytes\":1073741824,\"payload_bytes\":536870912,\"chunks\":128,\"physical_writes\":false}\n";return 0;
  }
  if(mode==L"inspect-cancelled"){
    require(existing && existing->capability==operationcore::ResumeCapability::persistent_exact_restore &&
      existing->checkpoint.checkpoint.environment==operationcore::OperationEnvironment::windows,"actual Windows interruption");
    const auto& checkpoint=existing->checkpoint.checkpoint;
    require(checkpoint.target && checkpoint.preparation_evidence && checkpoint.phase==operationcore::CheckpointPhase::prepared &&
      checkpoint.expected_work_bytes==kPayloadBytes && checkpoint.verified_work_bytes>0U && checkpoint.verified_work_bytes<kPayloadBytes &&
      checkpoint.verified_chunk_count*kChunkBytes==checkpoint.verified_work_bytes,"bounded cancelled durable prefix");
    require(clonecore::validate_stable_identity(*checkpoint.target,identity,L"Cancelled GUI target").has_value(),"same cancelled destination");
    auto opened=take(diskmodel::open_verified_read_only_physical_disk_with_windows_apis(identity),"cancelled read-only target");
    require(opened.observed.observed.offline==true,"cancelled target independently offline");
    auto sector=take(opened.reader->read(0U,512U),"withheld MBR");
    require(std::all_of(sector.begin(),sector.end(),[](auto b){return b==std::byte{};}),"cancelled MBR still withheld");
    auto hash=take(imageformat::sha256_from_reader(checkpoint.verified_work_bytes,kChunkBytes,[&](auto offset,auto length){return opened.reader->read(kOffset+offset,length);}),"independent cancelled prefix hash");
    std::cout<<"{\"result\":\"PASS\",\"stage\":\"cancelled\",\"verified_bytes\":"<<checkpoint.verified_work_bytes
      <<",\"verified_chunks\":"<<checkpoint.verified_chunk_count<<",\"prefix_sha256\":\""<<hex(hash)<<"\",\"checkpoint_retained\":true,\"target_offline\":true,\"layout_withheld\":true}\n";return 0;
  }
  require(!existing,"completed GUI slot cleared");auto opened=take(diskmodel::open_verified_read_only_physical_disk_with_windows_apis(identity),"completed read-only target");
  require(opened.observed.observed.offline==true,"completed target independently offline");
  auto hash=take(imageformat::sha256_from_reader(kPayloadBytes,kChunkBytes,[&](auto offset,auto length){return opened.reader->read(kOffset+offset,length);}),"independent complete payload hash");
  auto mbr=take(clonecore::parse_mbr(*opened.reader),"completed independent MBR");
  require(mbr.partitions.size()==1U && mbr.partitions[0].type==0x07U && !mbr.partitions[0].active && mbr.partitions[0].first_lba==4096U &&
    mbr.partitions[0].sector_count==1048576U && mbr.disk_signature!=0U && mbr.disk_signature!=0x24681357U,"completed independent MBR geometry");
  std::cout<<"{\"result\":\"PASS\",\"stage\":\"verified\",\"payload_bytes\":536870912,\"payload_sha256\":\""<<hex(hash)
    <<"\",\"checkpoint_cleared\":true,\"target_offline\":true,\"mbr_geometry_verified\":true}\n";return 0;
}
}
int wmain(int argc,wchar_t** argv){
  std::array<wchar_t,MAX_COMPUTERNAME_LENGTH+1U> name{};DWORD length=static_cast<DWORD>(name.size());
  if(!GetComputerNameW(name.data(),&length) || std::wstring_view(name.data(),length)!=L"YTDCLONE-W10" || argc!=2 ||
    (std::wstring_view(argv[1])!=L"prepare" && std::wstring_view(argv[1])!=L"prepare-existing" &&
     std::wstring_view(argv[1])!=L"inspect-cancelled" && std::wstring_view(argv[1])!=L"verify")){
    std::cerr<<"Explicit isolated synthetic VM fixture only\n";return 2;
  }
  try{return run(argv[1]);}catch(const std::exception& error){std::cout<<"{\"result\":\"FAIL\",\"stage\":\""<<error.what()<<"\"}\n";return 1;}
}
