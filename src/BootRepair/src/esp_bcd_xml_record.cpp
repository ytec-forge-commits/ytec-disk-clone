#include "ytec/bootrepair/esp_bcd_xml_record.h"
#include "ytec/clonecore/crc32.h"

#include <Windows.h>
#include <algorithm>
#include <type_traits>

namespace ytec::bootrepair {
namespace {
constexpr std::array<std::byte,8> magic{
    std::byte{'Y'},std::byte{'T'},std::byte{'E'},std::byte{'B'},
    std::byte{'X'},std::byte{'M'},std::byte{'0'},std::byte{'1'}};
constexpr std::size_t target_start=64U;
constexpr std::size_t file_start=216U;
constexpr std::size_t file_bytes=80U;
constexpr std::size_t reserved_start=file_start+10U*file_bytes;
constexpr std::size_t checksum_offset=kEspBcdXmlRecordBytes-4U;
static_assert(reserved_start==1016U && checksum_offset==1020U);

clonecore::Error invalid(){return {
    .code=clonecore::ErrorCode::invalid_data,
    .native_code=ERROR_INVALID_DATA,
    .operation=L"Target ESP BCD/LOG XML record",
    .message=L"取引記録の形式または準備済み組が不正です。 / The transaction record format or prepared set is invalid."};}

template<class T> void put(EspBcdXmlRecordBytes& out,std::size_t offset,T value) {
  static_assert(std::is_unsigned_v<T>);
  for(std::size_t i=0;i<sizeof(T);++i)
    out[offset+i]=std::byte{static_cast<unsigned char>((value>>(i*8U))&255U)};
}
template<class T> T get(std::span<const std::byte> in,std::size_t offset) {
  static_assert(std::is_unsigned_v<T>);
  T value{};
  for(std::size_t i=0;i<sizeof(T);++i)
    value|=static_cast<T>(std::to_integer<unsigned>(in[offset+i]))<<(i*8U);
  return value;
}
void put_file(EspBcdXmlRecordBytes& out,std::size_t offset,const WinReMetadataFile& file) {
  put(out,offset,file.identity.volume_serial_number);
  std::copy(file.identity.file_id.begin(),file.identity.file_id.end(),out.begin()+offset+8U);
  put(out,offset+24U,file.identity.length);
  put(out,offset+32U,file.identity.last_write_time);
  put(out,offset+40U,file.identity.change_time);
  std::copy(file.sha256.begin(),file.sha256.end(),out.begin()+offset+48U);
}
WinReMetadataFile get_file(std::span<const std::byte> in,std::size_t offset) {
  WinReMetadataFile file;
  file.identity.volume_serial_number=get<std::uint64_t>(in,offset);
  std::copy_n(in.begin()+offset+8U,16U,file.identity.file_id.begin());
  file.identity.length=get<std::uint64_t>(in,offset+24U);
  file.identity.last_write_time=get<std::uint64_t>(in,offset+32U);
  file.identity.change_time=get<std::uint64_t>(in,offset+40U);
  std::copy_n(in.begin()+offset+48U,32U,file.sha256.begin());
  return file;
}
bool zero(std::span<const std::byte> in) {
  return std::all_of(in.begin(),in.end(),[](std::byte value){return value==std::byte{};});
}
}  // namespace

clonecore::Result<EspBcdXmlRecordBytes>
serialize_esp_bcd_xml_record(const EspBcdXmlRecord& record) {
  using R=clonecore::Result<EspBcdXmlRecordBytes>;
  const auto state=static_cast<std::uint32_t>(record.state);
  if(state>2U)return R::failure(invalid());
  const auto valid=validate_esp_bcd_xml_preparation(record.preparation);
  if(!valid)return R::failure(valid.error());
  EspBcdXmlRecordBytes out{};
  std::copy(magic.begin(),magic.end(),out.begin());
  put<std::uint32_t>(out,8U,1U);
  put<std::uint32_t>(out,12U,static_cast<std::uint32_t>(out.size()));
  std::copy(record.preparation.transaction_id.begin(),
      record.preparation.transaction_id.end(),out.begin()+16U);
  put(out,32U,state);
  const auto& target=record.preparation.target;
  std::copy(target.stable_identity_sha256.begin(),
      target.stable_identity_sha256.end(),out.begin()+target_start);
  put(out,target_start+32U,target.disk_size_bytes);
  std::copy(target.disk_guid.begin(),target.disk_guid.end(),out.begin()+target_start+40U);
  for(std::size_t i=0;i<target.partitions.size();++i){
    const auto at=target_start+56U+i*32U;
    const auto& partition=target.partitions[i];
    std::copy(partition.partition_guid.begin(),partition.partition_guid.end(),out.begin()+at);
    put(out,at+16U,partition.offset_bytes);
    put(out,at+24U,partition.length_bytes);
  }
  std::uint32_t prior_mask{},staged_mask{};
  for(std::size_t i=0;i<4U;++i){
    if(record.preparation.prior_bcd[i]){
      prior_mask|=1U<<i;
      put_file(out,file_start+i*file_bytes,*record.preparation.prior_bcd[i]);
    }
    if(record.preparation.staged_bcd[i]){
      staged_mask|=1U<<i;
      put_file(out,file_start+(i+4U)*file_bytes,*record.preparation.staged_bcd[i]);
    }
  }
  put(out,36U,prior_mask);
  put(out,40U,staged_mask);
  put_file(out,file_start+8U*file_bytes,record.preparation.prior_xml);
  put_file(out,file_start+9U*file_bytes,record.preparation.staged_xml);
  put(out,checksum_offset,clonecore::crc32(std::span(out).first(checksum_offset)));
  return R::success(std::move(out));
}

clonecore::Result<EspBcdXmlRecord>
parse_esp_bcd_xml_record(std::span<const std::byte> in) {
  using R=clonecore::Result<EspBcdXmlRecord>;
  if(in.size()!=kEspBcdXmlRecordBytes ||
      !std::equal(magic.begin(),magic.end(),in.begin()) ||
      get<std::uint32_t>(in,8U)!=1U ||
      get<std::uint32_t>(in,12U)!=kEspBcdXmlRecordBytes ||
      get<std::uint32_t>(in,checksum_offset)!=clonecore::crc32(in.first(checksum_offset)) ||
      !zero(in.subspan(44U,target_start-44U)) ||
      !zero(in.subspan(reserved_start,checksum_offset-reserved_start)))
    return R::failure(invalid());
  const auto state=get<std::uint32_t>(in,32U);
  const auto prior_mask=get<std::uint32_t>(in,36U);
  const auto staged_mask=get<std::uint32_t>(in,40U);
  if(state>2U || (prior_mask&~0xfU)!=0U || (staged_mask&~0xfU)!=0U ||
      (prior_mask&1U)==0U || (staged_mask&1U)==0U)
    return R::failure(invalid());
  EspBcdXmlRecord record;
  record.state=static_cast<EspBcdXmlRecordState>(state);
  std::copy_n(in.begin()+16U,16U,record.preparation.transaction_id.begin());
  auto& target=record.preparation.target;
  std::copy_n(in.begin()+target_start,32U,target.stable_identity_sha256.begin());
  target.disk_size_bytes=get<std::uint64_t>(in,target_start+32U);
  std::copy_n(in.begin()+target_start+40U,16U,target.disk_guid.begin());
  for(std::size_t i=0;i<target.partitions.size();++i){
    const auto at=target_start+56U+i*32U;
    auto& partition=target.partitions[i];
    std::copy_n(in.begin()+at,16U,partition.partition_guid.begin());
    partition.offset_bytes=get<std::uint64_t>(in,at+16U);
    partition.length_bytes=get<std::uint64_t>(in,at+24U);
  }
  for(std::size_t i=0;i<4U;++i){
    const auto prior_at=file_start+i*file_bytes;
    const auto staged_at=file_start+(i+4U)*file_bytes;
    if(prior_mask&(1U<<i))record.preparation.prior_bcd[i]=get_file(in,prior_at);
    else if(!zero(in.subspan(prior_at,file_bytes)))return R::failure(invalid());
    if(staged_mask&(1U<<i))record.preparation.staged_bcd[i]=get_file(in,staged_at);
    else if(!zero(in.subspan(staged_at,file_bytes)))return R::failure(invalid());
  }
  record.preparation.prior_xml=get_file(in,file_start+8U*file_bytes);
  record.preparation.staged_xml=get_file(in,file_start+9U*file_bytes);
  const auto valid=validate_esp_bcd_xml_preparation(record.preparation);
  if(!valid)return R::failure(valid.error());
  return R::success(std::move(record));
}

clonecore::Result<EspBcdXmlRecord>
parse_esp_bcd_xml_journal(std::span<const std::byte> in) {
  using R=clonecore::Result<EspBcdXmlRecord>;
  if(in.size()!=kEspBcdXmlRecordBytes && in.size()!=2U*kEspBcdXmlRecordBytes)
    return R::failure(invalid());
  const auto head=in.first(kEspBcdXmlRecordBytes);
  auto prepared=parse_esp_bcd_xml_record(head);
  if(!prepared || prepared.value().state!=EspBcdXmlRecordState::prepared)
    return R::failure(prepared?invalid():prepared.error());
  if(in.size()==kEspBcdXmlRecordBytes)return prepared;
  const auto tail=in.subspan(kEspBcdXmlRecordBytes);
  auto terminal=parse_esp_bcd_xml_record(tail);
  if(!terminal || terminal.value().state==EspBcdXmlRecordState::prepared ||
      !std::equal(head.begin(),head.begin()+32U,tail.begin()) ||
      !std::equal(head.begin()+36U,head.begin()+checksum_offset,tail.begin()+36U))
    return R::failure(terminal?invalid():terminal.error());
  return terminal;
}
}  // namespace ytec::bootrepair
