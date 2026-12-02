#include "ytec/windowsapp/media_driver_review.h"
#include <iostream>
#include <stdexcept>
using namespace ytec::windowsapp;
using namespace ytec::mediabuilder;
void require(bool okay,const char* message){if(!okay){throw std::runtime_error(message);}}
DriverDiscoveryReport report(DriverOrigin origin) {
  const std::wstring root=origin==DriverOrigin::current_pc?L"C:\\DriverStore\\one":L"C:\\Vendor\\one";
  DriverCandidateEvidence evidence{
      .origin=origin,.category=DriverCategory::storage_controller,
      .inf_path=root+L"\\storage.inf",.package_root=root,
      .catalog_path=root+L"\\storage.cat",
      .architecture=DriverArchitectureState::amd64_verified,
      .signature=DriverSignatureState::trusted_signed,
      .path_state=DriverPathState::verified_regular_tree,
      .signer=L"Synthetic Trusted Signer",.inf_sha256=std::string(64U,'a'),
      .package_tree_sha256=std::string(64U,'b'),.package_total_bytes=4096U,
      .package_file_count=3U};
  evidence.candidate_id=make_driver_candidate_id_v2(evidence).take_value();
  DriverDiscoveryReport result{.origin=origin,
      .inspected_root=origin==DriverOrigin::current_pc?L"C:\\DriverStore":L"C:\\Vendor",
      .completed=true};
  result.candidates.push_back(evaluate_driver_candidate(std::move(evidence)));
  return result;
}
int main(){try{
  std::vector<DriverDiscoveryReport> reports{report(DriverOrigin::current_pc),report(DriverOrigin::manufacturer_folder)};
  const std::vector<std::string> current{reports[0].candidates[0].evidence.candidate_id};
  const std::vector<std::string> maker{reports[1].candidates[0].evidence.candidate_id};
  auto picked=make_reviewed_rescue_media_driver_selection_v1(reports,current,false,L"C:\\Vendor");
  require(picked && picked.value().intent==RescueMediaDriverIntent::current_pc &&
      picked.value().manufacturer_root.empty() && picked.value().selected_ids==current,
      "GUI current-PC selection preserves exact content token and omits unused manufacturer root");
  picked=make_reviewed_rescue_media_driver_selection_v1(reports,maker,false,L"C:\\Vendor");
  require(picked && picked.value().intent==RescueMediaDriverIntent::manufacturer &&
      picked.value().manufacturer_root==L"C:\\Vendor","manufacturer choice binds the inspected root");
  const std::vector<std::string> both{current[0],maker[0]};
  picked=make_reviewed_rescue_media_driver_selection_v1(reports,both,false,L"C:\\Vendor");
  require(picked && picked.value().intent==RescueMediaDriverIntent::combined &&
      picked.value().selected_ids==both,"combined review preserves only the explicitly checked IDs");
  require(!make_reviewed_rescue_media_driver_selection_v1(reports,{},false,L""),
      "lost empty selection must never silently become no drivers");
  picked=make_reviewed_rescue_media_driver_selection_v1({}, {},true,L"");
  require(picked && picked.value().intent==RescueMediaDriverIntent::no_drivers,
      "explicit no-drivers action can proceed without inventing a discovery result");
  require(!make_reviewed_rescue_media_driver_selection_v1(reports,current,true,L""),
      "contradictory no-drivers action cannot drop an explicit selection");
  require(!make_reviewed_rescue_media_driver_selection_v1(reports,maker,false,L"C:\\Other"),
      "manufacturer root cannot be changed after candidate review");
  auto changed=reports;changed[0].candidates[0].evidence.package_tree_sha256=std::string(64U,'c');
  require(!make_reviewed_rescue_media_driver_selection_v1(changed,current,false,L""),
      "same-path content drift invalidates the reviewed token");
  changed=reports;changed[0].candidates[0].evidence.signature=DriverSignatureState::unknown;
  require(!make_reviewed_rescue_media_driver_selection_v1(changed,current,false,L""),
      "UI selectable flag cannot override missing native signature evidence");
  changed=reports;changed[0].completed=false;
  require(!make_reviewed_rescue_media_driver_selection_v1(changed,current,false,L""),
      "incomplete discovery cannot approve its partial candidate list");
  require(!make_reviewed_rescue_media_driver_selection_v1(reports,std::vector<std::string>{current[0],current[0]},false,L""),
      "duplicate selection cannot duplicate injection");
  changed=reports;changed.push_back(reports[0]);
  require(!make_reviewed_rescue_media_driver_selection_v1(changed,current,false,L""),
      "ambiguous discovery token cannot choose the first candidate");
  std::cout<<"PASS: reviewed driver choice and fail-closed handoff\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}
