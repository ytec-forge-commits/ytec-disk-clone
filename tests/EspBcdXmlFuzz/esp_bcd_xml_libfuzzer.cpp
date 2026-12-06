#include "ytec/bootrepair/esp_bcd_xml_record.h"
#include "ytec/clonecore/crc32.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace {
using namespace ytec::bootrepair;

bool exercise(std::span<const std::byte> bytes) {
  bool accepted=false;
  auto single=parse_esp_bcd_xml_record(bytes);
  if(single){
    accepted=true;
    auto encoded=serialize_esp_bcd_xml_record(single.value());
    if(single.value().durability_verified || !encoded ||
        !std::equal(encoded.value().begin(),encoded.value().end(),bytes.begin(),bytes.end()))
      std::abort();
  }
  auto journal=parse_esp_bcd_xml_journal(bytes);
  if(journal){
    accepted=true;
    auto encoded=serialize_esp_bcd_xml_record(journal.value());
    if(journal.value().durability_verified || !encoded || encoded.value().size()>bytes.size())
      std::abort();
    const auto terminal=bytes.last(encoded.value().size());
    if(!std::ranges::equal(encoded.value(),terminal))
      std::abort();
    auto head=serialize_esp_bcd_xml_record(
        {journal.value().preparation,EspBcdXmlRecordState::prepared,false});
    if(!head)std::abort();
    auto bound=parse_bound_esp_bcd_xml_journal(bytes,head.value());
    if(!bound || bound.value().state!=journal.value().state || bound.value().durability_verified)
      std::abort();
    head.value()[16U]^=std::byte{1};
    if(parse_bound_esp_bcd_xml_journal(bytes,head.value()))std::abort();
  }
  return accepted;
}

bool require_valid_seed() {
  char* value=nullptr;
  std::size_t length{};
  const auto status=_dupenv_s(&value,&length,"YTEC_ESP_BCD_XML_FUZZ_REQUIRE_VALID_SEED");
  const bool required=status==0 && value!=nullptr && length>1U && value[0]=='1';
  std::free(value);
  return required;
}
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,std::size_t size) {
  if(size>2U*kEspBcdDualXmlRecordBytes)return 0;
  const auto bytes=std::as_bytes(std::span(data,size));
  const bool accepted=exercise(bytes);
  if(size!=0U && require_valid_seed() && !accepted)std::abort();
  for(const auto width:{kEspBcdXmlRecordBytes,kEspBcdDualXmlRecordBytes}){
    if(size!=width && size!=2U*width)continue;
    std::array<std::byte,2U*kEspBcdDualXmlRecordBytes> repaired{};
    std::copy(bytes.begin(),bytes.end(),repaired.begin());
    for(std::size_t base=0;base<size;base+=width){
      const auto checksum=ytec::clonecore::crc32(
          std::span(repaired).subspan(base,width-4U));
      for(unsigned i=0;i<4U;++i)
        repaired[base+width-4U+i]=
            std::byte{static_cast<unsigned char>(checksum>>(i*8U))};
    }
    static_cast<void>(exercise(std::span(repaired).first(size)));
  }
  return 0;
}
