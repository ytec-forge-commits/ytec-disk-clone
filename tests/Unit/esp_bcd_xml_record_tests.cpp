#include "ytec/bootrepair/esp_bcd_xml_record.h"
#include "ytec/clonecore/crc32.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace ytec;
using bootrepair::EspBcdXmlRecord;
using bootrepair::EspBcdXmlRecordBytes;
using bootrepair::EspBcdXmlRecordState;

void check(bool value,const char* message) {
  if(!value)throw std::runtime_error(message);
}

bootrepair::WinReMetadataFile file(std::uint8_t id,std::uint64_t serial,
                                   std::uint64_t length) {
  bootrepair::WinReMetadataFile result;
  result.identity.volume_serial_number=serial;
  result.identity.file_id[0]=std::byte{id};
  result.identity.length=length;
  result.identity.last_write_time=100U+id;
  result.identity.change_time=200U+id;
  result.sha256[0]=std::byte{id};
  return result;
}

EspBcdXmlRecord prepared() {
  EspBcdXmlRecord result;
  result.preparation.transaction_id[0]=std::byte{0x71};
  result.preparation.prior_bcd[0]=file(1,71,8192);
  result.preparation.prior_bcd[1]=file(2,71,0);
  result.preparation.prior_bcd[3]=file(3,71,4096);
  result.preparation.staged_bcd[0]=file(4,71,8192);
  result.preparation.staged_bcd[2]=file(5,71,0);
  result.preparation.prior_xml=file(6,72,4096);
  result.preparation.staged_xml=file(7,72,4096);
  auto& target=result.preparation.target;
  target.stable_identity_sha256[0]=std::byte{0x7a};
  target.disk_size_bytes=16ULL*1024*1024*1024;
  target.disk_guid[0]=std::byte{0x11};
  for(std::size_t i=0;i<target.partitions.size();++i)
    target.partitions[i].partition_guid[0]=std::byte{static_cast<std::uint8_t>(i+1)};
  target.partitions[0].offset_bytes=1024*1024;
  target.partitions[0].length_bytes=260ULL*1024*1024;
  target.partitions[1].offset_bytes=512ULL*1024*1024;
  target.partitions[1].length_bytes=8ULL*1024*1024*1024;
  target.partitions[2].offset_bytes=9ULL*1024*1024*1024;
  target.partitions[2].length_bytes=1024ULL*1024*1024;
  return result;
}

void recalculate_crc(EspBcdXmlRecordBytes& bytes) {
  const auto crc=clonecore::crc32(std::span(bytes).first(bytes.size()-4U));
  for(unsigned i=0;i<4U;++i)
    bytes[bytes.size()-4U+i]=std::byte{static_cast<unsigned char>(crc>>(i*8U))};
}

void canonical_record_and_absent_sidecars() {
  auto input=prepared();
  input.durability_verified=true;
  auto encoded=bootrepair::serialize_esp_bcd_xml_record(input);
  check(static_cast<bool>(encoded),"Encode a bounded prepared old/staged set");
  check(encoded.value().size()==bootrepair::kEspBcdXmlRecordBytes,
        "Fixed record size");
  auto parsed=bootrepair::parse_esp_bcd_xml_record(encoded.value());
  check(parsed && parsed.value().state==EspBcdXmlRecordState::prepared &&
        !parsed.value().durability_verified &&
        parsed.value().preparation.prior_bcd[1] &&
        !parsed.value().preparation.prior_bcd[2] &&
        !parsed.value().preparation.staged_bcd[1] &&
        parsed.value().preparation.staged_bcd[2],
        "Presence, empty LOG and lack of wire authority round-trip");
  auto canonical=bootrepair::serialize_esp_bcd_xml_record(parsed.value());
  check(canonical && canonical.value()==encoded.value(),
        "Re-encoded parsed record remains byte canonical");

  for(unsigned mode=0;mode<10U;++mode) {
    auto changed=encoded.value();
    if(mode==0)changed[0]=std::byte{'X'};
    if(mode==1)changed[8]=std::byte{2};
    if(mode==2)changed[12]=std::byte{1};
    if(mode==3)changed[36]=std::byte{0xff};
    if(mode==4)changed[40]=std::byte{0xff};
    if(mode==5)changed[44]=std::byte{1};
    if(mode==6)changed[216U+2U*80U]=std::byte{1};
    if(mode==7)changed[1016]=std::byte{1};
    if(mode==8)changed.back()^=std::byte{1};
    if(mode==9)for(unsigned i=0;i<8U;++i)changed[96U+i]=std::byte{};
    if(mode!=8)recalculate_crc(changed);
    const auto accepted=bootrepair::parse_esp_bcd_xml_record(changed);
    if(accepted)std::cerr<<"Unexpected accepted mutation mode="<<mode<<'\n';
    check(!accepted,
          "Version, masks, canonical absence, reserved bytes and CRC must refuse");
  }
  auto short_bytes=encoded.value();
  check(!bootrepair::parse_esp_bcd_xml_record(
      std::span(short_bytes).first(short_bytes.size()-1U)),"Torn record refuses");
}

void journal_requires_one_prepared_and_same_terminal_plan() {
  auto initial=bootrepair::serialize_esp_bcd_xml_record(prepared());
  check(static_cast<bool>(initial),"Encode prepared journal head");
  check(static_cast<bool>(bootrepair::parse_esp_bcd_xml_journal(initial.value())),
        "One prepared record is a valid incomplete journal");
  auto terminal=prepared();
  terminal.state=EspBcdXmlRecordState::committed;
  auto end=bootrepair::serialize_esp_bcd_xml_record(terminal);
  check(static_cast<bool>(end),"Encode terminal record");
  std::vector<std::byte> journal(initial.value().begin(),initial.value().end());
  journal.insert(journal.end(),end.value().begin(),end.value().end());
  auto parsed=bootrepair::parse_esp_bcd_xml_journal(journal);
  check(parsed && parsed.value().state==EspBcdXmlRecordState::committed &&
        !parsed.value().durability_verified,"Exact committed journal parses without authority");
  check(!bootrepair::parse_esp_bcd_xml_journal(end.value()),
        "Terminal without prepared head refuses");
  auto torn=journal;
  torn.pop_back();
  check(!bootrepair::parse_esp_bcd_xml_journal(torn),"Torn terminal refuses");
  journal.insert(journal.end(),end.value().begin(),end.value().end());
  check(!bootrepair::parse_esp_bcd_xml_journal(journal),"Third record refuses");
  terminal.preparation.transaction_id[0]=std::byte{0x72};
  auto foreign=bootrepair::serialize_esp_bcd_xml_record(terminal);
  check(static_cast<bool>(foreign),"Encode a valid foreign plan");
  journal.assign(initial.value().begin(),initial.value().end());
  journal.insert(journal.end(),foreign.value().begin(),foreign.value().end());
  check(!bootrepair::parse_esp_bcd_xml_journal(journal),
        "A valid terminal for a different plan refuses");
}
}  // namespace

int main() {
  try {
    canonical_record_and_absent_sidecars();
    journal_requires_one_prepared_and_same_terminal_plan();
    std::cout<<"ESP BCD/LOG XML record: PASS\n";
    return 0;
  }catch(const std::exception& error){
    std::cerr<<"ESP BCD/LOG XML record: FAIL: "<<error.what()<<'\n';
    return 1;
  }
}
