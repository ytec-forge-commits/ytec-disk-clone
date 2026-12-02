// Explicit offline-VM evidence collection, not host CTest. Read-only actual
// current-PC driver discovery provides independent source identity/hash facts
// for committed WIM inspection and later manufacturer-folder fixtures.
#include "ytec/mediabuilder/driver_selection.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace {
void check(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
std::string utf8(const std::wstring& value){
  const int count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  check(count>0,"UTF8 source path");std::string result(static_cast<std::size_t>(count),'\0');
  WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);return result;
}
std::string quoted(const std::string& value){
  std::string result="\"";
  for(const unsigned char ch:value){
    check(ch>=32U,"control byte in source evidence");
    if(ch=='"' || ch=='\\'){result+='\\';}result+=static_cast<char>(ch);
  }return result+'"';
}
}
int wmain(){
  try{
    constexpr wchar_t expected[]=L"C:\\Y-TEC-Test\\Main-Window-Package-v97\\driver-inventory-fixture-v117.exe";
    std::vector<wchar_t> path(32768U,L'\0');const DWORD length=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    check(length>0U && length<path.size() && CompareStringOrdinal(path.data(),-1,expected,-1,TRUE)==CSTR_EQUAL,"exact isolated VM fixture required");
    wchar_t label[64]{};check(GetVolumeInformationW(L"R:\\",label,64,nullptr,nullptr,nullptr,nullptr,0) && std::wstring(label)==L"YTEC-ADK-SCRATCH","owned VM scratch label");
    std::ifstream marker(L"R:\\ytec-owned-scratch-v53.txt",std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>());
    check(contents=="Y-TEC isolated VM14 synthetic media scratch v53","owned VM scratch marker");
    const std::filesystem::path output=L"R:\\Y-TEC-Test\\driver-inventory-v117.json";
    check(!std::filesystem::exists(output),"fresh fixed VM evidence required");
    auto report=ytec::mediabuilder::discover_current_pc_driver_candidates();
    check(report.completed && report.candidates.size()==2U,"actual VM current-PC inventory has two candidates");
    std::ofstream file(output,std::ios::binary);check(file.good(),"open fixed VM evidence output");
    file<<"{\"completed\":true,\"scope\":\"Read-only actual VM current-PC source identities; no WIM or media writes\",\"candidates\":[";
    bool first=true;
    for(const auto& candidate:report.candidates){
      check(candidate.selectable,"actual native candidate must remain selectable");
      if(!first){file<<',';}first=false;
      file<<"{\"id\":"<<quoted(candidate.evidence.candidate_id)
          <<",\"sourceINF\":"<<quoted(utf8(candidate.evidence.inf_path.native()))
          <<",\"sourceINFSHA256\":"<<quoted(candidate.evidence.inf_sha256)
          <<",\"packageTreeSHA256\":"<<quoted(candidate.evidence.package_tree_sha256)<<'}';
    }
    file<<"]}";file.flush();check(file.good(),"source evidence persisted");return 0;
  }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
