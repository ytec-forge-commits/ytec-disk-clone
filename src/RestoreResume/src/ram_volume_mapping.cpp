#include "ytec/restoreresume/storage.h"
#include <Windows.h>
#include <filesystem>
#include <string_view>
namespace ytec::restoreresume {
namespace {
bool equal(const std::wstring_view a,const std::wstring_view b) {
  return a.size()==b.size() && a.size()<32768U &&
      CompareStringOrdinal(a.data(),static_cast<int>(a.size()),
          b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;
}
bool canonical_x(const std::wstring& text) {
  if(text.size()<4U || text.size()>=32768U ||
      (text[0]!=L'X' && text[0]!=L'x') || text[1]!=L':' || text[2]!=L'\\' ||
      text.find(L'\0')!=std::wstring::npos || text.find(L'/')!=std::wstring::npos ||
      text.find(L':',2U)!=std::wstring::npos){return false;}
  const std::filesystem::path path(text);
  for(const auto& part:path){
    if(part==L"." || part==L".." || part.native().ends_with(L" ") ||
        part.native().ends_with(L".")){return false;}
  }
  return equal(text,path.lexically_normal().native());
}
bool ram_device(const std::wstring& device) {
  constexpr std::wstring_view prefix=L"\\Device\\Ramdisk{";
  if(device.size()!=prefix.size()+37U || !equal(device.substr(0U,prefix.size()),prefix) ||
      device.back()!=L'}'){return false;}
  bool nonzero=false;
  for(std::size_t index=0U;index<36U;++index){
    const wchar_t ch=device[prefix.size()+index];
    if(index==8U || index==13U || index==18U || index==23U){
      if(ch!=L'-'){return false;}
    }else{
      if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'a'&&ch<=L'f')||(ch>=L'A'&&ch<=L'F'))){return false;}
      nonzero=nonzero || ch!=L'0';
    }
  }
  return nonzero;
}
}
bool matches_winpe_ram_data_mapping_v1(const WinPeRamDataMappingEvidenceV1& value) {
  if(!value.winpe_environment || value.dos_device_targets.size()!=1U ||
      !canonical_x(value.data_path) || !canonical_x(value.executable_path) ||
      !canonical_x(value.windows_directory) ||
      !ram_device(value.dos_device_targets[0])){return false;}
  const auto adjacent=(std::filesystem::path(value.executable_path).parent_path()/L"data").native();
  if(!equal(value.data_path,adjacent)){return false;}
  return equal(value.opened_nt_path,value.dos_device_targets[0]+value.data_path.substr(2U));
}
}
