// Explicit VM-only encrypted image -> complete verification -> data restore.
// Operates its own actual product windows and retains an ephemeral test secret
// in memory only. Does not replace product checks or register host CTest.
#include "ytec/diskmodel/physical_disk.h"
#include "resource.h"
#include "ytec/windowsapp/resume_slot_product.h"
#include <windows.h>
#include "windows_main_controls.h"
#include <commctrl.h>
#include <commdlg.h>
#include <bcrypt.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace {
constexpr wchar_t kRoot[]=L"R:\\Y-TEC-Test\\Image-Restore-v204";
constexpr wchar_t kImage[]=L"R:\\Y-TEC-Test\\Image-Restore-v204\\encrypted.tsumugi";
struct State {
  DWORD source_number{},target_number{};
  HWND main{},closing{};ULONGLONG started{};std::ofstream log;std::wstring secret;bool prewrite_abort{};
  bool configured{},create_started{},whole{},save{},encryption{},password_create{},create_review{},created{};
  bool restore_navigation{},open{},password_verify{},verified{},restore_started{},restore_review{},typed{},password_restore{},restored{},failed{};
  ~State(){if(!secret.empty()){SecureZeroMemory(secret.data(),secret.size()*sizeof(wchar_t));}}
} state;
std::wstring source_label(){return L"ディスク "+std::to_wstring(state.source_number);}
std::wstring target_label(){return L"ディスク "+std::to_wstring(state.target_number);}
void check(bool value,const char* why){if(!value){throw std::runtime_error(why);}}
std::wstring text(HWND w){const int n=GetWindowTextLengthW(w);if(n<=0 || n>32768){return {};}
  std::wstring value(static_cast<std::size_t>(n)+1U,L'\0');const int copied=GetWindowTextW(w,value.data(),n+1);value.resize(static_cast<std::size_t>(std::max(0,copied)));return value;}
std::string utf8(const std::wstring& value){const int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);if(n<=0){return {};}
  std::string out(static_cast<std::size_t>(n),'\0');WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),out.data(),n,nullptr,nullptr);return out;}
void event(const std::wstring& value){state.log<<utf8(value)<<'\n';state.log.flush();}
void fail(const std::wstring& value){state.failed=true;event(L"FAIL: "+value);}
std::wstring details(HWND w){std::wstring value=text(w);EnumChildWindows(w,[](HWND c,LPARAM p)->BOOL{wchar_t name[64]{};GetClassNameW(c,name,64);
  if(std::wstring(name)==L"Static"){*reinterpret_cast<std::wstring*>(p)+=L"\n"+text(c);}return TRUE;},reinterpret_cast<LPARAM>(&value));return value;}
void click(HWND w,int id){const HWND button=ytec::test::find_control(w,id);if(button==nullptr || !IsWindowEnabled(button)){fail(L"expected own button unavailable");return;}
  if(w!=state.main){state.closing=w;SetActiveWindow(w);}PostMessageW(button,BM_CLICK,0,0);}
void info_ok(HWND w){struct Find{HWND ok{};int count{};} found;EnumChildWindows(w,[](HWND c,LPARAM p)->BOOL{wchar_t klass[64]{};GetClassNameW(c,klass,64);
  if(std::wstring(klass)==L"Button"){auto* d=reinterpret_cast<Find*>(p);++d->count;if(text(c)==L"OK" && IsWindowEnabled(c)){d->ok=c;}}return TRUE;},reinterpret_cast<LPARAM>(&found));
  if(found.count!=1 || found.ok==nullptr){fail(L"known information dialog lacks unique OK");return;}state.closing=w;SetActiveWindow(w);PostMessageW(found.ok,BM_CLICK,0,0);}
bool choose(HWND combo,const std::wstring& prefix,const std::wstring& contains){const LRESULT count=SendMessageW(combo,CB_GETCOUNT,0,0);int found=-1;
  for(int i=0;i<count;++i){const LRESULT n=SendMessageW(combo,CB_GETLBTEXTLEN,i,0);if(n<=0 || n>4096){continue;}
    std::vector<wchar_t> s(static_cast<std::size_t>(n)+1U,L'\0');SendMessageW(combo,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(s.data()));const std::wstring label=s.data();
    if(label.starts_with(prefix) && label.find(contains)!=std::wstring::npos){if(found>=0){return false;}found=i;}}
  if(found<0){return false;}SendMessageW(combo,CB_SETCURSEL,found,0);SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(combo),CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));return true;}
bool file_dialog(HWND w){
  HWND filename{};struct Find{HWND edit{};int count{};} found;
    EnumChildWindows(w,[](HWND c,LPARAM p)->BOOL{wchar_t name[64]{};GetClassNameW(c,name,64);
      const int id=GetDlgCtrlID(c);
      if((id==1001 || id==1148 || id==1152) && std::wstring(name)==L"Edit"){auto* f=reinterpret_cast<Find*>(p);f->edit=c;++f->count;}return TRUE;},reinterpret_cast<LPARAM>(&found));
  if(found.count==1){filename=found.edit;}
  else if(found.count==0){filename=ytec::test::find_control(w,1152);
    if(filename==nullptr){COMBOBOXINFO info{};info.cbSize=sizeof(info);const HWND combo=ytec::test::find_control(w,1148);
      if(combo!=nullptr && GetComboBoxInfo(combo,&info)){filename=info.hwndItem;}}}
  if(filename!=nullptr){wchar_t name[64]{};GetClassNameW(filename,name,64);
    if(std::wstring(name)!=L"Edit"){filename=nullptr;}else{event(L"OWN FILENAME: actual Edit id="+std::to_wstring(GetDlgCtrlID(filename)));}}
  if(filename==nullptr){
    EnumChildWindows(w,[](HWND c,LPARAM)->BOOL{wchar_t name[64]{};GetClassNameW(c,name,64);
      event(L"OWN FILE DIALOG CONTROL: id="+std::to_wstring(GetDlgCtrlID(c))+L" class="+name);return TRUE;},0);
    fail(L"known common-dialog filename control missing");state.prewrite_abort=true;click(w,IDCANCEL);return false;}
  SetActiveWindow(w);SetFocus(filename);
  SendMessageW(filename,EM_SETSEL,0,-1);SendMessageW(filename,WM_CLEAR,0,0);
  for(const wchar_t character:kImage){if(character!=L'\0'){SendMessageW(filename,WM_CHAR,character,1);}}
  if(text(filename)!=kImage){fail(L"actual filename edit did not accept fixed path: "+text(filename));state.prewrite_abort=true;click(w,IDCANCEL);return false;}
  event(L"ACTION: fixed own common-dialog image path");click(w,IDOK);return true;
}
void enter_password(HWND w,bool twice){
  const HWND edit=ytec::test::find_control(w,IDC_PASSWORD_EDIT);if(edit==nullptr){fail(L"expected product password edit missing");return;}
  SetWindowTextW(edit,state.secret.c_str());if(twice){SetWindowTextW(ytec::test::find_control(w,IDC_PASSWORD_CONFIRM_EDIT),state.secret.c_str());}
  if(!IsWindowEnabled(ytec::test::find_control(w,IDOK))){fail(L"ephemeral password rejected by actual UI");return;}
  event(L"ACTION: enter ephemeral secret in actual masked controls; value omitted");click(w,IDOK);
}
void capture_terminal_error(HWND w){
  // The actual main-window completion handler has joined the worker before
  // presenting this error. Copy only its production-masked support details.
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
  fail(L"actual product terminal error; completion unproven");state.prewrite_abort=true;
  PostMessageW(w,TDM_CLICK_BUTTON,IDCLOSE,0);
}
bool target_completed(){
  auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();const auto report=provider->enumerate();
  if(!report || !report.value().issues.empty()){return false;}
  const auto count=std::count_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="6a63d278";});
  if(count!=1){return false;}
  const auto target=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="6a63d278";});
  return target->disk_number==state.target_number && target->size_bytes==4294967296ULL && !target->is_system_disk &&
    target->partition_style==ytec::diskmodel::PartitionStyle::gpt && target->partitions.size()==2U &&
    target->offline.has_value() && *target->offline && !target->disk_identifier.empty() &&
    CompareStringOrdinal(target->disk_identifier.c_str(),-1,L"{044debb8-02c3-4655-bdd7-74d759108d90}",-1,TRUE)!=CSTR_EQUAL;
}
void CALLBACK tick(HWND,UINT,UINT_PTR,DWORD){
  if(state.failed){if(state.prewrite_abort && state.main!=nullptr && IsWindowEnabled(state.main)){PostMessageW(state.main,WM_CLOSE,0,0);}return;}if(GetTickCount64()-state.started>30U*60U*1000U){fail(L"bounded observation deadline; no process kill");return;}
  if(state.closing!=nullptr){if(IsWindow(state.closing)){return;}state.closing=nullptr;}
  std::vector<HWND> windows;EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM p)->BOOL{DWORD pid{};GetWindowThreadProcessId(w,&pid);
    if(pid==GetCurrentProcessId() && IsWindowVisible(w)){reinterpret_cast<std::vector<HWND>*>(p)->push_back(w);}return TRUE;},reinterpret_cast<LPARAM>(&windows));
  for(const HWND w:windows){wchar_t klass[128]{};GetClassNameW(w,klass,128);if(std::wstring(klass)==L"YtecTsumugiDriveMainWindow"){state.main=w;continue;}
    if(std::wstring(klass)!=L"#32770"){continue;}const auto title=text(w);const auto body=details(w);
    if(title==L"Y-TEC Tsumugi Drive 安全ガイド"){event(L"GUIDE");PostMessageW(w,TDM_CLICK_BUTTON,IDCLOSE,0);return;}
    if(title==L"イメージ対象の選択" && !state.whole && body.find(L"ディスク全体")!=std::wstring::npos){state.whole=true;event(L"ACTION: explicit whole-disk image");click(w,IDYES);return;}
    if(title==L"新しいバックアップイメージの保存先" && state.whole && !state.save){state.save=true;file_dialog(w);return;}
    if(title==L"イメージ暗号化" && state.save && !state.encryption){state.encryption=true;event(L"ACTION: choose actual encrypted image");click(w,IDYES);return;}
    if(title==L"イメージを暗号化" && state.encryption && !state.password_create){state.password_create=true;enter_password(w,true);return;}
    if(title==L"オンラインイメージの確認" && state.password_create && !state.create_review && body.find(kImage)!=std::wstring::npos &&
        body.find(source_label()+L" / VMware")!=std::wstring::npos && body.find(L"暗号化: あり")!=std::wstring::npos && body.find(L"完全")!=std::wstring::npos){
      state.create_review=true;event(L"CREATE REVIEW: "+body);click(w,IDYES);return;}
    if(title==L"オンラインイメージの確認" && state.password_create && !state.create_review){
      fail(L"actual pre-write review differs from fixed image plan");state.prewrite_abort=true;click(w,IDNO);return;}
    if(title==L"Y-TEC Tsumugi Drive" && state.create_review && !state.created && body.find(kImage)!=std::wstring::npos &&
        body.find(L"VSS Snapshot削除後の確定: 完了")!=std::wstring::npos && body.find(L"完成前の追加全走査: 合格")!=std::wstring::npos && std::filesystem::is_regular_file(kImage)){
      state.created=true;event(L"IMAGE COMPLETE: "+body);info_ok(w);return;}
    if(title==L"Y-TEC Tsumugi Drive" && state.create_review && !state.created){capture_terminal_error(w);return;}
    if(state.created && title==L"完了後の動作"){event(L"ACTION: cancel optional power request");PostMessageW(w,TDM_CLICK_BUTTON,IDCANCEL,0);return;}
    if(title==L"完全検証する.tsumugiイメージを選択" && state.restore_navigation && !state.open){state.open=true;file_dialog(w);return;}
    if(title==L"暗号化イメージの完全検証" && state.open && !state.password_verify){state.password_verify=true;enter_password(w,false);return;}
    if(title==L"イメージ復元前の完全検証" && state.password_verify && !state.verified && body.find(L"完全検証に合格")!=std::wstring::npos){state.verified=true;event(L"VERIFY COMPLETE: "+body);info_ok(w);return;}
    if(title==L"復元先の最終確認 1/2" && state.verified && !state.restore_review && body.find(L"復元先: "+target_label()+L" / VMware")!=std::wstring::npos && body.find(L"4294967296 バイト / シリアル末尾: 6a63d278")!=std::wstring::npos){
      state.restore_review=true;event(L"RESTORE REVIEW: "+body);click(w,IDYES);return;}
    if(title==L"消去対象の最終確認" && state.restore_review && !state.typed &&
        text(ytec::test::find_control(w,IDC_CONFIRM_DETAILS)).find(L"復元先: "+target_label()+L" / VMware")!=std::wstring::npos && text(ytec::test::find_control(w,IDC_CONFIRM_DETAILS)).find(L"4294967296 バイト / シリアル末尾: 6a63d278")!=std::wstring::npos){
      SetWindowTextW(ytec::test::find_control(w,IDC_CONFIRM_EDIT),L"OK");if(!IsWindowEnabled(ytec::test::find_control(w,IDOK))){fail(L"restore typed OK not accepted");return;}
      state.typed=true;event(L"ACTION: actual uppercase OK for owned target only");click(w,IDOK);return;}
    if(title==L"暗号化イメージの復元" && state.typed && !state.password_restore){state.password_restore=true;enter_password(w,false);return;}
    if(title==L"復元と検証が完了しました" && state.password_restore &&
        body.find(L"復元した全データの読戻し検証と、最終パーティション表の確定が完了しました。復元先はオフラインで保持しています。")!=std::wstring::npos &&
        body.find(L"検証済みバイト数: ")!=std::wstring::npos && target_completed()){
      state.restored=true;event(L"RESTORE COMPLETE: "+body);info_ok(w);return;}
    if(title==L"復元が停止しました" && state.password_restore){capture_terminal_error(w);return;}
    fail(L"unexpected own modal; preserved without acknowledgement: "+body);return;
  }
  if(state.main==nullptr || !IsWindowEnabled(state.main)){return;}
  if(state.restored){event(L"ACTION: normal own product exit");PostMessageW(state.main,WM_CLOSE,0,0);return;}
  if(!state.configured){SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
    if(!choose(ytec::test::find_control(state.main,201),source_label()+L"  ",L"3.0 GiB") || !choose(ytec::test::find_control(state.main,215),L"",L"完全")){return;}
    state.configured=true;event(L"ACTION: identified synthetic source and complete creation verification");return;}
  if(!state.create_started && IsWindowEnabled(ytec::test::find_control(state.main,203))){state.create_started=true;click(state.main,203);return;}
  if(state.created && !state.restore_navigation){state.restore_navigation=true;SendMessageW(state.main,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);click(state.main,203);return;}
  if(state.verified && !state.restore_started){if(!choose(ytec::test::find_control(state.main,202),target_label()+L"  ",L"4.0 GiB")){return;}
    if(IsWindowEnabled(ytec::test::find_control(state.main,203))){state.restore_started=true;event(L"ACTION: actual whole-disk restore to identified mutated target");click(state.main,203);}}
}
void preflight(bool inspection=false){
  HANDLE token{};check(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)!=FALSE,"query actual token");
  TOKEN_ELEVATION elevation{};DWORD returned{};
  const BOOL queried=GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&returned);CloseHandle(token);
  check(queried && elevation.TokenIsElevated!=0U,"actual elevated VM token required; no UAC bypass");
  std::vector<wchar_t> module(32768U,L'\0');const DWORD n=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
  check(n>0U && n<module.size() && CompareStringOrdinal(module.data(),-1,L"C:\\Y-TEC-Test\\Main-Window-Package-v97\\image-restore-fixture-v212.exe",-1,TRUE)==CSTR_EQUAL,"exact VM-only executable");
  if(!inspection){check(std::filesystem::is_directory(kRoot) && !std::filesystem::exists(kImage) && !std::filesystem::exists(std::filesystem::path(kRoot)/L"image-restore-result.json"),"fresh fixed VM outputs");}
  std::ifstream marker(L"S:\\synthetic-corpus-v172\\owned-source.txt",std::ios::binary);const std::string value((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>());
  check(value=="Y-TEC VM14 fresh synthetic image source v172","exact synthetic source marker");
  auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();auto report=provider->enumerate();check(report && report.value().issues.empty(),"native inventory");
  const auto source=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return CompareStringOrdinal(d.disk_identifier.c_str(),-1,L"{044debb8-02c3-4655-bdd7-74d759108d90}",-1,TRUE)==CSTR_EQUAL;});
  check(std::count_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="6a63d278";})==1,"unique owned RAW target serial");
  const auto target=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return d.serial_suffix=="6a63d278";});
  check(source!=report.value().disks.end() && target!=report.value().disks.end(),"exact owned disk pair");
  state.source_number=source->disk_number;state.target_number=target->disk_number;
  check(source->size_bytes==3221225472ULL && target->size_bytes==4294967296ULL && !source->is_system_disk && !target->is_system_disk &&
      source->model.find(L"VMware")!=std::wstring::npos && target->model.find(L"VMware")!=std::wstring::npos &&
      CompareStringOrdinal(source->disk_identifier.c_str(),-1,L"{044debb8-02c3-4655-bdd7-74d759108d90}",-1,TRUE)==CSTR_EQUAL &&
      (inspection ? target_completed() :
          (target->partition_style==ytec::diskmodel::PartitionStyle::raw && target->partitions.empty())) &&
      target->offline.has_value() && *target->offline && source->serial_suffix=="c65d9c01" && target->serial_suffix=="6a63d278","exact GPT source and offline fresh RAW target");
  auto backing=ytec::diskmodel::query_single_disk_number_for_local_path(inspection?L"R:\\Y-TEC-Test\\Image-Window-Package-v179":kRoot);
  const auto output=std::find_if(report.value().disks.begin(),report.value().disks.end(),[](const auto& d){return CompareStringOrdinal(d.disk_identifier.c_str(),-1,L"{29f4c088-ac07-499f-a23d-4d18ebeb79aa}",-1,TRUE)==CSTR_EQUAL;});
  check(output!=report.value().disks.end() && output->size_bytes==8589934592ULL && backing && backing.value()==output->disk_number && backing.value()!=source->disk_number && backing.value()!=target->disk_number,"identified independent output backing");
  auto source_backing=ytec::diskmodel::query_single_disk_number_for_local_path(L"S:\\synthetic-corpus-v172");check(source_backing && source_backing.value()==source->disk_number,"marker binds to identified source");
}
}
int wmain(int argc,wchar_t** argv){try{
  if(argc==2 && std::wstring(argv[1])==L"--inspect-slot-read-only"){
    preflight(true);const auto slot=ytec::windowsapp::inspect_current_windows_resume_slot();
    if(!slot){std::cout<<"{\"success\":false,\"nativeCode\":"<<slot.error().native_code<<"}";return 1;}
    std::cout<<"{\"success\":true,\"active\":"<<(slot.value().active?"true":"false")<<",\"resumable\":"<<(slot.value().resume_action_available?"true":"false")<<"}";return 0;
  }
  check(argc==1,"exact supported test invocation");
  preflight();state.log.open(std::filesystem::path(kRoot)/L"image-restore-events.log",std::ios::binary);check(state.log.good(),"own bounded event output");
  unsigned char random[16]{};check(BCryptGenRandom(nullptr,random,sizeof(random),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0,"ephemeral secret generation");
  state.secret=L"Aa9!"; // Guaranteed character classes; random suffix is never recorded.
  constexpr wchar_t hex[]=L"0123456789abcdef";for(std::size_t index=0;index<sizeof(random);++index){const auto byte=random[index];state.secret+=hex[byte>>4U];state.secret+=hex[byte&15U];}SecureZeroMemory(random,sizeof(random));
  state.started=GetTickCount64();const UINT_PTR timer=SetTimer(nullptr,0,200,tick);check(timer!=0U,"own UI timer");
  const int exit=ytec_product_main_entry(GetModuleHandleW(nullptr),nullptr,GetCommandLineW(),SW_SHOWNORMAL);KillTimer(nullptr,timer);
  const bool passed=exit==0 && state.created && state.verified && state.restored && !state.failed;
  std::ofstream result(std::filesystem::path(kRoot)/L"image-restore-result.json",std::ios::binary);
  result<<"{\"passed\":"<<(passed?"true":"false")<<",\"productExit\":"<<exit<<",\"scope\":\"Actual encrypted normal GPT data image, complete verification and whole-disk restore; ephemeral secret omitted\"}";
  result.flush();check(result.good() && passed,"actual image/restore flow incomplete");return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
