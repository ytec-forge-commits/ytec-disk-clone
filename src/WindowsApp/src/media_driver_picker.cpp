#include "ytec/windowsapp/media_driver_picker.h"
#include "ytec/windowsapp/adk_product_ui.h"
#include "resource.h"
#include <commctrl.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>

namespace ytec::windowsapp {
namespace {
constexpr UINT kScanComplete=WM_APP+51U;
constexpr UINT_PTR kScanTimer=51U;
struct ScanReply final { mediabuilder::DriverDiscoveryReport report; };
struct Row final {
  const mediabuilder::DriverPackageCandidate* candidate{};
  bool available{};
};
struct Picker final {
  UiLanguage language{};
  HFONT font{};
  HWND window{};
  bool running{}, closing{};
  std::thread worker;
  std::unique_ptr<ScanReply> reply;
  std::atomic_bool scan_done{false};
  std::vector<mediabuilder::DriverDiscoveryReport> reports;
  std::vector<Row> rows;
  std::vector<std::string> remembered;
  std::wstring manufacturer_root;
  std::optional<RescueMediaDriverSelection> selected;
};
const wchar_t* text(const Picker& state,const wchar_t* ja,const wchar_t* en){
  return state.language==UiLanguage::english?en:ja;
}
std::vector<std::string> checked(const Picker& state){
  std::vector<std::string> ids;
  const HWND list=GetDlgItem(state.window,IDC_DRIVER_LIST);
  for(std::size_t index=0U;index<state.rows.size();++index){
    if(ListView_GetCheckState(list,static_cast<int>(index)) &&
        state.rows[index].available){
      ids.push_back(state.rows[index].candidate->evidence.candidate_id);
    }
  }
  return ids;
}
void update_buttons(Picker& state){
  const auto ids=checked(state);
  EnableWindow(GetDlgItem(state.window,IDOK),
      !state.running && !ids.empty() && ids.size()<=64U);
  for(const int id:{IDC_DRIVER_CURRENT_SCAN,IDC_DRIVER_FOLDER_BROWSE,IDC_DRIVER_NONE}){
    EnableWindow(GetDlgItem(state.window,id),!state.running);
  }
  EnableWindow(GetDlgItem(state.window,IDC_DRIVER_LIST),!state.running);
}
void show_detail(Picker& state,const int index){
  if(index<0 || static_cast<std::size_t>(index)>=state.rows.size()){return;}
  const auto& candidate=*state.rows[static_cast<std::size_t>(index)].candidate;
  const bool available=state.rows[static_cast<std::size_t>(index)].available;
  const auto& e=candidate.evidence;
  std::wstring detail=text(state,
      available?L"選択可能。チェックした項目だけを追加します。":L"選択不可。検査完了・署名・x64・通常ファイルの証拠が揃っていません。",
      available?L"Selectable. Only checked items will be added.":L"Unavailable: completed discovery or signed x64 regular-package evidence is incomplete.");
  detail+=L"\r\nINF: "+e.inf_path.native()+L"\r\n"+
      text(state,L"提供元: ",L"Provider: ")+e.provider+L" / "+
      text(state,L"署名者: ",L"Signer: ")+e.signer+
      L"\r\nINF SHA-256: "+std::wstring(e.inf_sha256.begin(),e.inf_sha256.end())+
      L"\r\nPackage SHA-256: "+std::wstring(e.package_tree_sha256.begin(),e.package_tree_sha256.end());
  SetDlgItemTextW(state.window,IDC_DRIVER_DETAILS,detail.c_str());
}
void populate(Picker& state,const bool initial_current_scan){
  const HWND list=GetDlgItem(state.window,IDC_DRIVER_LIST);
  ListView_DeleteAllItems(list);
  state.rows.clear();
  for(const auto& report:state.reports){
    for(const auto& candidate:report.candidates){
      const auto& e=candidate.evidence;
      const std::wstring title=e.display_name.empty()?e.inf_path.filename().native():e.display_name;
      LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=static_cast<int>(state.rows.size());
      item.pszText=const_cast<wchar_t*>(title.c_str());
      state.rows.push_back({&candidate,report.completed&&candidate.selectable});
      const int row=ListView_InsertItem(list,&item);
      const auto set=[&](int column,const wchar_t* value){
        ListView_SetItemText(list,row,column,const_cast<wchar_t*>(value));
      };
      set(1,e.origin==mediabuilder::DriverOrigin::current_pc
          ?text(state,L"現PC",L"Current PC"):text(state,L"メーカー",L"Manufacturer"));
      set(2,e.category==mediabuilder::DriverCategory::storage_controller
          ?text(state,L"ストレージ",L"Storage"):e.category==mediabuilder::DriverCategory::usb_controller
          ?L"USB":text(state,L"対象外",L"Unsupported"));
      set(3,e.architecture==mediabuilder::DriverArchitectureState::amd64_verified
          ?text(state,L"x64確認済み",L"x64 verified"):text(state,L"x64未確認",L"x64 unavailable"));
      set(4,e.signature==mediabuilder::DriverSignatureState::trusted_signed
          ?text(state,L"署名確認済み",L"Trust verified"):text(state,L"署名未確認",L"Trust unavailable"));
      const bool selected=std::find(state.remembered.begin(),state.remembered.end(),e.candidate_id)!=state.remembered.end() ||
          (initial_current_scan && candidate.recommended_for_current_pc);
      ListView_SetCheckState(list,row,selected && candidate.selectable && report.completed);
    }
  }
  state.remembered.clear();
  std::wstring status=text(state,L"検査終了。チェックした候補だけを追加します（最大64件）。",L"Scan finished. Only checked candidates will be added (maximum 64).");
  const auto failed=std::any_of(state.reports.begin(),state.reports.end(),[](const auto& report){return !report.completed;});
  if(failed){status=text(state,L"完了しなかった検査があります。その候補は選択できません。",L"A scan did not complete. Its candidates cannot be selected.");}
  SetDlgItemTextW(state.window,IDC_DRIVER_STATUS,status.c_str());
  update_buttons(state);
}
void begin_scan(Picker& state,const bool manufacturer){
  if(state.running){return;}
  state.remembered=checked(state);
  const auto origin=manufacturer?mediabuilder::DriverOrigin::manufacturer_folder:mediabuilder::DriverOrigin::current_pc;
  for(auto& report:state.reports){if(report.origin==origin){report.completed=false;}}
  for(auto& row:state.rows){if(row.candidate->evidence.origin==origin){row.available=false;}}
  state.reply=std::make_unique<ScanReply>();
  state.scan_done.store(false,std::memory_order_relaxed);
  if(SetTimer(state.window,kScanTimer,250U,nullptr)==0U){
    populate(state,false);
    SetDlgItemTextW(state.window,IDC_DRIVER_STATUS,text(state,L"検査の監視を開始できません。何も追加しません。",L"Cannot monitor the scan. Nothing will be added."));
    return;
  }
  state.running=true;
  update_buttons(state);
  SetDlgItemTextW(state.window,IDC_DRIVER_STATUS,
      text(state,L"ローカルのドライバーを読取り専用で検査しています…",L"Inspecting local driver packages read-only…"));
  const HWND window=state.window;
  const std::wstring root=state.manufacturer_root;
  try{state.worker=std::thread([window,manufacturer,root,&state]{
    try{
      state.reply->report=manufacturer
          ?mediabuilder::discover_manufacturer_driver_candidates(root)
          :mediabuilder::discover_current_pc_driver_candidates();
    }catch(...){
      state.reply->report.origin=manufacturer?mediabuilder::DriverOrigin::manufacturer_folder:mediabuilder::DriverOrigin::current_pc;
      state.reply->report.completed=false;
    }
    state.scan_done.store(true,std::memory_order_release);
    // Wake promptly when possible. The timer observes the owned reply even
    // if PostMessage fails; no heap pointer is transferred through messages.
    PostMessageW(window,kScanComplete,0,0);
  });}catch(...){
    KillTimer(window,kScanTimer);state.running=false;
    populate(state,false);
    SetDlgItemTextW(window,IDC_DRIVER_STATUS,text(state,L"検査を開始できません。何も追加しません。",L"Cannot start the scan. Nothing will be added."));
  }
}
void close_picker(Picker& state){
  if(state.running){
    state.closing=true;
    SetDlgItemTextW(state.window,IDC_DRIVER_STATUS,
        text(state,L"検査終了後に閉じます。何も追加しません。",L"Closing after the read-only scan finishes. Nothing will be added."));
    return;
  }
  EndDialog(state.window,IDCANCEL);
}
INT_PTR CALLBACK picker_proc(HWND window,UINT message,WPARAM wparam,LPARAM lparam){
  auto* state=reinterpret_cast<Picker*>(GetWindowLongPtrW(window,DWLP_USER));
  if(message==WM_INITDIALOG){
    state=reinterpret_cast<Picker*>(lparam);state->window=window;
    SetWindowLongPtrW(window,DWLP_USER,lparam);
    SetWindowTextW(window,text(*state,L"救済媒体へ追加するドライバー",L"Drivers for rescue media"));
    for(const auto& item:std::vector<std::pair<int,const wchar_t*>>{
        {IDC_DRIVER_INSTRUCTION,text(*state,L"署名済みx64ストレージ／USBだけを選択します。内容は作成直前にも再検査します。",L"Choose signed x64 storage/USB packages. Contents are rechecked before media creation.")},
        {IDC_DRIVER_CURRENT_SCAN,text(*state,L"現PCを再検査",L"Rescan current PC")},
        {IDC_DRIVER_FOLDER_BROWSE,text(*state,L"メーカーINFフォルダー…",L"Manufacturer INF folder…")},
        {IDC_DRIVER_NONE,text(*state,L"追加しない",L"Add no drivers")},
        {IDOK,text(*state,L"チェックした項目を使用",L"Use checked packages")},
        {IDCANCEL,text(*state,L"キャンセル",L"Cancel")}}){
      SetDlgItemTextW(window,item.first,item.second);
    }
    for(const int id:{IDC_DRIVER_INSTRUCTION,IDC_DRIVER_CURRENT_SCAN,IDC_DRIVER_FOLDER_BROWSE,
        IDC_DRIVER_FOLDER,IDC_DRIVER_LIST,IDC_DRIVER_DETAILS,IDC_DRIVER_STATUS,IDC_DRIVER_NONE,IDOK,IDCANCEL}){
      SendDlgItemMessageW(window,id,WM_SETFONT,reinterpret_cast<WPARAM>(state->font),TRUE);
    }
    const HWND list=GetDlgItem(window,IDC_DRIVER_LIST);
    ListView_SetExtendedListViewStyle(list,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
    const wchar_t* titles[]={text(*state,L"候補",L"Package"),text(*state,L"取得元",L"Source"),
        text(*state,L"種類",L"Category"),L"x64",text(*state,L"署名",L"Signature")};
    const int widths[]={240,110,100,110,150};
    for(int index=0;index<5;++index){LVCOLUMNW column{};column.mask=LVCF_TEXT|LVCF_WIDTH;
      column.pszText=const_cast<wchar_t*>(titles[index]);column.cx=widths[index];ListView_InsertColumn(list,index,&column);}
    begin_scan(*state,false);return TRUE;
  }
  if(state==nullptr){return FALSE;}
  if(message==kScanComplete || (message==WM_TIMER && wparam==kScanTimer)){
    if(!state->running || !state->scan_done.load(std::memory_order_acquire)){return TRUE;}
    if(state->worker.joinable()){state->worker.join();}
    KillTimer(window,kScanTimer);
    auto reply=std::move(state->reply);
    state->running=false;
    if(state->closing){EndDialog(window,IDCANCEL);return TRUE;}
    const bool initial_current=state->reports.empty() && reply->report.origin==mediabuilder::DriverOrigin::current_pc;
    // Drop pointers to reports before replacing their storage.
    ListView_DeleteAllItems(GetDlgItem(window,IDC_DRIVER_LIST));state->rows.clear();
    const auto found=std::find_if(state->reports.begin(),state->reports.end(),[&](const auto& report){return report.origin==reply->report.origin;});
    if(found==state->reports.end()){state->reports.push_back(std::move(reply->report));}
    else{*found=std::move(reply->report);}
    populate(*state,initial_current);return TRUE;
  }
  if(message==WM_CLOSE){close_picker(*state);return TRUE;}
  if(message==WM_NOTIFY){
    const auto* header=reinterpret_cast<NMHDR*>(lparam);
    if(header->idFrom!=IDC_DRIVER_LIST){return FALSE;}
    const auto* item=reinterpret_cast<NMLISTVIEW*>(lparam);
    if(header->code==LVN_ITEMCHANGING && item->iItem>=0 &&
        static_cast<std::size_t>(item->iItem)<state->rows.size() &&
        (item->uChanged&LVIF_STATE)!=0U && (item->uNewState&LVIS_STATEIMAGEMASK)==INDEXTOSTATEIMAGEMASK(2) &&
        !state->rows[static_cast<std::size_t>(item->iItem)].available){
      SetWindowLongPtrW(window,DWLP_MSGRESULT,TRUE);return TRUE;
    }
    if(header->code==LVN_ITEMCHANGED){update_buttons(*state);show_detail(*state,item->iItem);return TRUE;}
  }
  if(message==WM_COMMAND){
    const int id=LOWORD(wparam);
    if(id==IDCANCEL){close_picker(*state);return TRUE;}
    if(state->running){return TRUE;}
    if(id==IDC_DRIVER_CURRENT_SCAN){begin_scan(*state,false);return TRUE;}
    if(id==IDC_DRIVER_FOLDER_BROWSE){
      auto root=select_adk_product_folder(window,text(*state,L"メーカーINFフォルダーを選択",L"Choose a manufacturer INF folder"));
      if(root){state->manufacturer_root=root.value().native();SetDlgItemTextW(window,IDC_DRIVER_FOLDER,state->manufacturer_root.c_str());begin_scan(*state,true);}
      else if(root.error().native_code!=ERROR_CANCELLED){MessageBoxW(window,text(*state,L"フォルダーを選択できませんでした。",L"The folder could not be selected."),text(*state,L"フォルダー選択",L"Select folder"),MB_OK|MB_ICONWARNING);}
      return TRUE;
    }
    if(id==IDOK || id==IDC_DRIVER_NONE){
      const auto ids=id==IDC_DRIVER_NONE?std::vector<std::string>{}:checked(*state);
      auto choice=make_reviewed_rescue_media_driver_selection_v1(state->reports,ids,id==IDC_DRIVER_NONE,state->manufacturer_root);
      if(!choice){MessageBoxW(window,text(*state,L"選択した内容を確認できません。再検査してください。",L"The selected contents cannot be verified. Scan again."),text(*state,L"ドライバー選択",L"Driver selection"),MB_OK|MB_ICONWARNING);return TRUE;}
      state->selected=choice.take_value();EndDialog(window,IDOK);return TRUE;
    }
  }
  return FALSE;
}
}
clonecore::Result<std::optional<RescueMediaDriverSelection>>
show_rescue_media_driver_picker(HWND owner,UiLanguage language,HFONT font){
  const INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX),ICC_LISTVIEW_CLASSES};
  if(!InitCommonControlsEx(&controls)){
    return clonecore::Result<std::optional<RescueMediaDriverSelection>>::failure({
        .code=clonecore::ErrorCode::io_failed,.native_code=GetLastError(),
        .operation=L"ドライバー一覧 / Driver list",
        .message=L"一覧を初期化できません。 / Cannot initialize the list."});
  }
  Picker state;state.language=language;state.font=font;
  const auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_MEDIA_DRIVERS),owner,picker_proc,reinterpret_cast<LPARAM>(&state));
  const DWORD native_error=GetLastError();
  if(state.worker.joinable()){state.worker.join();}
  if(result==-1){return clonecore::Result<std::optional<RescueMediaDriverSelection>>::failure({
      .code=clonecore::ErrorCode::io_failed,.native_code=native_error,
      .operation=L"ドライバー選択画面 / Driver picker",
      .message=L"選択画面を開けません。媒体作成は開始していません。 / Cannot open the picker. Media creation has not started."});}
  return clonecore::Result<std::optional<RescueMediaDriverSelection>>::success(std::move(state.selected));
}
}
