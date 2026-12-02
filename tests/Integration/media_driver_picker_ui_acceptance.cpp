// VM-only acceptance of our own dialog. It controls only windows created by
// this process, reads the VM's installed driver environment, and never calls
// media creation, disk I/O, authentication UI, or another application's UI.
#include "ytec/windowsapp/media_driver_picker.h"
#include "ytec/uisupport/private_fonts.h"
#include "resource.h"
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
struct Case final {
  HWND owner{};
  ytec::windowsapp::UiLanguage language{};
  std::filesystem::path screenshot;
  ULONGLONG started{};
  bool passed{};
  bool capture_passed{};
  bool fits_small{};
  bool child_bounds{};
  int candidate_count{};
  unsigned rejected_checks{};
};
HWND own_dialog(HWND owner){
  HWND found{};
  struct Search { HWND owner; HWND* found; } search{owner,&found};
  EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM value)->BOOL{
    const auto* data=reinterpret_cast<Search*>(value);
    DWORD process{};GetWindowThreadProcessId(window,&process);
    if(process==GetCurrentProcessId() && GetWindow(window,GW_OWNER)==data->owner &&
        GetDlgItem(window,IDC_DRIVER_LIST)!=nullptr){*data->found=window;return FALSE;}
    return TRUE;
  },reinterpret_cast<LPARAM>(&search));
  return found;
}
bool capture_owned_window(HWND window,const std::filesystem::path& output){
  RECT rect{};if(!GetWindowRect(window,&rect)){return false;}
  const LONG width=rect.right-rect.left,height=rect.bottom-rect.top;
  if(width<=0 || height<=0 || width>4096 || height>4096 || std::filesystem::exists(output)){return false;}
  BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;
  info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
  const HDC source=GetWindowDC(window);
  if(source==nullptr){return false;}
  const HDC memory=CreateCompatibleDC(source);
  void* pixels{};
  const HBITMAP bitmap=CreateDIBSection(source,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
  if(memory==nullptr || bitmap==nullptr || pixels==nullptr){
    if(bitmap!=nullptr){DeleteObject(bitmap);}if(memory!=nullptr){DeleteDC(memory);}
    ReleaseDC(window,source);return false;
  }
  const auto previous=SelectObject(memory,bitmap);
  const BOOL painted=PrintWindow(window,memory,0U);
  GdiFlush();
  const DWORD pixel_bytes=static_cast<DWORD>(width)*static_cast<DWORD>(height)*4U;
  BITMAPFILEHEADER header{};header.bfType=0x4d42;
  header.bfOffBits=sizeof(BITMAPFILEHEADER)+sizeof(BITMAPINFOHEADER);
  header.bfSize=header.bfOffBits+pixel_bytes;
  const HANDLE file=CreateFileW(output.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
  bool okay=painted!=FALSE && file!=INVALID_HANDLE_VALUE;
  if(file!=INVALID_HANDLE_VALUE){
    DWORD written{};
    okay=okay && WriteFile(file,&header,sizeof(header),&written,nullptr) && written==sizeof(header);
    okay=okay && WriteFile(file,&info.bmiHeader,sizeof(info.bmiHeader),&written,nullptr) && written==sizeof(info.bmiHeader);
    okay=okay && WriteFile(file,pixels,pixel_bytes,&written,nullptr) && written==pixel_bytes;
    okay=okay && FlushFileBuffers(file);
    CloseHandle(file);
  }
  SelectObject(memory,previous);DeleteObject(bitmap);DeleteDC(memory);ReleaseDC(window,source);
  return okay;
}
LRESULT CALLBACK owner_proc(HWND window,UINT message,WPARAM wparam,LPARAM lparam){
  if(message==WM_CREATE){
    const auto* create=reinterpret_cast<CREATESTRUCTW*>(lparam);
    SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    return 0;
  }
  auto* state=reinterpret_cast<Case*>(GetWindowLongPtrW(window,GWLP_USERDATA));
  if(message==WM_TIMER && state!=nullptr){
    const HWND dialog=own_dialog(window);
    if(dialog==nullptr){return 0;}
    if(GetTickCount64()-state->started>60000U){
      SendMessageW(dialog,WM_COMMAND,IDCANCEL,0);return 0;
    }
    if(!IsWindowEnabled(GetDlgItem(dialog,IDC_DRIVER_CURRENT_SCAN))){return 0;}
    KillTimer(window,1U);
    const HWND list=GetDlgItem(dialog,IDC_DRIVER_LIST);
    const int count=ListView_GetItemCount(list);state->candidate_count=count;
    int selectable=-1;
    for(int index=0;index<count;++index){ListView_SetCheckState(list,index,FALSE);}
    for(int index=0;index<count;++index){
      ListView_SetCheckState(list,index,TRUE);
      if(ListView_GetCheckState(list,index)){if(selectable<0){selectable=index;}ListView_SetCheckState(list,index,FALSE);}
      else{++state->rejected_checks;}
    }
    if(selectable>=0){ListView_SetCheckState(list,selectable,TRUE);ListView_SetItemState(list,selectable,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);}
    RECT outer{},client{};GetWindowRect(dialog,&outer);GetClientRect(dialog,&client);
    state->fits_small=outer.right-outer.left<=1024 && outer.bottom-outer.top<=600;
    state->child_bounds=true;
    for(const int id:{IDC_DRIVER_INSTRUCTION,IDC_DRIVER_CURRENT_SCAN,IDC_DRIVER_FOLDER_BROWSE,
        IDC_DRIVER_FOLDER,IDC_DRIVER_LIST,IDC_DRIVER_DETAILS,IDC_DRIVER_STATUS,IDC_DRIVER_NONE,IDOK,IDCANCEL}){
      RECT child{};const HWND control=GetDlgItem(dialog,id);
      if(control==nullptr || !GetWindowRect(control,&child)){state->child_bounds=false;break;}
      MapWindowPoints(nullptr,dialog,reinterpret_cast<POINT*>(&child),2U);
      if(child.left<client.left || child.top<client.top || child.right>client.right || child.bottom>client.bottom){state->child_bounds=false;}
    }
    wchar_t label[128]{};GetDlgItemTextW(dialog,IDOK,label,128);
    const bool language_ok=std::wstring(label)==(state->language==ytec::windowsapp::UiLanguage::english?L"Use checked packages":L"チェックした項目を使用");
    state->capture_passed=capture_owned_window(dialog,state->screenshot);
    state->passed=selectable>=0 && IsWindowEnabled(GetDlgItem(dialog,IDOK)) &&
        state->fits_small && state->child_bounds && language_ok && state->capture_passed;
    SendMessageW(dialog,WM_COMMAND,state->passed?IDOK:IDCANCEL,0);
    return 0;
  }
  return DefWindowProcW(window,message,wparam,lparam);
}
}
int WINAPI wWinMain(_In_ HINSTANCE instance,_In_opt_ HINSTANCE,_In_ PWSTR,_In_ int){
  int count{};
  auto** arguments=CommandLineToArgvW(GetCommandLineW(),&count);
  if(arguments==nullptr){return 2;}
  const std::wstring output=count==2?arguments[1]:L"";
  LocalFree(arguments);
  constexpr std::wstring_view prefix=L"C:\\Y-TEC-Test\\Driver-Picker-v";
  if(!output.starts_with(prefix) || output.size()<=prefix.size() || output.size()>prefix.size()+8U ||
      !std::all_of(output.begin()+static_cast<std::ptrdiff_t>(prefix.size()),output.end(),[](wchar_t ch){return ch>=L'0'&&ch<=L'9';})){
    return 2;
  }
  const std::filesystem::path root=output;
  const auto result_file=root/L"result.json";
  if(!std::filesystem::is_directory(root) || std::filesystem::exists(result_file)){return 2;}
  ytec::uisupport::PrivateFontCollection fonts;
  if(!fonts.load_line_seed_jp(instance)){return 3;}
  const HFONT font=CreateFontW(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,fonts.regular_face());
  WNDCLASSEXW klass{};klass.cbSize=sizeof(klass);klass.hInstance=instance;
  klass.lpfnWndProc=owner_proc;klass.lpszClassName=L"YTecOwnDriverPickerAcceptance";
  if(font==nullptr || !RegisterClassExW(&klass)){if(font!=nullptr){DeleteObject(font);}return 4;}
  bool passed=true;
  std::ofstream result(result_file,std::ios::binary);
  result<<"{\"scope\":\"VM own-dialog UI only; no media or disk writes\",\"cases\":[";
  unsigned index{};
  for(const auto language:{ytec::windowsapp::UiLanguage::japanese,ytec::windowsapp::UiLanguage::english}){
    for(const auto size:std::vector<std::pair<int,int>>{{1280,720},{1024,600}}){
      Case state;state.language=language;state.started=GetTickCount64();
      const std::string tag=(language==ytec::windowsapp::UiLanguage::english?"en-":"ja-")+std::to_string(size.first)+"x"+std::to_string(size.second);
      state.screenshot=root/(tag+".bmp");
      state.owner=CreateWindowExW(0,klass.lpszClassName,L"Y-TEC isolated dialog acceptance",WS_OVERLAPPEDWINDOW,
          0,0,size.first,size.second,nullptr,nullptr,instance,&state);
      bool choice_ok=false;
      if(state.owner!=nullptr){
        ShowWindow(state.owner,SW_SHOWNORMAL);SetTimer(state.owner,1U,100U,nullptr);
        auto choice=ytec::windowsapp::show_rescue_media_driver_picker(state.owner,language,font);
        choice_ok=choice && choice.value().has_value() &&
            choice.value()->intent==ytec::windowsapp::RescueMediaDriverIntent::current_pc &&
            choice.value()->selected_ids.size()==1U;
        KillTimer(state.owner,1U);DestroyWindow(state.owner);
      }
      passed=passed && state.passed && choice_ok;
      if(index++!=0U){result<<',';}
      result<<"{\"context\":\""<<tag<<"\",\"passed\":"<<(state.passed&&choice_ok?"true":"false")
          <<",\"candidateCount\":"<<state.candidate_count<<",\"rejectedCheckboxes\":"<<state.rejected_checks
          <<",\"fits1024x600\":"<<(state.fits_small?"true":"false")
          <<",\"childrenInside\":"<<(state.child_bounds?"true":"false")<<'}';
      result.flush();
    }
  }
  result<<"],\"passed\":"<<(passed?"true":"false")<<"}";
  result.close();DeleteObject(font);return passed?0:1;
}
