#include "ytec/windowsapp/media_driver_review.h"
#include <Windows.h>
#include <algorithm>
namespace ytec::windowsapp {
clonecore::Result<RescueMediaDriverSelection>
make_reviewed_rescue_media_driver_selection_v1(
    const std::span<const mediabuilder::DriverDiscoveryReport> reports,
    const std::span<const std::string> ids,
    const bool no_drivers, const std::wstring& manufacturer_root) {
  const auto reject=[] {
    return clonecore::Result<RescueMediaDriverSelection>::failure({
        .code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,
        .operation=L"媒体ドライバーのレビュー / Rescue driver review",
        .message=L"選択と検査済み内容が一致しません。再検査してください。 / Selection does not match the inspected contents. Scan again."});
  };
  if(no_drivers){
    return ids.empty()
        ? clonecore::Result<RescueMediaDriverSelection>::success({})
        : reject();
  }
  if(ids.empty() || ids.size()>64U){return reject();}
  bool current{}, manufacturer{};
  RescueMediaDriverSelection selection;
  for(const auto& id:ids){
    if(std::find(selection.selected_ids.begin(),selection.selected_ids.end(),id)!=selection.selected_ids.end()){
      return reject();
    }
    const mediabuilder::DriverDiscoveryReport* origin_report{};
    const mediabuilder::DriverPackageCandidate* candidate{};
    for(const auto& report:reports){
      for(const auto& item:report.candidates){
        if(item.evidence.candidate_id==id){
          if(candidate!=nullptr){return reject();}
          origin_report=&report;candidate=&item;
        }
      }
    }
    if(candidate==nullptr || origin_report==nullptr || !origin_report->completed ||
        origin_report->origin!=candidate->evidence.origin ||
        !mediabuilder::evaluate_driver_candidate(candidate->evidence).selectable){return reject();}
    auto sealed=mediabuilder::make_driver_candidate_id_v2(candidate->evidence);
    if(!sealed || sealed.value()!=id){return reject();}
    if(candidate->evidence.origin==mediabuilder::DriverOrigin::current_pc){current=true;}
    else if(candidate->evidence.origin==mediabuilder::DriverOrigin::manufacturer_folder){
      const auto inspected=origin_report->inspected_root.native();
      if(inspected.size()>=32768U || manufacturer_root.size()>=32768U ||
          CompareStringOrdinal(inspected.data(),static_cast<int>(inspected.size()),
              manufacturer_root.data(),static_cast<int>(manufacturer_root.size()),TRUE)!=CSTR_EQUAL){return reject();}
      manufacturer=true;
    }else{return reject();}
    selection.selected_ids.push_back(id);
  }
  selection.intent=current
      ? (manufacturer?RescueMediaDriverIntent::combined:RescueMediaDriverIntent::current_pc)
      : RescueMediaDriverIntent::manufacturer;
  if(manufacturer){selection.manufacturer_root=manufacturer_root;}
  auto arguments=build_rescue_media_driver_arguments(selection);
  if(!arguments){return clonecore::Result<RescueMediaDriverSelection>::failure(arguments.error());}
  return clonecore::Result<RescueMediaDriverSelection>::success(std::move(selection));
}
}
