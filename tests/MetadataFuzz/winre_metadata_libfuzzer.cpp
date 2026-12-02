#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/clonecore/crc32.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace {
using namespace ytec::bootrepair;
bool exercise(std::span<const std::byte> bytes){
  bool accepted=false;
  auto single=parse_winre_metadata_record(bytes);
  if(single){
    accepted=true;const auto encoded=serialize_winre_metadata_record(single.value());
    if(single.value().durability_verified || !encoded ||
      !std::equal(encoded.value().begin(),encoded.value().end(),bytes.begin(),bytes.end()))std::abort();
  }
  auto journal=parse_winre_metadata_journal(bytes);
  if(journal){
    accepted=true;const auto encoded=serialize_winre_metadata_record(journal.value());
    const auto terminal=bytes.last(kWinReMetadataRecordBytes);
    if(journal.value().durability_verified || !encoded ||
      !std::equal(encoded.value().begin(),encoded.value().end(),terminal.begin(),terminal.end()))std::abort();
  }
  return accepted;
}
bool require_valid_seed(){
  char* value=nullptr;std::size_t length{};
  const auto status=_dupenv_s(&value,&length,"YTEC_METADATA_FUZZ_REQUIRE_VALID_SEED");
  const bool enabled=status==0 && value!=nullptr && length>1U && value[0]=='1';
  std::free(value);return enabled;
}
}
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size){
  if(size>1024U)return 0;
  const auto bytes=std::as_bytes(std::span(data,size));const bool accepted=exercise(bytes);
  if(size!=0U && require_valid_seed() && !accepted)std::abort();
  if(size==kWinReMetadataRecordBytes || size==2U*kWinReMetadataRecordBytes){
    std::array<std::byte,2U*kWinReMetadataRecordBytes> repaired{};
    std::copy(bytes.begin(),bytes.end(),repaired.begin());
    for(std::size_t base=0U;base<size;base+=kWinReMetadataRecordBytes){
      const auto checksum=ytec::clonecore::crc32(std::span(repaired).subspan(base,380U));
      for(unsigned i=0;i<4U;++i)repaired[base+380U+i]=static_cast<std::byte>((checksum>>(i*8U))&255U);
    }
    // Exercise raw bytes first, then repair only CRCs so mutation also reaches
    // semantic checks. No magic/version/length/state/identity is normalized.
    static_cast<void>(exercise(std::span(repaired).first(size)));
  }
  return 0;
}
