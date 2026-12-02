// Explicit offline VM integration. Compiles the unchanged product main.cpp
// with only its entrypoint renamed. Operates windows belonging to this thread
// and process; no acceptance-mode overrides, external windows, or raw writes.
// Missing driver transmission, admission refusal, failed media execution, or
// a false completion without a published ISO/manifest must fail this test.
#include "ytec/diskmodel/physical_disk.h"
#include "resource.h"
#include <windows.h>
#include "windows_main_controls.h"
#include <commctrl.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

// windows.h declares the target-renamed entrypoint with the SDK's SAL contract.
namespace {
const wchar_t* kRoot=L"R:\\Y-TEC-Test\\Main-Media-v97";
const wchar_t* kIso=L"R:\\Y-TEC-Test\\Main-Media-v97\\main-reviewed.iso";
const wchar_t* kExecutable=L"C:\\Y-TEC-Test\\Main-Window-Package-v97\\main-media-fixture.exe";
int expected_driver_count=1;
struct State {
  HWND main{},awaiting_close{},diagnostic_window{};
  ULONGLONG diagnostic_after{};
  bool configured{},environment_requested{},environment_confirmed{},requested{},driver{},review{},final{},completed{},failed{};
  std::wstring action_label;
  ULONGLONG started{};
  std::ofstream events;
} state;
void require(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
std::wstring text(HWND window){
  const int length=GetWindowTextLengthW(window);
  if(length<=0 || length>32768){return {};}
  std::wstring value(static_cast<std::size_t>(length)+1U,L'\0');
  const int copied=GetWindowTextW(window,value.data(),length+1);
  value.resize(static_cast<std::size_t>(std::max(0,copied)));return value;
}
std::string utf8(const std::wstring& value){
  const int count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  if(count<=0){return {};}
  std::string result(static_cast<std::size_t>(count),'\0');
  WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);return result;
}
std::wstring dialog_text(HWND dialog){
  std::wstring result=text(dialog);
  EnumChildWindows(dialog,[](HWND child,LPARAM argument)->BOOL {
    auto* value=reinterpret_cast<std::wstring*>(argument);
    wchar_t klass[64]{};GetClassNameW(child,klass,64);
    // Capture only static labels, never password/edit controls.
    if(std::wstring(klass)==L"Static" || std::wstring(klass)==L"DirectUIHWND"){
      *value+=L"\n"+text(child);
    }return TRUE;
  },reinterpret_cast<LPARAM>(&result));return result;
}
void event(const std::wstring& value){state.events<<utf8(value)<<'\n';state.events.flush();}
std::vector<HWND> own_windows(){
  std::vector<HWND> result;
  EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM argument)->BOOL{
    DWORD process{};GetWindowThreadProcessId(window,&process);
    if(process==GetCurrentProcessId() && IsWindowVisible(window)){
      reinterpret_cast<std::vector<HWND>*>(argument)->push_back(window);
    }return TRUE;
  },reinterpret_cast<LPARAM>(&result));return result;
}
void fail(const std::wstring& reason){
  if(!state.failed){event(L"FAIL: "+reason);state.failed=true;}
  // Preserve running writer/process state for diagnosis; do not kill a
  // process, dismiss an unknown warning, or invent confirmation authority.
}
void command(HWND window,int id){
  HWND button=ytec::test::find_control(window,id);
  // The observed Win10 MB_OK dialog exposes its sole OK control as ID 2,
  // rather than IDOK. Resolve only that actual single-button information
  // dialog; never map Cancel to approval on review/Yes-No/safety dialogs.
  const auto title=text(window);
  if(button==nullptr && id==IDOK &&
      (title==L"レスキューメディア作成前診断" || title==L"レスキューISOの作成完了")){
    struct Buttons {HWND ok{};int count{};} buttons;
    EnumChildWindows(window,[](HWND child,LPARAM parameter)->BOOL{
      wchar_t klass[64]{};GetClassNameW(child,klass,64);
      if(std::wstring(klass)==L"Button"){
        auto* found=reinterpret_cast<Buttons*>(parameter);++found->count;
        if(text(child)==L"OK" && IsWindowEnabled(child)){found->ok=child;}
      }return TRUE;
    },reinterpret_cast<LPARAM>(&buttons));
    if(buttons.count==1 && buttons.ok!=nullptr){
      button=buttons.ok;event(L"ACTION: click sole actual OK control id="+std::to_wstring(GetDlgCtrlID(button)));
    }
  }
  if(button==nullptr || !IsWindowEnabled(button)){
    state.diagnostic_window=window;state.diagnostic_after=GetTickCount64()+1000U;
    event(L"DIAGNOSTIC: button id="+std::to_wstring(id)+L" exists="+std::to_wstring(button!=nullptr)+L" enabled="+std::to_wstring(button!=nullptr && IsWindowEnabled(button)!=FALSE));
    EnumChildWindows(window,[](HWND child,LPARAM)->BOOL{
      wchar_t name[128]{};GetClassNameW(child,name,128);
      const std::wstring klass=name;
      event(L"CONTROL: class="+klass+L" id="+std::to_wstring(GetDlgCtrlID(child))+
          L" enabled="+std::to_wstring(IsWindowEnabled(child)!=FALSE)+
          L" visible="+std::to_wstring(IsWindowVisible(child)!=FALSE)+
          (klass==L"Button"?L" label="+text(child):L""));return TRUE;
    },0);
    fail(L"expected own enabled button missing");return;
  }
  wchar_t klass[64]{};GetClassNameW(window,klass,64);
  if(std::wstring(klass)==L"#32770"){state.awaiting_close=window;SetActiveWindow(window);}
  PostMessageW(button,BM_CLICK,0,0);
}
void CALLBACK tick(HWND,UINT,UINT_PTR,DWORD){
  if(state.failed){
    if(state.diagnostic_window!=nullptr && GetTickCount64()>=state.diagnostic_after){
      event(L"LATE DIAGNOSTIC: same own modal after construction delay");
      EnumChildWindows(state.diagnostic_window,[](HWND child,LPARAM)->BOOL{
        wchar_t name[128]{};GetClassNameW(child,name,128);const std::wstring klass=name;
        event(L"LATE CONTROL: class="+klass+L" id="+std::to_wstring(GetDlgCtrlID(child))+
            L" enabled="+std::to_wstring(IsWindowEnabled(child)!=FALSE)+
            (klass==L"Button"?L" label="+text(child):L""));return TRUE;
      },0);state.diagnostic_window=nullptr;
    }return;
  }
  if(GetTickCount64()-state.started>20U*60U*1000U){fail(L"bounded observation deadline; no forced termination");return;}
  if(state.awaiting_close!=nullptr){
    if(IsWindow(state.awaiting_close)){return;}
    state.awaiting_close=nullptr;
  }
  auto windows=own_windows();
  for(const HWND window:windows){
    wchar_t klass[128]{};GetClassNameW(window,klass,128);
    if(std::wstring(klass)==L"YtecTsumugiDriveMainWindow"){state.main=window;continue;}
    if(ytec::test::find_control(window,IDC_DRIVER_LIST)!=nullptr){
      if(state.driver || !IsWindowEnabled(ytec::test::find_control(window,IDC_DRIVER_CURRENT_SCAN))){return;}
      const HWND list=ytec::test::find_control(window,IDC_DRIVER_LIST);
      const int count=ListView_GetItemCount(list);
      for(int i=0;i<count;++i){ListView_SetCheckState(list,i,FALSE);}
      if(expected_driver_count==0){
        state.driver=true;event(L"ACTION: explicit Add no drivers; checked count=0");
        command(window,IDC_DRIVER_NONE);return;
      }
      int selected{};
      for(int i=0;i<count && selected<expected_driver_count;++i){
        ListView_SetCheckState(list,i,TRUE);
        if(ListView_GetCheckState(list,i)){++selected;}
      }
      int checked{};for(int j=0;j<count;++j){checked+=ListView_GetCheckState(list,j)?1:0;}
      if(selected!=expected_driver_count || checked!=expected_driver_count || !IsWindowEnabled(ytec::test::find_control(window,IDOK))){
        fail(L"picker did not retain the exact requested selectable driver count");return;
      }
      state.driver=true;event(L"ACTION: actual current-PC picker, checked count="+std::to_wstring(checked));
      command(window,IDOK);return;
    }
    if(std::wstring(klass)!=L"#32770"){continue;}
    const auto title=text(window);const auto body=dialog_text(window);
    if(title==L"Y-TEC Tsumugi Drive 安全ガイド" || title==L"Y-TEC Tsumugi Drive Safety Guide"){
      event(L"GUIDE: "+body);
      PostMessageW(window,TDM_CLICK_BUTTON,IDCLOSE,0);return;
    }
    if(title==L"レスキューメディア作成前診断" && state.environment_requested && !state.environment_confirmed &&
        body.find(L"ADK Deployment Tools: 10.1.26100.9457")!=std::wstring::npos &&
        body.find(L"メディア作成ゲート: 許可")!=std::wstring::npos &&
        body.find(L"この確認ではメディアを作成していません。")!=std::wstring::npos){
      state.environment_confirmed=true;event(L"PREFLIGHT: "+body);command(window,IDOK);return;
    }
    if(title==L"レスキューメディアの作成内容" && state.driver && !state.review &&
        body.find(kIso)!=std::wstring::npos && body.find(L"ISO")!=std::wstring::npos){
      state.review=true;event(L"REVIEW: "+body);command(window,IDOK);return;
    }
    if(title==L"レスキューISOの最終確認" && state.review && !state.final &&
        body.find(kIso)!=std::wstring::npos &&
        body.find(L"追加するドライバー: "+std::to_wstring(expected_driver_count)+L"件。")!=std::wstring::npos &&
        ytec::test::find_control(window,IDYES)!=nullptr && ytec::test::find_control(window,IDNO)!=nullptr){
      state.final=true;event(L"FINAL: "+body);command(window,IDYES);return;
    }
    if(title==L"レスキューISOの作成完了" && state.final &&
        body.find(kIso)!=std::wstring::npos && body.find(L"SHA-256")!=std::wstring::npos &&
        std::filesystem::is_regular_file(kIso) && std::filesystem::file_size(kIso)>0U &&
        std::filesystem::is_regular_file(std::wstring(kIso)+L".manifest.json")){
      state.completed=true;event(L"COMPLETE: "+body);command(window,IDOK);return;
    }
    if(state.completed && (title==L"完了後の動作" || title==L"Action after completion")){
      event(L"ACTION: cancel optional post-completion power choice; no power request");
      PostMessageW(window,TDM_CLICK_BUTTON,IDCANCEL,0);return;
    }
    fail(L"unexpected modal; preserved without acknowledgement: "+body);return;
  }
  if(state.main==nullptr || !IsWindowEnabled(state.main)){return;}
  if(state.completed){
    event(L"ACTION: close completed own main window normally");
    PostMessageW(state.main,WM_CLOSE,0,0);return;
  }
  if(!state.configured){
    state.configured=true;event(L"ACTION: navigate own main to media; set ISO kind and fixed fresh output");
    SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(104,BN_CLICKED),0);
    const HWND kind=ytec::test::find_control(state.main,205);
    const auto count=SendMessageW(kind,CB_GETCOUNT,0,0);
    int iso_index=-1;
    for(int i=0;i<count;++i){
      wchar_t item[256]{};
      if(SendMessageW(kind,CB_GETLBTEXTLEN,i,0)>=255){continue;}
      SendMessageW(kind,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(item));
      if(std::wstring(item).find(L"ISO")!=std::wstring::npos){iso_index=i;break;}
    }
    if(iso_index<0){fail(L"ISO choice unavailable");return;}
    SendMessageW(kind,CB_SETCURSEL,iso_index,0);
    SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(205,CBN_SELCHANGE),reinterpret_cast<LPARAM>(kind));
    SetWindowTextW(ytec::test::find_control(state.main,207),kIso);return;
  }
  const HWND action=ytec::test::find_control(state.main,203);
  const auto label=text(action);
  if(label!=state.action_label){state.action_label=label;event(L"STATE: primary action="+label);}
  if(!state.environment_requested && IsWindowEnabled(action) && label==L"作成環境を確認"){
    state.environment_requested=true;event(L"ACTION: actual read-only ADK environment preflight");
    command(state.main,203);return;
  }
  if(!state.requested && IsWindowEnabled(action) && label==L"作成内容を確認"){
    state.requested=true;event(L"ACTION: click actual product creation review");command(state.main,203);
  }
}
void preflight(){
  std::vector<wchar_t> executable(32768U,L'\0');
  const DWORD length=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
  require(length>0U && length<executable.size() && CompareStringOrdinal(executable.data(),-1,kExecutable,-1,TRUE)==CSTR_EQUAL,"exact isolated VM test-package executable required");
  require(std::filesystem::is_directory(kRoot) && !std::filesystem::exists(kIso) &&
      !std::filesystem::exists(std::wstring(kIso)+L".manifest.json") &&
      !std::filesystem::exists(std::filesystem::path(kRoot)/L"main-result.json"),"fresh fixed synthetic fixture required");
  HANDLE raw{};require(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)!=FALSE,"query token");
  TOKEN_ELEVATION elevation{};DWORD returned{};
  const BOOL queried=GetTokenInformation(raw,TokenElevation,&elevation,sizeof(elevation),&returned);CloseHandle(raw);
  require(queried && elevation.TokenIsElevated!=0U,"actual elevated VM token; no UAC bypass");
  wchar_t label[64]{};
  require(GetVolumeInformationW(L"R:\\",label,64,nullptr,nullptr,nullptr,nullptr,0) && std::wstring(label)==L"YTEC-ADK-SCRATCH","owned scratch label");
  std::ifstream marker(L"R:\\ytec-owned-scratch-v53.txt",std::ios::binary);
  const std::string contents((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>());
  require(contents=="Y-TEC isolated VM14 synthetic media scratch v53","exact scratch ownership marker");
  auto number=ytec::diskmodel::query_single_disk_number_for_local_path(kRoot);
  require(number.has_value(),"single scratch disk mapping");
  auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();auto report=provider->enumerate();
  require(report && report.value().issues.empty(),"read-only native inventory");
  const auto found=std::find_if(report.value().disks.begin(),report.value().disks.end(),[&](const auto& disk){return disk.disk_number==number.value();});
  require(found!=report.value().disks.end() && found->size_bytes==8ULL*1024U*1024U*1024U && !found->is_system_disk &&
      found->model.find(L"VMware")!=std::wstring::npos && found->partition_style==ytec::diskmodel::PartitionStyle::gpt &&
      CompareStringOrdinal(found->disk_identifier.c_str(),-1,L"{29f4c088-ac07-499f-a23d-4d18ebeb79aa}",-1,TRUE)==CSTR_EQUAL &&
      found->offline.has_value() && !*found->offline && found->read_only.has_value() && !*found->read_only,"exact non-system writable VM scratch identity");
}
}
int wmain(int argc,wchar_t* argv[]){
  try{
    require(argc==1 || argc==2,"only a fixed isolated VM case is accepted");
    if(argc==2){
      const std::wstring choice=argv[1];
      kExecutable=L"C:\\Y-TEC-Test\\Main-Window-Package-v97\\main-media-matrix-v112.exe";
      if(choice==L"no-driver"){
        expected_driver_count=0;kRoot=L"R:\\Y-TEC-Test\\Main-Matrix-v112-none";
        kIso=L"R:\\Y-TEC-Test\\Main-Matrix-v112-none\\main-reviewed.iso";
      }else if(choice==L"current-two"){
        expected_driver_count=2;kRoot=L"R:\\Y-TEC-Test\\Main-Matrix-v112-two";
        kIso=L"R:\\Y-TEC-Test\\Main-Matrix-v112-two\\main-reviewed.iso";
      }else if(choice==L"current-one"){
        expected_driver_count=1;kRoot=L"R:\\Y-TEC-Test\\Main-Matrix-v112-one";
        kIso=L"R:\\Y-TEC-Test\\Main-Matrix-v112-one\\main-reviewed.iso";
      }else{throw std::runtime_error("unknown isolated VM test case");}
    }
    preflight();state.events.open(std::filesystem::path(kRoot)/L"main-events.log",std::ios::binary);
    require(state.events.good(),"open fixture events");state.started=GetTickCount64();
    const UINT_PTR timer=SetTimer(nullptr,0,200,tick);require(timer!=0U,"own UI-thread timer");
    const int product_exit=ytec_product_main_entry(GetModuleHandleW(nullptr),nullptr,GetCommandLineW(),SW_SHOWNORMAL);
    KillTimer(nullptr,timer);
    const bool passed=product_exit==0 && state.configured && state.environment_confirmed && state.requested && state.driver && state.review && state.final && state.completed && !state.failed;
    std::ofstream receipt(std::filesystem::path(kRoot)/L"main-result.json",std::ios::binary);
    receipt<<"{\"passed\":"<<(passed?"true":"false")<<",\"productExit\":"<<product_exit
        <<",\"expectedDriverCount\":"<<expected_driver_count
        <<",\"scope\":\"Actual unchanged main-window ISO flow; explicit no-driver or checked current-PC packages; excludes USB/manufacturer/other operations\"}";
    receipt.flush();require(receipt.good(),"write fixture receipt");require(passed,"actual main-window flow incomplete");return 0;
  }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
