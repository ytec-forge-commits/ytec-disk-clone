// VM-only actual main-window clone acceptance. All production inventory,
// VSS, confirmation, admission and writer paths remain unchanged. No host CTest.
#include "ytec/diskmodel/physical_disk.h"
#include "resource.h"
#include <windows.h>
#include "windows_main_controls.h"
#include <commctrl.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace {
constexpr wchar_t kRoot[]=L"R:\\Y-TEC-Test\\System-Clone-v1094";
struct State {HWND main{},closing{};bool configured{},started{},first{},typed{},completed{},failed{},terminal_error{},native_final_valid{};std::uint32_t source_number{},target_number{};ULONGLONG start{},configure_started{};std::wstring source_identifier;std::ofstream log;} state;
void check(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
std::wstring text(HWND window){
  const int n=GetWindowTextLengthW(window);if(n<=0 || n>32768){return {};}
  std::wstring value(static_cast<std::size_t>(n)+1U,L'\0');const int copied=GetWindowTextW(window,value.data(),n+1);
  value.resize(static_cast<std::size_t>(std::max(0,copied)));return value;
}
std::string utf8(const std::wstring& value){
  const int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  if(n<=0){return {};}
  std::string result(static_cast<std::size_t>(n),'\0');WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),n,nullptr,nullptr);return result;
}
void event(const std::wstring& value){state.log<<utf8(value)<<'\n';state.log.flush();}
void fail(const std::wstring& reason){state.failed=true;event(L"FAIL: "+reason);}
void capture_terminal_error(HWND w){
  // Only the production-masked details from this process's own error dialog.
  if(OpenClipboard(w)){EmptyClipboard();CloseClipboard();}
  SendMessageW(w,TDM_CLICK_BUTTON,3201,0);
  if(OpenClipboard(w)){
    const HANDLE data=GetClipboardData(CF_UNICODETEXT);
    if(data!=nullptr && GlobalSize(data)<=65536U){const auto* value=static_cast<const wchar_t*>(GlobalLock(data));
      if(value!=nullptr){const std::size_t maximum=GlobalSize(data)/sizeof(wchar_t);std::size_t length{};
        while(length<maximum && value[length]!=L'\0'){++length;}
        if(length<maximum){event(L"MASKED PRODUCT ERROR: "+std::wstring(value,length));}GlobalUnlock(data);}}
    EmptyClipboard();CloseClipboard();
  }
  fail(L"actual terminal product error; completion unproven");state.terminal_error=true;
  PostMessageW(w,TDM_CLICK_BUTTON,IDCLOSE,0);
}
std::wstring details(HWND dialog){
  std::wstring result=text(dialog);
  EnumChildWindows(dialog,[](HWND child,LPARAM arg)->BOOL{
    wchar_t klass[64]{};GetClassNameW(child,klass,64);
    if(std::wstring(klass)==L"Static"){*reinterpret_cast<std::wstring*>(arg)+=L"\n"+text(child);}return TRUE;
  },reinterpret_cast<LPARAM>(&result));return result;
}
void click(HWND window,int id){
  const HWND button=ytec::test::find_control(window,id);
  if(button==nullptr || !IsWindowEnabled(button)){fail(L"expected own button unavailable");return;}
  if(window!=state.main){state.closing=window;SetActiveWindow(window);}
  PostMessageW(button,BM_CLICK,0,0);
}
bool choose(HWND combo,std::wstring_view prefix,std::wstring_view capacity){
  const LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=-1;
  for(int i=0;i<count;++i){
    const LRESULT length=SendMessageW(combo,CB_GETLBTEXTLEN,i,0);
    if(length<=0 || length>4096){continue;}
    std::vector<wchar_t> value(static_cast<std::size_t>(length)+1U,L'\0');SendMessageW(combo,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(value.data()));
    const std::wstring label=value.data();
    if(label.starts_with(prefix) && label.find(capacity)!=std::wstring::npos){if(found>=0){return false;}found=i;}
  }
  if(found<0){return false;}
  SendMessageW(combo,CB_SETCURSEL,found,0);SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(combo),CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));return true;
}
bool target_completed(){
  auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();const auto report=provider->enumerate();
  if(!report || !report.value().issues.empty()){return false;}
  if(std::count_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";})!=1){return false;}
  const auto target=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";});
  return target->size_bytes==51539607552ULL && !target->is_system_disk &&
      target->partition_style==ytec::diskmodel::PartitionStyle::mbr && target->partitions.size()==3U &&
      target->offline.value_or(false) && !target->disk_identifier.empty() && target->disk_identifier!=state.source_identifier;
}
void CALLBACK tick(HWND,UINT,UINT_PTR,DWORD){
  if(state.failed){if(state.terminal_error && state.main!=nullptr && IsWindowEnabled(state.main)){PostMessageW(state.main,WM_CLOSE,0,0);}return;}
  if(GetTickCount64()-state.start>45U*60U*1000U){fail(L"observation deadline; writer/process preserved");return;}
  if(state.closing!=nullptr){if(IsWindow(state.closing)){return;}state.closing=nullptr;}
  std::vector<HWND> windows;
  EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM p)->BOOL{
    DWORD pid{};GetWindowThreadProcessId(w,&pid);if(pid==GetCurrentProcessId() && IsWindowVisible(w)){reinterpret_cast<std::vector<HWND>*>(p)->push_back(w);}return TRUE;
  },reinterpret_cast<LPARAM>(&windows));
  for(const HWND w:windows){
    wchar_t klass[128]{};GetClassNameW(w,klass,128);
    if(std::wstring(klass)==L"YtecTsumugiDriveMainWindow"){state.main=w;continue;}
    if(std::wstring(klass)!=L"#32770"){continue;}
    const auto title=text(w);const auto body=details(w);
    if(title==L"Y-TEC Tsumugi Drive 安全ガイド"){event(L"GUIDE: "+body);PostMessageW(w,TDM_CLICK_BUTTON,IDCLOSE,0);return;}
    if(title==L"コピー先の安全確認 1/2" && !state.first &&
        body.find(L"コピー元: ディスク "+std::to_wstring(state.source_number)+L" / VMware")!=std::wstring::npos &&
        body.find(L"コピー先: ディスク "+std::to_wstring(state.target_number)+L" / VMware")!=std::wstring::npos &&
        body.find(L"40.0 GiB")!=std::wstring::npos && body.find(L"48.0 GiB")!=std::wstring::npos){
      state.first=true;event(L"REVIEW: "+body);click(w,IDYES);return;
    }
    if(title==L"消去対象の最終確認" && state.first && !state.typed &&
        text(ytec::test::find_control(w,IDC_CONFIRM_DETAILS)).find(L"作成先: ディスク "+std::to_wstring(state.target_number)+L" / VMware")!=std::wstring::npos &&
        text(ytec::test::find_control(w,IDC_CONFIRM_DETAILS)).find(L"48.0 GiB")!=std::wstring::npos &&
        text(ytec::test::find_control(w,IDC_CONFIRM_DETAILS)).find(L"MBR 維持 / 起動情報は新規再構築")!=std::wstring::npos){
      SetWindowTextW(ytec::test::find_control(w,IDC_CONFIRM_EDIT),L"OK");
      if(!IsWindowEnabled(ytec::test::find_control(w,IDOK))){fail(L"typed confirmation not accepted");return;}
      state.typed=true;event(L"FINAL: exact owned 48GiB target and MBR system source; actual typed OK");click(w,IDOK);return;
    }
    if(title==L"検証完了・換装待ち" && state.typed && body.find(L"コピー先: ディスク "+std::to_wstring(state.target_number))!=std::wstring::npos &&
        body.find(L"検証完了・換装待ち（オフライン）")!=std::wstring::npos){
      state.completed=true;state.native_final_valid=target_completed();event(L"COMPLETE: "+body);
      event(state.native_final_valid?L"NATIVE FINAL: renewed MBR, 3 partitions, offline":L"NATIVE FINAL: FAIL; native final layout/offline unproven");
      struct Find {HWND button{};int count{};} found;
      EnumChildWindows(w,[](HWND c,LPARAM arg)->BOOL{
        wchar_t kind[64]{};GetClassNameW(c,kind,64);if(std::wstring(kind)==L"Button"){
          auto* data=reinterpret_cast<Find*>(arg);++data->count;if(text(c)==L"OK" && IsWindowEnabled(c)){data->button=c;}}
        return TRUE;
      },reinterpret_cast<LPARAM>(&found));
      if(found.count!=1 || found.button==nullptr){fail(L"completion sole OK missing");return;}
      state.closing=w;SetActiveWindow(w);PostMessageW(found.button,BM_CLICK,0,0);return;
    }
    if(state.completed && title==L"完了後の動作"){event(L"ACTION: cancel optional power request");PostMessageW(w,TDM_CLICK_BUTTON,IDCANCEL,0);return;}
    // Native TaskDialog child IDs need not equal the button command IDs.
    if(title==L"クローンを完了できませんでした" || title==L"クローンを安全に取り消しました" ||
        (!state.typed && ytec::test::find_control(w,3201)!=nullptr)){capture_terminal_error(w);return;}
    fail(L"unexpected own modal; left without acknowledgement: "+body);return;
  }
  if(state.main==nullptr || !IsWindowEnabled(state.main)){return;}
  if(state.completed){event(L"ACTION: close completed own product window");PostMessageW(state.main,WM_CLOSE,0,0);return;}
  if(!state.configured){
    if(state.configure_started==0U){state.configure_started=GetTickCount64();}
    if(GetTickCount64()-state.configure_started>15000U){fail(L"owned source/target selection unavailable: "+details(state.main));state.terminal_error=true;return;}
    SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(100,BN_CLICKED),0);
    if(!choose(ytec::test::find_control(state.main,201),L"ディスク "+std::to_wstring(state.source_number)+L"  ",L"40.0 GiB") || !choose(ytec::test::find_control(state.main,202),L"ディスク "+std::to_wstring(state.target_number)+L"  ",L"48.0 GiB")){return;}
    state.configured=true;event(L"ACTION: choose stable-owned system40GiB and owned incomplete MBR target48GiB; current native numbers");return;
  }
  const HWND action=ytec::test::find_control(state.main,203);
  if(!state.started && IsWindowEnabled(action)){state.started=true;event(L"ACTION: actual product clone safety review");click(state.main,203);}
  else if(!state.started && GetTickCount64()-state.configure_started>15000U){fail(L"actual source/target action disabled: "+details(state.main));state.terminal_error=true;}
}
void preflight(){
  std::vector<wchar_t> module(32768U,L'\0');const DWORD n=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
  check(n>0U && n<module.size() && CompareStringOrdinal(module.data(),-1,L"R:\\Y-TEC-Test\\System-Window-Package-v1094\\system-clone-fixture-v1094.exe",-1,TRUE)==CSTR_EQUAL,"exact isolated system VM executable");
  HANDLE token{};check(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)!=FALSE,"query actual VM token");TOKEN_ELEVATION elevation{};DWORD returned{};
  const BOOL queried=GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&returned);CloseHandle(token);
  check(queried && elevation.TokenIsElevated!=0U,"actual elevated VM token required; no UAC bypass");
  check(std::filesystem::is_directory(kRoot) && !std::filesystem::exists(std::filesystem::path(kRoot)/L"clone-result.json"),"fresh own system output root");
  std::ifstream marker(L"C:\\Y-TEC-Test\\System-Corpus-v247\\owned-source.txt",std::ios::binary);const std::string value((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>());
  check(value=="Y-TEC VM14 owned synthetic system clone source v247","owned synthetic system marker");
  auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();auto report=provider->enumerate();check(report && report.value().issues.empty(),"actual read-only native inventory");
  auto source_number=ytec::diskmodel::query_single_disk_number_for_local_path(L"C:\\Y-TEC-Test\\System-Corpus-v247");
  auto output_number=ytec::diskmodel::query_single_disk_number_for_local_path(kRoot);check(source_number && output_number,"native path domain proof");
  const auto source=std::find_if(report.value().disks.begin(),report.value().disks.end(),[&](const auto& d){return d.disk_number==source_number.value();});
  check(std::count_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";})==1,"unique owned new target");
  const auto target=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="beac29d2";});
  check(source!=report.value().disks.end() && target!=report.value().disks.end(),"exact owned system pair");
  check(source->size_bytes==42949672960ULL && source->is_system_disk && source->model.find(L"VMware")!=std::wstring::npos &&
      source->partition_style==ytec::diskmodel::PartitionStyle::mbr && source->partitions.size()==3U,"expected original synthetic MBR system source");
  check(target->size_bytes==51539607552ULL && !target->is_system_disk && target->model.find(L"VMware")!=std::wstring::npos &&
      target->partition_style==ytec::diskmodel::PartitionStyle::mbr && target->partitions.size()==3U &&
      target->offline==true && target->read_only==false,"offline writable owned incomplete 48GiB MBR target");
  for(std::size_t i=0;i<3U;++i)
    check(target->partitions[i].offset_bytes==source->partitions[i].offset_bytes &&
        target->partitions[i].size_bytes==source->partitions[i].size_bytes &&
        target->partitions[i].style==ytec::diskmodel::PartitionStyle::mbr,
        "owned incomplete target must match the independently observed exact clone layout");
  check(output_number.value()!=source->disk_number && output_number.value()!=target->disk_number,"separate source/target/log-runtime domains");
  state.source_number=source->disk_number;state.target_number=target->disk_number;
  state.source_identifier=source->disk_identifier;
}
}
int wmain(){
  try{
    preflight();state.log.open(std::filesystem::path(kRoot)/L"clone-events.log",std::ios::binary);check(state.log.good(),"own events output");
    state.start=GetTickCount64();const UINT_PTR timer=SetTimer(nullptr,0,200,tick);check(timer!=0U,"own thread timer");
    const int exit=ytec_product_main_entry(GetModuleHandleW(nullptr),nullptr,GetCommandLineW(),SW_SHOWNORMAL);KillTimer(nullptr,timer);
    const bool passed=exit==0 && state.configured && state.first && state.typed && state.completed && state.native_final_valid && !state.failed;
    std::ofstream output(std::filesystem::path(kRoot)/L"clone-result.json",std::ios::binary);
    output<<"{\"passed\":"<<(passed?"true":"false")<<",\"productExit\":"<<exit<<",\"scope\":\"Actual main-window Windows VSS MBR system clone; owned VM40GiB source to owned incomplete48GiB MBR target\"}";
    output.flush();check(output.good() && passed,"actual clone acceptance incomplete");return 0;
  }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
