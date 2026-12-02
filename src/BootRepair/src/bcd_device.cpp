#include "ytec/bootrepair/bcd_device.h"
#include <algorithm>
#include <type_traits>

namespace ytec::bootrepair {
namespace {
clonecore::Error invalid(){return {.code=clonecore::ErrorCode::invalid_data,
 .native_code=ERROR_INVALID_DATA,.operation=L"BCD device reference",
 .message=L"BCD参照形式または対象区画の識別が一致しません。 / The BCD reference format or target partition identity does not match."};}
bool zero(std::span<const std::byte> b){return std::all_of(b.begin(),b.end(),[](auto v){return v==std::byte{};});}
template<class T>T number(std::span<const std::byte> b,std::size_t at){
 static_assert(std::is_unsigned_v<T>);T value{};
 for(std::size_t i=0;i<sizeof(T);++i)value|=static_cast<T>(std::to_integer<unsigned>(b[at+i]))<<(i*8U);
 return value;
}
BcdDeviceGuid guid(std::span<const std::byte> b){BcdDeviceGuid result{};std::copy_n(b.begin(),16U,result.begin());return result;}
bool valid_partition(const BcdPartitionReference& p){
 if(const auto* m=std::get_if<BcdMbrPartitionReference>(&p))return m->signature!=0U && m->offset!=0U && m->offset%512U==0U;
 const auto& g=std::get<BcdGptPartitionReference>(p);return !zero(g.disk_guid)&&!zero(g.partition_guid);
}
std::optional<BcdPartitionReference> partition(std::span<const std::byte> b) noexcept {
 if(b.size()!=72U || number<std::uint32_t>(b,0U)!=6U || !zero(b.subspan(4U,4U)) ||
  number<std::uint32_t>(b,8U)!=72U || !zero(b.subspan(12U,4U)) || !zero(b.subspan(32U,4U)) || !zero(b.subspan(56U,16U)))
  return std::nullopt;
 // This observed wire discriminator is GPT=0/MBR=1. The documented WMI
 // PartitionStyle property is GPT=1/MBR=0; never cast between those enums.
 const auto style=number<std::uint32_t>(b,36U);
 BcdPartitionReference result;
 if(style==1U){
  if(!zero(b.subspan(24U,8U)) || !zero(b.subspan(44U,12U)))return std::nullopt;
  result=BcdMbrPartitionReference{number<std::uint32_t>(b,40U),number<std::uint64_t>(b,16U)};
 }else if(style==0U)result=BcdGptPartitionReference{guid(b.subspan(40U,16U)),guid(b.subspan(16U,16U))};
 else return std::nullopt;
 if(!valid_partition(result))return std::nullopt;
 return result;
}
bool safe_path(std::wstring_view path) noexcept {
 if(path.size()<2U || path[0]!=L'\\' || path[1]==L'\\')return false;
 for(std::size_t i=0;i<path.size();++i){const auto c=static_cast<unsigned>(path[i]);
  if(c<32U || std::wstring_view(L"/:*?\"<>|").find(path[i])!=std::wstring_view::npos)return false;
  if(c>=0xd800U&&c<=0xdbffU){
   if(i+1U==path.size())return false;
   const auto low=static_cast<unsigned>(path[++i]);if(low<0xdc00U||low>0xdfffU)return false;
  }else if(c>=0xdc00U&&c<=0xdfffU)return false;
 }
 std::size_t from=1U;
 while(from<=path.size()){
  auto end=path.find(L'\\',from);if(end==std::wstring::npos)end=path.size();
  const auto part=path.substr(from,end-from);
  if(part.empty()||part.size()>255U||part==L"."||part==L".."||part.back()==L'.'||part.back()==L' ')return false;
  from=end+1U;
 }
 return true;
}
}  // namespace
std::optional<BcdDeviceReferenceFields> decode_bcd_device_reference(
    std::uint32_t registry_type,std::span<const std::byte> b) noexcept {
 if(registry_type!=REG_BINARY || b.size()<88U || b.size()>512U)return std::nullopt;
 BcdDeviceReferenceFields result;result.additional_options=guid(b.first(16U));
 if(b.size()==88U){
  const auto p=partition(b.subspan(16U));if(!p)return std::nullopt;
  result.partition=*p;return result;
 }
 if(b.size()<146U || b.size()%2U!=0U || zero(result.additional_options) ||
   number<std::uint32_t>(b,16U)!=0U || number<std::uint32_t>(b,20U)!=1U ||
   number<std::uint32_t>(b,24U)!=b.size()-16U || !zero(b.subspan(28U,4U)) ||
   number<std::uint32_t>(b,32U)!=3U || !zero(b.subspan(36U,20U)) ||
   number<std::uint32_t>(b,56U)!=1U || number<std::uint32_t>(b,60U)!=b.size()-56U ||
   number<std::uint32_t>(b,64U)!=5U || !zero(b.last(2U)))return std::nullopt;
 const auto parent=partition(b.subspan(68U,72U));if(!parent)return std::nullopt;
 for(std::size_t at=140U;at+2U<b.size();at+=2U)
  result.path[result.path_length++]=static_cast<wchar_t>(number<std::uint16_t>(b,at));
 if(!safe_path(result.relative_file_path()))return std::nullopt;
 result.kind=BcdDeviceReferenceKind::ramdisk_file;result.partition=*parent;
 return result;
}
clonecore::Result<BcdDeviceReference> parse_bcd_device_reference(
    std::uint32_t registry_type,std::span<const std::byte> b){
 using R=clonecore::Result<BcdDeviceReference>;
 const auto decoded=decode_bcd_device_reference(registry_type,b);
 if(!decoded)return R::failure(invalid());
 return R::success({decoded->kind,decoded->partition,decoded->additional_options,
     std::wstring(decoded->relative_file_path())});
}
clonecore::Status validate_bcd_partition_reference(
    const BcdDeviceReference& observed,const BcdPartitionReference& expected){
 return valid_partition(expected)&&observed.partition==expected?clonecore::success_status():clonecore::Status::failure(invalid());
}
}  // namespace ytec::bootrepair
