#include "ytec/bootrepair/winre_diagnostic.h"
#include <Windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace ytec::bootrepair {
using clonecore::Result;
Result<WinReEnablement> parse_reagentc_enablement(std::string_view bytes) {
  const auto invalid=[]() {
    return Result<WinReEnablement>::failure(clonecore::Error{
        .code=clonecore::ErrorCode::invalid_data,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"WinRE有効状態の読取り専用診断",
        .message=L"REAgentCの状態出力が上限外、未対応形式、または曖昧です"});
  };
  if (bytes.size()>64U*1024U) { return invalid(); }
  if (bytes.empty()) { return Result<WinReEnablement>::success(WinReEnablement::unknown); }
  std::wstring output;
  const bool little_bom=bytes.starts_with(std::string_view("\xff\xfe",2));
  if (bytes.starts_with(std::string_view("\xfe\xff",2))) { return invalid(); }
  if (little_bom || bytes.find('\0')!=std::string_view::npos) {
    if (little_bom) { bytes.remove_prefix(2); }
    if (bytes.size()%2U!=0U) { return invalid(); }
    output.reserve(bytes.size()/2U);
    for (std::size_t i=0;i<bytes.size();i+=2U) {
      const auto c=static_cast<wchar_t>(static_cast<unsigned char>(bytes[i]) |
          (static_cast<unsigned int>(static_cast<unsigned char>(bytes[i+1U]))<<8U));
      if(c==L'\0') { return invalid(); }
      output.push_back(c);
    }
  } else {
    const bool utf8_bom=bytes.starts_with(std::string_view("\xef\xbb\xbf",3));
    if (utf8_bom) { bytes.remove_prefix(3); }
    if(bytes.empty()) { return Result<WinReEnablement>::success(WinReEnablement::unknown); }
    UINT code_page=CP_UTF8;
    int length=MultiByteToWideChar(code_page,MB_ERR_INVALID_CHARS,bytes.data(),
        static_cast<int>(bytes.size()),nullptr,0);
    if(length==0 && !utf8_bom) {
      // Japanese console capture. Other localized labels are deliberately not
      // guessed; they cannot establish an Enabled/Disabled proof.
      code_page=932U;
      length=MultiByteToWideChar(code_page,MB_ERR_INVALID_CHARS,bytes.data(),
          static_cast<int>(bytes.size()),nullptr,0);
    }
    if(length<=0) { return invalid(); }
    output.resize(static_cast<std::size_t>(length));
    if(MultiByteToWideChar(code_page,MB_ERR_INVALID_CHARS,bytes.data(),
        static_cast<int>(bytes.size()),output.data(),length)!=length) { return invalid(); }
  }
  for(std::size_t i=0;i<output.size();++i) {
    const auto c=static_cast<std::uint16_t>(output[i]);
    if ((c<32U && c!=9U && c!=10U && c!=13U) || c==0xFFFEU || c==0xFFFFU) { return invalid(); }
    if(c>=0xD800U && c<=0xDBFFU) {
      if(i+1U>=output.size()) { return invalid(); }
      const auto next=static_cast<std::uint16_t>(output[++i]);
      if(next<0xDC00U || next>0xDFFFU) { return invalid(); }
    } else if(c>=0xDC00U && c<=0xDFFFU) { return invalid(); }
  }
  const auto trim=[](std::wstring_view value) {
    while(!value.empty() && (value.front()==L' ' || value.front()==L'\t' || value.front()==L'\r')) {value.remove_prefix(1);}
    while(!value.empty() && (value.back()==L' ' || value.back()==L'\t' || value.back()==L'\r')) {value.remove_suffix(1);}
    return value;
  };
  const auto equal=[](const std::wstring_view left,const std::wstring_view right) {
    return left.size()==right.size() && _wcsnicmp(left.data(),right.data(),left.size())==0;
  };
  std::optional<WinReEnablement> observed;
  std::wstring_view rest(output);
  while(!rest.empty()) {
    const auto end=rest.find(L'\n');
    const auto line=trim(rest.substr(0,end));
    const auto colon=line.find(L':');
    if(colon!=std::wstring_view::npos) {
      const auto label=trim(line.substr(0,colon));
      if(equal(label,L"Windows RE status") || label==L"Windows RE の状態") {
        if(observed.has_value()) { return invalid(); }
        const auto value=trim(line.substr(colon+1U));
        if(equal(value,L"Enabled") || value==L"有効") { observed=WinReEnablement::enabled; }
        else if(equal(value,L"Disabled") || value==L"無効") { observed=WinReEnablement::disabled; }
        else { return invalid(); }
      }
    }
    if(end==std::wstring_view::npos) { break; }
    rest.remove_prefix(end+1U);
  }
  return Result<WinReEnablement>::success(observed.value_or(WinReEnablement::unknown));
}


}  // namespace ytec::bootrepair
