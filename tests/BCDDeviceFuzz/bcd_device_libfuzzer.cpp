#include "ytec/bootrepair/bcd_device.h"
#include <algorithm>
#include <cstdlib>

namespace {
using namespace ytec::bootrepair;
bool zero(const BcdDeviceGuid& g){return std::all_of(g.begin(),g.end(),[](auto b){return b==std::byte{};});}
bool strict_seeds(){
 static const bool enabled=[](){char* text=nullptr;std::size_t length{};
  const auto status=_dupenv_s(&text,&length,"YTEC_BCD_DEVICE_FUZZ_REQUIRE_VALID_SEED");
  const bool result=status==0 && text && length>1U && text[0]=='1';std::free(text);return result;}();
 return enabled;
}
}
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size){
 if(size>513U)return 0;
 const auto parsed=parse_bcd_device_reference(3U,std::as_bytes(std::span(data,size)));
 if(strict_seeds() && size!=0U && !parsed)std::abort();
 if(!parsed)return 0;
 const auto& d=parsed.value();
 if(!validate_bcd_partition_reference(d,d.partition))std::abort();
 if(d.kind==BcdDeviceReferenceKind::partition){
  if(size!=88U || !d.relative_file_path.empty())std::abort();
 }else if(d.kind==BcdDeviceReferenceKind::ramdisk_file){
  if(size<146U || size>512U || d.relative_file_path.size()<2U || d.relative_file_path[0]!=L'\\' ||
    d.relative_file_path[1]==L'\\' || zero(d.additional_options))std::abort();
 }else std::abort();
 auto different=d.partition;
 if(auto* m=std::get_if<BcdMbrPartitionReference>(&different)){
  if(m->signature==0U || m->offset==0U || m->offset%512U!=0U)std::abort();
  m->signature^=1U;if(validate_bcd_partition_reference(d,different))std::abort();
  different=d.partition;std::get<BcdMbrPartitionReference>(different).offset^=1ULL<<40U;
 }else{
  auto& g=std::get<BcdGptPartitionReference>(different);if(zero(g.disk_guid)||zero(g.partition_guid))std::abort();
  const auto index=static_cast<std::size_t>(data[0]&15U);
  g.disk_guid[index]^=std::byte{1U};if(validate_bcd_partition_reference(d,different))std::abort();
  different=d.partition;std::get<BcdGptPartitionReference>(different).partition_guid[index]^=std::byte{1U};
 }
 if(validate_bcd_partition_reference(d,different))std::abort();
 return 0;
}
