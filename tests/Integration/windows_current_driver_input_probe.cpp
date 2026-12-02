#include "ytec/mediabuilder/adk_detection.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/mediabuilder/driver_selection.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <iostream>

// VM-only read-only characterization of the exact selected input lease.
// Never mounts/unmounts, creates ownership, services drivers or launches DISM.
namespace {
std::string utf8(const std::wstring& value) {
  if(value.empty()){return {};}
  if(value.size()>65536U){return "<bounded>";}
  const auto length=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),
      static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  if(length<=0){return "<invalid>";}
  std::string output(static_cast<std::size_t>(length),'\0');
  if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
      output.data(),length,nullptr,nullptr)!=length){return "<invalid>";}
  return output;
}
void error(const char* step,const ytec::clonecore::Error& failure) {
  std::cout<<step<<" ERROR="<<failure.native_code<<" OP="<<utf8(failure.operation)
           <<" MESSAGE="<<utf8(failure.message)<<'\n';
}
}
int main() {
  wchar_t machine[256]{};DWORD size=256;
  if(!GetComputerNameW(machine,&size)||_wcsicmp(machine,L"YTDADK-W10")!=0){
    std::cerr<<"Dedicated synthetic VM only\n";return 2;
  }
  namespace media=ytec::mediabuilder;
  auto environment=media::make_windows_adk_environment();
  const auto discovery=media::detect_windows_adk(*environment);
  if(!discovery.selected_candidate_index||!discovery.media_creation_permitted()){
    std::cerr<<"Exact installed ADK required\n";return 3;
  }
  const auto& adk=discovery.candidates[*discovery.selected_candidate_index];
  const auto report=media::discover_current_pc_driver_candidates();
  if(!report.completed){std::cerr<<"Current VM inventory failed\n";return 4;}
  const auto selected=std::find_if(report.candidates.begin(),report.candidates.end(),
      [](const auto& item){return item.selectable;});
  if(selected==report.candidates.end()){std::cerr<<"No selectable VM package\n";return 5;}
  const std::array<std::string,1U> ids{selected->evidence.candidate_id};
  auto plan=media::build_driver_injection_plan(adk,
      L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v3/working/mount",report.candidates,ids);
  if(!plan){error("PLAN",plan.error());return 6;}
  const std::filesystem::path owned_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v3";
  const auto owned_mount=owned_root/L"working/mount";
  std::cout<<"PLAN_MOUNT="<<utf8(plan.value().mounted_image_root().lexically_normal().native())
           <<" OWNER_MOUNT="<<utf8(owned_mount.lexically_normal().native())<<'\n';
  std::cout<<"PLAN_DISM="<<utf8(plan.value().dism_path().lexically_normal().native())
           <<" ADK_DISM="<<utf8(adk.dism_path.lexically_normal().native())<<'\n';
  std::cout<<"SELECTED_PACKAGE_ROOT="<<utf8(plan.value().items()[0].package_root.native())<<'\n';
  const auto fresh=media::revalidate_driver_injection_plan(plan.value());
  if(!fresh){error("PLAN_REVALIDATE",fresh.error());return 7;}
  std::cout<<"PLAN_REVALIDATE PASS\n";
  for(const auto& path:{plan.value().dism_path().parent_path(),plan.value().items()[0].package_root}) {
    auto held=media::hold_driver_source_tree(path);
    if(!held){error("TREE_HOLD",held.error());return 8;}
    const auto checked=held.value()->revalidate();
    if(!checked){error("TREE_REVALIDATE",checked.error());return 9;}
    std::cout<<"TREE_HOLD_REVALIDATE PASS\n";
  }
  auto held=media::hold_driver_injection_sources(plan.value());
  if(!held){error("SESSION_INPUT_HOLD",held.error());return 10;}
  const auto checked=held.value()->revalidate();
  if(!checked){error("SESSION_INPUT_REVALIDATE",checked.error());return 11;}
  std::cout<<"CURRENT_DRIVER_INPUT_PROBE_PASS=1; no WIM/driver writes or DISM process\n";
  return 0;
}
