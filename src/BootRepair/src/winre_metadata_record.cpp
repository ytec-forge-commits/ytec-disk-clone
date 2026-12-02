#include "ytec/bootrepair/winre_metadata_record.h"
#include "ytec/clonecore/crc32.h"

#include <algorithm>
#include <type_traits>

namespace ytec::bootrepair {
namespace {
constexpr std::array<std::byte,8> magic{
  std::byte{'Y'},std::byte{'T'},std::byte{'W'},std::byte{'R'},
  std::byte{'M'},std::byte{'D'},std::byte{'0'},std::byte{'1'}};
constexpr std::size_t checksum_offset=380U;
clonecore::Error invalid(){return {.code=clonecore::ErrorCode::invalid_data,
  .native_code=13U,.operation=L"WinRE metadata record",
  .message=L"WinRE更新記録の形式または識別が不正です。 / The WinRE metadata record format or identity is invalid."};}
template<class T> void put(WinReMetadataRecordBytes& b,std::size_t offset,T value){
  static_assert(std::is_unsigned_v<T>);
  for(std::size_t i=0;i<sizeof(T);++i)b[offset+i]=static_cast<std::byte>((value>>(i*8U))&255U);
}
template<class T> T get(std::span<const std::byte> b,std::size_t offset){
  static_assert(std::is_unsigned_v<T>);T value{};
  for(std::size_t i=0;i<sizeof(T);++i)value|=static_cast<T>(std::to_integer<unsigned>(b[offset+i]))<<(i*8U);
  return value;
}
void put_file(WinReMetadataRecordBytes& b,std::size_t at,const WinReMetadataFile& f){
  put(b,at,f.identity.volume_serial_number);
  std::copy(f.identity.file_id.begin(),f.identity.file_id.end(),b.begin()+at+8U);
  put(b,at+24U,f.identity.length);put(b,at+32U,f.identity.last_write_time);put(b,at+40U,f.identity.change_time);
  std::copy(f.sha256.begin(),f.sha256.end(),b.begin()+at+48U);
}
WinReMetadataFile get_file(std::span<const std::byte> b,std::size_t at){
  WinReMetadataFile f;f.identity.volume_serial_number=get<std::uint64_t>(b,at);
  std::copy_n(b.begin()+at+8U,16U,f.identity.file_id.begin());
  f.identity.length=get<std::uint64_t>(b,at+24U);f.identity.last_write_time=get<std::uint64_t>(b,at+32U);
  f.identity.change_time=get<std::uint64_t>(b,at+40U);
  std::copy_n(b.begin()+at+48U,32U,f.sha256.begin());return f;
}
bool zero(std::span<const std::byte> bytes){
  return std::all_of(bytes.begin(),bytes.end(),[](auto b){return b==std::byte{};});
}
}
clonecore::Result<WinReMetadataRecordBytes> serialize_winre_metadata_record(const WinReMetadataRecord& record){
  using R=clonecore::Result<WinReMetadataRecordBytes>;
  const auto state=static_cast<std::uint32_t>(record.state);
  if(state>2U)return R::failure(invalid());
  const auto valid=validate_winre_metadata_plan(record.plan);if(!valid)return R::failure(valid.error());
  WinReMetadataRecordBytes b{};std::copy(magic.begin(),magic.end(),b.begin());
  put<std::uint32_t>(b,8U,1U);put<std::uint32_t>(b,12U,static_cast<std::uint32_t>(b.size()));
  std::copy(record.plan.transaction_id.begin(),record.plan.transaction_id.end(),b.begin()+16U);
  put(b,32U,state);std::uint32_t mask{};
  for(std::size_t i=0;i<2U;++i){const auto at=48U+i*160U;const auto& pair=record.plan.files[i];
    if(pair.prior){mask|=1U<<i;put_file(b,at,*pair.prior);}put_file(b,at+80U,pair.replacement);}
  put(b,36U,mask);put(b,checksum_offset,clonecore::crc32(std::span(b).first(checksum_offset)));
  return R::success(std::move(b));
}
clonecore::Result<WinReMetadataRecord> parse_winre_metadata_record(std::span<const std::byte> b){
  using R=clonecore::Result<WinReMetadataRecord>;
  if(b.size()!=kWinReMetadataRecordBytes)return R::failure(invalid());
  if(!std::equal(magic.begin(),magic.end(),b.begin()) || get<std::uint32_t>(b,8U)!=1U ||
    get<std::uint32_t>(b,12U)!=kWinReMetadataRecordBytes ||
    get<std::uint32_t>(b,checksum_offset)!=clonecore::crc32(b.first(checksum_offset)) ||
    !zero(b.subspan(40U,8U)) || !zero(b.subspan(368U,12U)))return R::failure(invalid());
  const auto state=get<std::uint32_t>(b,32U),mask=get<std::uint32_t>(b,36U);
  if(state>2U || mask>3U)return R::failure(invalid());
  WinReMetadataRecord record{};record.state=static_cast<WinReMetadataRecordState>(state);
  std::copy_n(b.begin()+16U,16U,record.plan.transaction_id.begin());
  for(std::size_t i=0;i<2U;++i){const auto at=48U+i*160U;
    if(mask&(1U<<i))record.plan.files[i].prior=get_file(b,at);
    else if(!zero(b.subspan(at,80U)))return R::failure(invalid());
    record.plan.files[i].replacement=get_file(b,at+80U);}
  const auto valid=validate_winre_metadata_plan(record.plan);if(!valid)return R::failure(valid.error());
  // Never restore an in-process authority/durability flag from wire data.
  return R::success(std::move(record));
}
clonecore::Result<WinReMetadataRecord> parse_winre_metadata_journal(std::span<const std::byte> bytes){
  using R=clonecore::Result<WinReMetadataRecord>;
  if(bytes.size()!=kWinReMetadataRecordBytes && bytes.size()!=2U*kWinReMetadataRecordBytes)
    return R::failure(invalid());
  const auto head=bytes.first(kWinReMetadataRecordBytes);
  auto prepared=parse_winre_metadata_record(head);
  if(!prepared)return prepared;
  if(prepared.value().state!=WinReMetadataRecordState::prepared)return R::failure(invalid());
  if(bytes.size()==kWinReMetadataRecordBytes)return prepared;
  const auto tail=bytes.subspan(kWinReMetadataRecordBytes);
  auto terminal=parse_winre_metadata_record(tail);
  if(!terminal)return terminal;
  // Both records have already passed canonical-field and CRC checks. Ignore
  // only the state and its checksum when comparing the immutable wire plan.
  if(terminal.value().state==WinReMetadataRecordState::prepared ||
      !std::equal(head.begin(),head.begin()+32U,tail.begin()) ||
      !std::equal(head.begin()+36U,head.begin()+checksum_offset,tail.begin()+36U))
    return R::failure(invalid());
  return terminal;
}
}  // namespace ytec::bootrepair
