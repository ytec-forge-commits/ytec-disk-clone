#include "ytec/bootrepair/bcd_device.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace ytec::bootrepair;
void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
std::vector<std::byte> unhex(std::string text){
 text.erase(std::remove_if(text.begin(),text.end(),[](unsigned char c){return std::isspace(c)!=0;}),text.end());
 check(text.size()%2U==0U,"Even fixture hex required");std::vector<std::byte> bytes;
 for(std::size_t i=0;i<text.size();i+=2U){const auto a=std::string_view("0123456789abcdef").find(text[i]);
  const auto b=std::string_view("0123456789abcdef").find(text[i+1U]);
  check(a<16U&&b<16U,"Canonical fixture hex required");bytes.push_back(static_cast<std::byte>(a*16U+b));}
 return bytes;
}
std::vector<std::byte> fixture(const char* name){
 std::ifstream f(std::filesystem::path(YTEC_BCD_DEVICE_CORPUS)/(std::string(name)+".hex"));
 check(f.good(),"Native golden fixture required");return unhex({std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()});
}
BcdDeviceGuid guid(const char* text){auto bytes=unhex(text);check(bytes.size()==16U,"Literal GUID bytes required");
 BcdDeviceGuid g{};std::copy(bytes.begin(),bytes.end(),g.begin());return g;}
void qualified_mbr_keeps_signature_and_all_offset_bits(){
 const auto high=parse_bcd_device_reference(3U,fixture("mbr-high-offset"));
 const auto low=parse_bcd_device_reference(3U,fixture("mbr-low-offset"));
 check(high&&low,"Documented WMI MBR golden references must decode");
 check(high.value().kind==BcdDeviceReferenceKind::partition && high.value().relative_file_path.empty() &&
  std::get<BcdMbrPartitionReference>(high.value().partition)==BcdMbrPartitionReference{0xf17e2d3cU,0x123456789000ULL} &&
  std::get<BcdMbrPartitionReference>(low.value().partition)==BcdMbrPartitionReference{0x87654321U,1048576U},
  "MBR must retain high signature/offset bits and use the observed wire style rather than WMI enum numbers");
}
void qualified_gpt_keeps_distinct_disk_and_partition_guids(){
 const auto one=parse_bcd_device_reference(3U,fixture("gpt-distinct"));
 const auto two=parse_bcd_device_reference(3U,fixture("gpt-full-width"));
 check(one&&two,"Documented WMI GPT golden references must decode");
 const auto& a=std::get<BcdGptPartitionReference>(one.value().partition);
 const auto& b=std::get<BcdGptPartitionReference>(two.value().partition);
 check(a.disk_guid==guid("78563412bc9aef4d8123456789abcdef") && a.partition_guid==guid("98badcfe547621439876543210abcdef") &&
  b.disk_guid==guid("04f3e2d1b6a5c84799daebfc0d1e2f30") && b.partition_guid==guid("6372819045543746a8190a1b2c3d4e5f"),
  "GPT byte order, both independent GUIDs and all sixteen bytes must survive decoding");
}
void ramdisk_uses_qualified_parent_and_exact_options_and_path(){
 const auto gpt=parse_bcd_device_reference(3U,fixture("actual-R-kind-4"));
 const auto mbr=parse_bcd_device_reference(3U,fixture("ramdisk-mbr-native"));
 check(gpt&&mbr,"Native GPT and earlier native MBR ramdisk references must decode");
 check(gpt.value().kind==BcdDeviceReferenceKind::ramdisk_file &&
  gpt.value().relative_file_path==L"\\Recovery\\WindowsRE\\Winre.wim" &&
  gpt.value().additional_options==guid("0055667b3412674589ab000000000099") &&
  std::get<BcdGptPartitionReference>(gpt.value().partition).partition_guid==guid("87c499a298c58a4e92341fe73b077473") &&
  std::get<BcdMbrPartitionReference>(mbr.value().partition)==BcdMbrPartitionReference{4118548138U,39180042240ULL},
  "Ramdisk must refer to its real nested partition, not its outer device header or only the WIM pathname");
}
void exact_partition_binding_rejects_each_different_target_field(){
 auto decoded=parse_bcd_device_reference(3U,fixture("mbr-high-offset"));check(static_cast<bool>(decoded),"Decode MBR binding fixture");
 const BcdPartitionReference expected=BcdMbrPartitionReference{0xf17e2d3cU,0x123456789000ULL};
 check(static_cast<bool>(validate_bcd_partition_reference(decoded.value(),expected)),"Exact logical partition association must pass");
 check(!validate_bcd_partition_reference(decoded.value(),BcdMbrPartitionReference{0xf17e2d3dU,0x123456789000ULL}) &&
  !validate_bcd_partition_reference(decoded.value(),BcdMbrPartitionReference{0xf17e2d3cU,0x12345678a000ULL}),
  "Either MBR disk signature or full-width partition offset mismatch must refuse association");
 decoded=parse_bcd_device_reference(3U,fixture("gpt-distinct"));check(static_cast<bool>(decoded),"Decode GPT binding fixture");
 auto g=std::get<BcdGptPartitionReference>(decoded.value().partition);
 check(static_cast<bool>(validate_bcd_partition_reference(decoded.value(),g)),"Exact GPT association must pass");
 g.disk_guid[15]^=std::byte{1U};check(!validate_bcd_partition_reference(decoded.value(),g),"GPT disk mismatch must fail");
 g=std::get<BcdGptPartitionReference>(decoded.value().partition);g.partition_guid[15]^=std::byte{1U};
 check(!validate_bcd_partition_reference(decoded.value(),g) && !validate_bcd_partition_reference(decoded.value(),expected),
  "GPT partition and style mismatch must fail even if other fields agree");
}
void all_truncations_types_and_unknown_profiles_fail_closed(){
 for(const char* name:{"mbr-high-offset","gpt-distinct","actual-R-kind-4"}){
  auto bytes=fixture(name);
  for(std::size_t n=0;n<bytes.size();++n)check(!parse_bcd_device_reference(3U,std::span(bytes).first(n)),"Every truncated device profile must fail");
  check(!parse_bcd_device_reference(1U,bytes)&&!parse_bcd_device_reference(7U,bytes),"Nonbinary registry types must fail");
  bytes.push_back(std::byte{});check(!parse_bcd_device_reference(3U,bytes),"Appended data must not be ignored");
 }
 std::vector<std::byte> large(513U);check(!parse_bcd_device_reference(3U,large),"Oversize input must fail before field reads");
 auto bytes=fixture("gpt-distinct");bytes[16]=std::byte{8U};
 check(!parse_bcd_device_reference(3U,bytes),"Locate or other unrecognized device profiles must not be guessed");
}
void malformed_identity_padding_and_ramdisk_control_fields_fail(){
 const auto mbr=fixture("mbr-high-offset");
 for(std::size_t at:{20U,28U,40U,48U,60U,72U,87U}){auto bytes=mbr;bytes[at]=std::byte{1U};
  check(!parse_bcd_device_reference(3U,bytes),"Unknown/padding fields in a qualified MBR profile must fail");}
 auto bytes=mbr;bytes[52]=std::byte{2U};check(!parse_bcd_device_reference(3U,bytes),"Unknown partition style must fail");
 bytes=mbr;std::fill_n(bytes.begin()+56U,4U,std::byte{});check(!parse_bcd_device_reference(3U,bytes),"Zero MBR signature must fail");
 bytes=mbr;bytes[32]=std::byte{1U};check(!parse_bcd_device_reference(3U,bytes),"Non-sector-aligned partition offset must fail");
 bytes=fixture("gpt-distinct");std::fill_n(bytes.begin()+32U,16U,std::byte{});
 check(!parse_bcd_device_reference(3U,bytes),"Zero GPT partition identifier must fail");
 const auto ram=fixture("actual-R-kind-4");
 for(std::size_t at:{16U,20U,24U,28U,32U,36U,40U,55U,56U,60U,64U,68U,72U,76U,80U,124U,139U}){
  bytes=ram;bytes[at]^=std::byte{1U};check(!parse_bcd_device_reference(3U,bytes),"Unknown ramdisk flags/length/nested profile must fail");}
 bytes=ram;bytes[140U]=std::byte{'x'};check(!parse_bcd_device_reference(3U,bytes),"Relative device file path must begin at the partition root");
 bytes=ram;bytes[142U]=std::byte{};check(!parse_bcd_device_reference(3U,bytes),"Embedded path NUL must fail");
 bytes=ram;bytes[140U]=std::byte{0U};bytes[141U]=std::byte{0xd8U};
 check(!parse_bcd_device_reference(3U,bytes),"Unpaired UTF16 surrogate must fail");
}
std::vector<std::byte> ramdisk_path(std::wstring_view path){
 auto bytes=fixture("actual-R-kind-4");bytes.resize(140U);
 for(wchar_t c:path){bytes.push_back(static_cast<std::byte>(static_cast<unsigned>(c)&255U));
  bytes.push_back(static_cast<std::byte>(static_cast<unsigned>(c)>>8U));}
 bytes.push_back(std::byte{});bytes.push_back(std::byte{});
 // Independent fixture-editing arithmetic from the observed two length fields.
 for(const auto at:{24U,60U}){const auto value=bytes.size()-(at==24U?16U:56U);
  for(unsigned i=0;i<4U;++i)bytes[at+i]=static_cast<std::byte>((value>>(i*8U))&255U);}
 return bytes;
}
void device_paths_are_bounded_root_relative_and_well_formed_utf16(){
 for(const auto* path:{L"relative.wim",L"\\\\server\\file.wim",L"\\Recovery\\..\\Winre.wim",L"\\Recovery\\.\\Winre.wim",
   L"\\Recovery\\x:stream",L"\\Recovery\\bad.\\Winre.wim",L"\\Recovery\\bad \\Winre.wim",
   L"\\Recovery\\\\Winre.wim",L"\\Recovery\\x/Winre.wim",L"\\Recovery\\"})
  check(!parse_bcd_device_reference(3U,ramdisk_path(path)),"Traversal, aliases, streams and noncanonical path components must fail");
 const std::wstring unicode=L"\\回復\\WindowsRE\\Winre.wim";
 auto decoded=parse_bcd_device_reference(3U,ramdisk_path(unicode));
 check(decoded && decoded.value().relative_file_path==unicode,"Valid Japanese relative paths must remain exact");
 auto paired=std::wstring(L"\\回復");paired.push_back(static_cast<wchar_t>(0xd83dU));paired.push_back(static_cast<wchar_t>(0xde00U));paired+=L"\\Winre.wim";
 decoded=parse_bcd_device_reference(3U,ramdisk_path(paired));
 check(decoded && decoded.value().relative_file_path==paired,"A well-formed surrogate pair must not be rejected or changed");
 auto invalid=fixture("actual-R-kind-4");std::fill_n(invalid.begin(),16U,std::byte{});
 check(!parse_bcd_device_reference(3U,invalid),"WinRE ramdisk profile requires explicit options object identity");
 BcdDeviceReference missing;check(!validate_bcd_partition_reference(missing,BcdMbrPartitionReference{}),"Equal zero identities cannot establish association");
 missing.partition=BcdGptPartitionReference{};
 check(!validate_bcd_partition_reference(missing,BcdGptPartitionReference{}),"Equal zero GPT identities cannot establish association");
}
void fixed_decoder_keeps_the_maximum_supported_path_and_rejects_oversize(){
 const auto path=std::wstring(L"\\")+std::wstring(183U,L'a')+L'終';
 const auto bytes=ramdisk_path(path);
 check(bytes.size()==512U,"Maximum native device fixture must occupy 512 bytes");
 const auto fields=decode_bcd_device_reference(REG_BINARY,bytes);
 const BcdGptPartitionReference expected{
     guid("88c0f42907ac9f49a23d4d18ebeb79aa"),guid("87c499a298c58a4e92341fe73b077473")};
 check(fields&&fields->kind==BcdDeviceReferenceKind::ramdisk_file&&
     fields->partition==BcdPartitionReference(expected)&&
     fields->additional_options==guid("0055667b3412674589ab000000000099")&&
     fields->relative_file_path()==path,"The fixed decoder lost native device fields or truncated the maximum path");
 check(!decode_bcd_device_reference(REG_BINARY,ramdisk_path(path+L'x')),
     "The fixed decoder must refuse oversized device data");
}
}
int main(){unsigned failures{};for(const auto& test:{
 std::pair{"qualified_mbr_keeps_signature_and_all_offset_bits",qualified_mbr_keeps_signature_and_all_offset_bits},
 std::pair{"qualified_gpt_keeps_distinct_disk_and_partition_guids",qualified_gpt_keeps_distinct_disk_and_partition_guids},
 std::pair{"ramdisk_uses_qualified_parent_and_exact_options_and_path",ramdisk_uses_qualified_parent_and_exact_options_and_path},
 std::pair{"exact_partition_binding_rejects_each_different_target_field",exact_partition_binding_rejects_each_different_target_field},
 std::pair{"all_truncations_types_and_unknown_profiles_fail_closed",all_truncations_types_and_unknown_profiles_fail_closed},
 std::pair{"malformed_identity_padding_and_ramdisk_control_fields_fail",malformed_identity_padding_and_ramdisk_control_fields_fail},
 std::pair{"device_paths_are_bounded_root_relative_and_well_formed_utf16",device_paths_are_bounded_root_relative_and_well_formed_utf16},
 std::pair{"fixed_decoder_keeps_the_maximum_supported_path_and_rejects_oversize",fixed_decoder_keeps_the_maximum_supported_path_and_rejects_oversize}}){
  try{test.second();std::cout<<"PASS "<<test.first<<'\n';}catch(const std::exception& e){++failures;std::cerr<<"FAIL "<<test.first<<": "<<e.what()<<'\n';}}
 return failures?1:0;
}
