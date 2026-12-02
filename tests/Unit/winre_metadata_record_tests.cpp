#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/clonecore/crc32.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace ytec::bootrepair;
void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
WinReMetadataFile file(unsigned id){
  WinReMetadataFile f;f.identity.volume_serial_number=10U;f.identity.file_id[0]=static_cast<std::byte>(id);
  f.identity.length=100U;f.identity.last_write_time=11U;f.identity.change_time=12U;
  f.sha256[0]=static_cast<std::byte>(id);return f;
}
WinReMetadataRecord record(){return {{.transaction_id={std::byte{1U}},
  .files={WinReMetadataReplacement{file(1U),file(2U)},WinReMetadataReplacement{file(3U),file(4U)}}},
  WinReMetadataRecordState::prepared,true};}
WinReMetadataRecordBytes golden(){
  WinReMetadataRecordBytes b{};
  const std::string magic="YTWRMD01";std::transform(magic.begin(),magic.end(),b.begin(),[](char c){return static_cast<std::byte>(c);});
  b[8]=std::byte{1U};b[12]=std::byte{0x80U};b[13]=std::byte{1U};b[16]=std::byte{1U};b[36]=std::byte{3U};
  for(unsigned i=0;i<4U;++i){const auto p=48U+i*80U;
    b[p]=std::byte{10U};b[p+8U]=static_cast<std::byte>(i+1U);b[p+24U]=std::byte{100U};
    b[p+32U]=std::byte{11U};b[p+40U]=std::byte{12U};b[p+48U]=static_cast<std::byte>(i+1U);}
  // Independently calculated by Python struct.pack('<Q16sQQQ32s',...)
  // and zlib.crc32 over the first 380 bytes: 0xbe034690.
  b[380]=std::byte{0x90U};b[381]=std::byte{0x46U};b[382]=std::byte{0x03U};b[383]=std::byte{0xbeU};
  return b;
}
void seal_mutation(WinReMetadataRecordBytes& b){
  const auto checksum=ytec::clonecore::crc32(std::span(b).first(380U));
  for(unsigned i=0;i<4U;++i)b[380U+i]=static_cast<std::byte>((checksum>>(i*8U))&255U);
}
void canonical_wire_layout_matches_independent_golden_and_has_no_runtime_proof(){
  auto r=record();const auto encoded=serialize_winre_metadata_record(r);
  check(encoded && encoded.value()==golden(),"Prepared record must match the independently specified wire fixture");
  r.durability_verified=false;const auto unproved=serialize_winre_metadata_record(r);
  check(unproved && unproved.value()==golden(),"Runtime durability proof must not enter the persisted bytes");
  const auto parsed=parse_winre_metadata_record(golden());
  check(parsed && !parsed.value().durability_verified && parsed.value().state==WinReMetadataRecordState::prepared &&
    parsed.value().plan.transaction_id[0]==std::byte{1U} && parsed.value().plan.files[0].prior &&
    parsed.value().plan.files[0].prior->identity.file_id[0]==std::byte{1U} &&
    parsed.value().plan.files[0].replacement.identity.file_id[0]==std::byte{2U} &&
    parsed.value().plan.files[1].prior->sha256[0]==std::byte{3U} &&
    parsed.value().plan.files[1].replacement.sha256[0]==std::byte{4U},
    "Golden decoding must bind all four identities and return no authority or durability proof");
}
void all_states_and_absent_priors_preserve_full_width_fields(){
  for(unsigned state=0U;state<3U;++state)for(unsigned mask=0U;mask<4U;++mask){
    auto r=record();r.state=static_cast<WinReMetadataRecordState>(state);
    for(unsigned role=0U;role<2U;++role){
      auto& pair=r.plan.files[role];if((mask&(1U<<role))==0U)pair.prior.reset();
      pair.replacement.identity.volume_serial_number=0xf1e2d3c4b5a69788ULL;
      pair.replacement.identity.last_write_time=0xfedcba9876543210ULL;
      pair.replacement.identity.change_time=0x123456789abcdef0ULL;
      pair.replacement.identity.file_id[15]=std::byte{0xe7U};pair.replacement.sha256[31]=std::byte{0xa9U};
      if(pair.prior)pair.prior->identity.volume_serial_number=pair.replacement.identity.volume_serial_number;
    }
    auto encoded=serialize_winre_metadata_record(r);check(static_cast<bool>(encoded),"All supported record states and prior masks must encode");
    auto parsed=parse_winre_metadata_record(encoded.value());check(static_cast<bool>(parsed),"Canonical records must decode");
    check(parsed.value().state==r.state && !parsed.value().durability_verified,"No parsed state may imply platform durability");
    for(unsigned role=0U;role<2U;++role){const auto& p=parsed.value().plan.files[role];
      check(p.prior.has_value()==((mask&(1U<<role))!=0U) &&
        p.replacement.identity.volume_serial_number==0xf1e2d3c4b5a69788ULL &&
        p.replacement.identity.last_write_time==0xfedcba9876543210ULL &&
        p.replacement.identity.change_time==0x123456789abcdef0ULL &&
        p.replacement.identity.file_id[15]==std::byte{0xe7U} && p.replacement.sha256[31]==std::byte{0xa9U},
        "Optional priors and high identity/hash bits must not be truncated");}
  }
}
void truncated_extended_and_corrupted_records_are_rejected(){
  auto b=golden();
  for(std::size_t n=0U;n<b.size();++n)check(!parse_winre_metadata_record(std::span(b).first(n)),"Every truncated length must fail closed");
  std::vector<std::byte> extended(b.begin(),b.end());extended.push_back(std::byte{});
  check(!parse_winre_metadata_record(extended),"Appended bytes may not be silently ignored");
  for(std::size_t n=0U;n<b.size();++n){auto changed=b;changed[n]^=std::byte{1U};
    check(!parse_winre_metadata_record(changed),"Single-byte corruption in any field or checksum must fail");}
}
void valid_checksum_does_not_authorize_unknown_or_noncanonical_fields(){
  for(unsigned mutation=0U;mutation<10U;++mutation){auto b=golden();
    if(mutation==0U)b[0]^=std::byte{1U};
    if(mutation==1U)b[8]=std::byte{2U};
    if(mutation==2U)b[12]=std::byte{0x81U};
    if(mutation==3U)b[32]=std::byte{3U};
    if(mutation==4U)b[33]=std::byte{1U};
    if(mutation==5U)b[36]=std::byte{4U};
    if(mutation==6U)b[40]=std::byte{1U};
    if(mutation==7U)b[379]=std::byte{1U};
    if(mutation==8U)b[36]=std::byte{}; // Absent priors must have zeroed slots.
    if(mutation==9U)std::fill_n(b.begin()+16,16U,std::byte{});
    seal_mutation(b);check(!parse_winre_metadata_record(b),"A correct CRC is not field validity, ownership or authority");
  }
}
void invalid_object_plans_are_rejected_before_persistence_or_recovery(){
  for(unsigned mutation=0U;mutation<9U;++mutation){auto r=record();
    if(mutation==0U)r.plan.transaction_id={};
    if(mutation==1U)r.plan.files[0].replacement.identity.file_id={};
    if(mutation==2U)r.plan.files[0].replacement.sha256={};
    if(mutation==3U)r.plan.files[0].replacement.identity.volume_serial_number=0U;
    if(mutation==4U)r.plan.files[0].replacement.identity.length=16ULL*1024ULL*1024ULL+1U;
    if(mutation==5U)r.plan.files[1].replacement.identity.length=256ULL*1024ULL+1U;
    if(mutation==6U)r.plan.files[0].replacement.identity.file_id=r.plan.files[0].prior->identity.file_id;
    if(mutation==7U)++r.plan.files[1].replacement.identity.volume_serial_number;
    if(mutation==8U)r.state=static_cast<WinReMetadataRecordState>(255U);
    check(!serialize_winre_metadata_record(r),"Invalid identities, ranges, same-file replacement or state must not encode");
  }
  auto b=golden();b[128U]=std::byte{11U};seal_mutation(b);
  check(!parse_winre_metadata_record(b),"Decoded old/new cross-volume replacement must fail too");
}
void append_only_journal_requires_preparation_and_one_matching_terminal(){
  const auto prepared=golden();const auto single=parse_winre_metadata_journal(prepared);
  check(single && single.value().state==WinReMetadataRecordState::prepared && !single.value().durability_verified,
        "A complete prepared record is the only valid journal prefix");
  for(unsigned state=1U;state<=2U;++state){auto terminal=prepared;terminal[32]=static_cast<std::byte>(state);seal_mutation(terminal);
    std::vector<std::byte> bytes(prepared.begin(),prepared.end());bytes.insert(bytes.end(),terminal.begin(),terminal.end());
    const auto parsed=parse_winre_metadata_journal(bytes);
    check(parsed && parsed.value().state==static_cast<WinReMetadataRecordState>(state) && !parsed.value().durability_verified,
          "A matching complete terminal record must decode without asserting persistence");
    for(std::size_t n=385U;n<768U;++n)check(!parse_winre_metadata_journal(std::span(bytes).first(n)),
          "A partial terminal append must remain ambiguous instead of reverting to prepared");
    bytes.push_back(std::byte{});check(!parse_winre_metadata_journal(bytes),"Bytes after the sole terminal record must not be ignored");
  }
}
void journal_checksum_cannot_hide_changed_plan_or_invalid_transition(){
  const auto prepared=golden();
  for(unsigned mutation=0U;mutation<5U;++mutation){auto tail=prepared;tail[32]=std::byte{1U};
    if(mutation==0U)tail[16]=std::byte{2U};
    if(mutation==1U)tail[128U+48U]^=std::byte{1U};
    if(mutation==2U)tail[128U+40U]^=std::byte{1U};
    if(mutation==3U)tail[32]=std::byte{};
    if(mutation==4U)tail[32]=std::byte{2U};
    seal_mutation(tail);
    auto head=prepared;if(mutation==4U){head[32]=std::byte{1U};seal_mutation(head);}
    std::vector<std::byte> bytes(head.begin(),head.end());bytes.insert(bytes.end(),tail.begin(),tail.end());
    check(!parse_winre_metadata_journal(bytes),"Foreign plan, second prepare or committed-to-rollback append must fail");
    if(mutation==4U)check(!parse_winre_metadata_journal(head),"A bare terminal record has no owning preparation");
  }
}
}
int main(){unsigned failures{};for(const auto& test:{
  std::pair{"canonical_wire_layout_matches_independent_golden_and_has_no_runtime_proof",canonical_wire_layout_matches_independent_golden_and_has_no_runtime_proof},
  std::pair{"all_states_and_absent_priors_preserve_full_width_fields",all_states_and_absent_priors_preserve_full_width_fields},
  std::pair{"truncated_extended_and_corrupted_records_are_rejected",truncated_extended_and_corrupted_records_are_rejected},
  std::pair{"valid_checksum_does_not_authorize_unknown_or_noncanonical_fields",valid_checksum_does_not_authorize_unknown_or_noncanonical_fields},
  std::pair{"invalid_object_plans_are_rejected_before_persistence_or_recovery",invalid_object_plans_are_rejected_before_persistence_or_recovery},
  std::pair{"append_only_journal_requires_preparation_and_one_matching_terminal",append_only_journal_requires_preparation_and_one_matching_terminal},
  std::pair{"journal_checksum_cannot_hide_changed_plan_or_invalid_transition",journal_checksum_cannot_hide_changed_plan_or_invalid_transition}}){
    try{test.second();std::cout<<"PASS "<<test.first<<'\n';}catch(const std::exception& e){++failures;std::cerr<<"FAIL "<<test.first<<": "<<e.what()<<'\n';}}
  return failures?1:0;
}
