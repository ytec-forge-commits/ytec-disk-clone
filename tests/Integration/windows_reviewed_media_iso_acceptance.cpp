// Explicit VM-only integration. Own driver picker -> actual product media
// service -> locally installed ADK/native WIM -> fresh scratch ISO. This is
// not the full main-window admission/confirmation flow and is not host CTest.
#include "ytec/windowsapp/media_driver_picker.h"
#include "ytec/diskmodel/physical_disk.h"
#include "ytec/uisupport/private_fonts.h"
#include "resource.h"
#include <commctrl.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
constexpr wchar_t kRoot[]=L"R:\\Y-TEC-Test\\Reviewed-Media-v55";
struct State {ULONGLONG started{};bool acted{};};
void check(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
std::string utf8(const std::wstring& value){
  const int count=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  if(count<=0){return {};}
  std::string result(static_cast<std::size_t>(count),'\0');
  WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);
  return result;
}
std::string quoted(const std::string& text){
  std::string result="\"";
  for(const auto ch:text){if(ch=='"'||ch=='\\'){result+='\\';result+=ch;}
    else if(static_cast<unsigned char>(ch)<32U){result+=' ';}else{result+=ch;}}
  return result+'"';
}
HWND own_dialog(HWND owner){
  struct Search {HWND owner;HWND found{};} search{owner};
  EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM argument)->BOOL{
    auto* data=reinterpret_cast<Search*>(argument);DWORD process{};GetWindowThreadProcessId(window,&process);
    if(process==GetCurrentProcessId() && GetWindow(window,GW_OWNER)==data->owner && GetDlgItem(window,IDC_DRIVER_LIST)!=nullptr){data->found=window;return FALSE;}
    return TRUE;
  },reinterpret_cast<LPARAM>(&search));return search.found;
}
LRESULT CALLBACK owner_proc(HWND window,UINT message,WPARAM wparam,LPARAM lparam){
  if(message==WM_CREATE){SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams));return 0;}
  auto* state=reinterpret_cast<State*>(GetWindowLongPtrW(window,GWLP_USERDATA));
  if(message==WM_TIMER && state!=nullptr){
    const HWND dialog=own_dialog(window);if(dialog==nullptr){return 0;}
    if(GetTickCount64()-state->started>60000U){SendMessageW(dialog,WM_COMMAND,IDCANCEL,0);return 0;}
    if(!IsWindowEnabled(GetDlgItem(dialog,IDC_DRIVER_CURRENT_SCAN))){return 0;}
    KillTimer(window,1U);const HWND list=GetDlgItem(dialog,IDC_DRIVER_LIST);
    const int count=ListView_GetItemCount(list);
    for(int index=0;index<count;++index){ListView_SetCheckState(list,index,FALSE);}
    for(int index=0;index<count;++index){
      ListView_SetCheckState(list,index,TRUE);
      if(ListView_GetCheckState(list,index) && IsWindowEnabled(GetDlgItem(dialog,IDOK))){
        state->acted=true;SendMessageW(dialog,WM_COMMAND,IDOK,0);return 0;
      }
    }
    SendMessageW(dialog,WM_COMMAND,IDCANCEL,0);return 0;
  }
  return DefWindowProcW(window,message,wparam,lparam);
}
}
int wmain(){
  const std::filesystem::path root=kRoot;
  const auto result_path=root/L"service-result.json";
  try{
    check(std::filesystem::is_directory(root) && !std::filesystem::exists(result_path),"fresh fixed scratch fixture required");
    HANDLE raw{};check(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&raw)!=FALSE,"query native token");
    TOKEN_ELEVATION elevation{};DWORD returned{};
    const BOOL elevated=GetTokenInformation(raw,TokenElevation,&elevation,sizeof(elevation),&returned);CloseHandle(raw);
    check(elevated && elevation.TokenIsElevated!=0U,"actual elevated VM token required; no UAC request");
    wchar_t label[64]{};DWORD flags{};
    check(GetVolumeInformationW(L"R:\\",label,64,nullptr,nullptr,&flags,nullptr,0) &&
        std::wstring(label)==L"YTEC-ADK-SCRATCH","exact owned scratch volume label");
    std::ifstream marker(L"R:\\ytec-owned-scratch-v53.txt",std::ios::binary);
    const std::string marker_text((std::istreambuf_iterator<char>(marker)),std::istreambuf_iterator<char>());
    check(marker_text=="Y-TEC isolated VM14 synthetic media scratch v53","scratch creation receipt marker");
    auto number=ytec::diskmodel::query_single_disk_number_for_local_path(root.native());
    check(number.has_value(),"scratch maps to one physical VM disk");
    auto provider=ytec::diskmodel::make_windows_disk_inventory_provider();auto inventory=provider->enumerate();
    check(inventory.has_value() && inventory.value().issues.empty(),"read-only disk inventory without unknown issues");
    const auto found=std::find_if(inventory.value().disks.begin(),inventory.value().disks.end(),[&](const auto& disk){return disk.disk_number==number.value();});
    check(found!=inventory.value().disks.end() && found->size_bytes==8ULL*1024U*1024U*1024U &&
        !found->is_system_disk && found->model.find(L"VMware")!=std::wstring::npos,"only created non-system VMware 8GiB scratch");
    constexpr std::wstring_view expected_gpt=L"{29f4c088-ac07-499f-a23d-4d18ebeb79aa}";
    check(found->partition_style==ytec::diskmodel::PartitionStyle::gpt &&
        CompareStringOrdinal(found->disk_identifier.data(),static_cast<int>(found->disk_identifier.size()),
            expected_gpt.data(),static_cast<int>(expected_gpt.size()),TRUE)==CSTR_EQUAL &&
        found->offline.has_value() && !*found->offline && found->read_only.has_value() && !*found->read_only,
        "exact controller-created GPT identity and writable/online state");
    ytec::uisupport::PrivateFontCollection fonts;check(fonts.load_line_seed_jp(GetModuleHandleW(nullptr)),"product font resources");
    const HFONT font=CreateFontW(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,fonts.regular_face());
    if(font==nullptr){throw std::runtime_error("font handle");}
    WNDCLASSEXW klass{};klass.cbSize=sizeof(klass);klass.hInstance=GetModuleHandleW(nullptr);klass.lpfnWndProc=owner_proc;klass.lpszClassName=L"YTecOwnReviewedMediaFixture";
    check(RegisterClassExW(&klass)!=0,"register own fixture class");
    State state{.started=GetTickCount64()};
    const HWND owner=CreateWindowExW(0,klass.lpszClassName,L"Y-TEC isolated reviewed-media fixture",WS_OVERLAPPEDWINDOW,0,0,1024,600,nullptr,nullptr,klass.hInstance,&state);
    if(owner==nullptr){DeleteObject(font);throw std::runtime_error("own fixture window");}
    ShowWindow(owner,SW_SHOWNORMAL);SetTimer(owner,1U,100U,nullptr);
    auto choice=ytec::windowsapp::show_rescue_media_driver_picker(owner,ytec::windowsapp::UiLanguage::english,font);
    KillTimer(owner,1U);DestroyWindow(owner);DeleteObject(font);
    check(state.acted && choice && choice.value() && choice.value()->intent==ytec::windowsapp::RescueMediaDriverIntent::current_pc && choice.value()->selected_ids.size()==1U,"one actual checked current-PC driver choice");
    auto drivers=ytec::mediabuilder::discover_current_pc_driver_candidates();
    const auto selected=std::find_if(drivers.candidates.begin(),drivers.candidates.end(),[&](const auto& item){return item.evidence.candidate_id==choice.value()->selected_ids[0];});
    check(drivers.completed && selected!=drivers.candidates.end() && selected->selectable,"content-bound reviewed token still resolves");
    std::ofstream progress(root/L"progress.log",std::ios::binary);
    ytec::windowsapp::RescueMediaCreationRequest request{
        .kind=ytec::windowsapp::RescueMediaKind::iso_file,
        .boot_profile=ytec::windowsapp::RescueMediaBootProfile::windows_uefi_2023_ca,
        .final_iso_path=(root/L"reviewed.iso").native(),.administrator=true,
        .driver_selection=*choice.value(),
        .callbacks={.progress=[&](const auto& value){progress<<static_cast<unsigned>(value.percent)<<'|'<<static_cast<unsigned>(value.stage)<<'|'<<utf8(value.message)<<'\n';progress.flush();},.cancellation_requested=[] {return false;}}};
    auto made=ytec::windowsapp::execute_rescue_media_creation_with_windows_apis(request);
    if(!made){std::cerr<<utf8(made.error().operation)<<": "<<utf8(made.error().message)<<"; native="<<made.error().native_code<<'\n';throw std::runtime_error("actual product media service failed");}
    check(made.value().complete_iso_verified && made.value().published_without_overwrite && made.value().iso_length>0U,"production service verifies and publishes only the new ISO");
    std::ofstream output(result_path,std::ios::binary);
    output<<"{\"passed\":true,\"scope\":\"Own actual picker to production media service; excludes main-window admission and complete user flow\",\"intent\":1,\"ids\":["
        <<quoted(choice.value()->selected_ids[0])<<"],\"selectedINF\":"<<quoted(utf8(selected->evidence.inf_path.native()))
        <<",\"selectedINFSHA256\":"<<quoted(selected->evidence.inf_sha256)<<",\"selectedPackageSHA256\":"<<quoted(selected->evidence.package_tree_sha256)
        <<",\"ISO\":"<<quoted(utf8(made.value().final_iso_path))<<",\"ISOBytes\":"<<made.value().iso_length
        <<",\"ISOSHA256\":"<<quoted(made.value().iso_sha256)<<",\"workRoot\":"<<quoted(utf8(made.value().retained_work_root))<<'}';
    output.flush();check(output.good(),"own service receipt persisted");return 0;
  }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
