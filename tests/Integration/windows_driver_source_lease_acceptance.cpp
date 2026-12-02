#include "ytec/mediabuilder/driver_source_lease.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>

// Explicit read-only acceptance, separate from default CTest: requires the
// approved installed ADK and a trusted current-PC driver. No DISM process,
// WIM servicing, source copy, or write handle to installed files is used.
int main() {
  namespace media=ytec::mediabuilder;
  auto environment=media::make_windows_adk_environment();
  const auto adk=media::detect_windows_adk(*environment);
  if(!adk.selected_candidate_index || !adk.media_creation_permitted()) {
    std::cerr<<"NOT RUN: verified ADK/WinPE required\n";return 3;
  }
  const auto drivers=media::discover_current_pc_driver_candidates();
  const auto found=std::find_if(drivers.candidates.begin(),drivers.candidates.end(),
      [](const auto& candidate){return candidate.selectable;});
  if(!drivers.completed || found==drivers.candidates.end()) {
    std::cerr<<"NOT RUN: trusted current-PC driver required\n";return 3;
  }
  const auto work=std::filesystem::current_path()/
      (L"native-driver-source-lease-"+std::to_wstring(GetCurrentProcessId())+
       L"-"+std::to_wstring(GetTickCount64()));
  std::error_code error;
  if(!std::filesystem::create_directory(work,error) || error ||
      !std::filesystem::create_directory(work/L"mount",error) || error) {
    std::cerr<<"FAIL: could not create a new owned test directory\n";return 1;
  }
  const std::array<std::string,1U> selected{found->evidence.candidate_id};
  auto plan=media::build_driver_injection_plan(adk.candidates[*adk.selected_candidate_index],
      work/L"mount",drivers.candidates,selected);
  if(!plan){std::cerr<<"FAIL: native source plan error="<<plan.error().native_code<<'\n';return 1;}
  auto held=media::hold_driver_injection_sources(plan.value());
  if(!held){std::cerr<<"FAIL: native source holding error="<<held.error().native_code<<'\n';
    std::wcerr<<held.error().operation<<L": "<<held.error().message<<L'\n';return 1;}
  const auto checked=held.value()->revalidate();
  if(!checked){std::cerr<<"FAIL: held source revalidation error="<<checked.error().native_code<<'\n';return 1;}
  const auto api=media::hold_signed_dism_api_runtime_tree(adk.candidates[*adk.selected_candidate_index].dism_path);
  if(!api || !api.value()->revalidate()) {std::cerr<<"FAIL: exact signed DISM API hold\n";return 1;}
  std::cout<<"Exact signed dismapi.dll held; no module loaded\n";
  std::cout<<"PASS: one explicitly selected current-PC package and installed DISM modules held and revalidated\n"
      <<"Selected package files="<<found->evidence.package_file_count
      <<", bytes="<<found->evidence.package_total_bytes<<'\n'
      <<"No mounted-WIM ownership, servicing, GUI selection, publication, or PE driver recognition is proven\n";
  return 0;
}
