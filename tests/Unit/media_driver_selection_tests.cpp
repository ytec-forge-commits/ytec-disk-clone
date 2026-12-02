#include "ytec/mediabuilder/driver_selection.h"
#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/clonecore/unique_handle.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ytec::mediabuilder::DriverArchitectureState;
using ytec::mediabuilder::DriverCandidateEvidence;
using ytec::mediabuilder::DriverCategory;
using ytec::mediabuilder::DriverOrigin;
using ytec::mediabuilder::DriverPackageCandidate;
using ytec::mediabuilder::DriverPathState;
using ytec::mediabuilder::DriverSignatureState;

bool expect(const bool condition, const std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
  }
  return true;
}

std::string hash_text(const char character) {
  return std::string(64U, character);
}

DriverCandidateEvidence valid_evidence(
    const char id_character,
    const DriverOrigin origin = DriverOrigin::current_pc,
    const DriverCategory category = DriverCategory::storage_controller) {
  const std::wstring package = id_character == 'a' ? L"storage" : L"usb";
  return DriverCandidateEvidence{
      .candidate_id = hash_text(id_character),
      .origin = origin,
      .category = category,
      .display_name = L"検証用ドライバー",
      .provider = L"Example Driver Vendor",
      .present_device_names = origin == DriverOrigin::current_pc
                                  ? std::vector<std::wstring>{L"検証用デバイス"}
                                  : std::vector<std::wstring>{},
      .inf_path = std::filesystem::path(L"C:\\DriverStore") / package /
                  (package + L".inf"),
      .package_root = std::filesystem::path(L"C:\\DriverStore") / package,
      .catalog_path = std::filesystem::path(L"C:\\DriverStore") / package /
                      (package + L".cat"),
      .architecture = DriverArchitectureState::amd64_verified,
      .signature = DriverSignatureState::trusted_signed,
      .path_state = DriverPathState::verified_regular_tree,
      .signer = L"Example Trusted Signer",
      .inf_sha256 = hash_text('c'),
      .package_tree_sha256 = hash_text('d'),
      .package_total_bytes = 4096U,
      .package_file_count = 3U,
  };
}

// A missing share restriction, early handle release, or unheld parent path
// must allow a real Win32 mutation and fail this regression. Synthetic files
// only; no installed driver is opened for writing or copied into this test.
ytec::mediabuilder::AdkCandidateReport verified_adk();
bool test_selection_id_changes_when_reviewed_content_changes() {
  const auto evidence=valid_evidence('a');
  const auto id=ytec::mediabuilder::make_driver_candidate_id_v2(evidence);
  if(!expect(id.has_value(),"sealed candidate can be referenced by the GUI")){return false;}
  for(unsigned change=0U;change<5U;++change){
    auto changed=evidence;
    switch(change){
      case 0U: changed.inf_sha256=hash_text('e');break;
      case 1U: changed.package_tree_sha256=hash_text('f');break;
      case 2U: ++changed.package_total_bytes;break;
      case 3U: ++changed.package_file_count;break;
      default: changed.origin=DriverOrigin::manufacturer_folder;break;
    }
    const auto other=ytec::mediabuilder::make_driver_candidate_id_v2(changed);
    if(!expect(other && other.value()!=id.value(),
        "same-path changed package cannot resolve the previously reviewed selection")){return false;}
  }
  auto renamed=evidence;
  renamed.inf_path=L"C:\\DriverStore\\storage\\renamed.inf";
  const auto other=ytec::mediabuilder::make_driver_candidate_id_v2(renamed);
  if(!expect(other && other.value()!=id.value(),"selection also binds the exact INF path")){return false;}
  auto case_only=evidence;case_only.inf_path=L"c:\\driverstore\\STORAGE\\STORAGE.INF";
  const auto same=ytec::mediabuilder::make_driver_candidate_id_v2(case_only);
  if(!expect(same && same.value()==id.value(),"ordinary path case variation preserves identity")){return false;}
  auto missing=evidence;missing.package_tree_sha256.clear();
  return expect(!ytec::mediabuilder::make_driver_candidate_id_v2(missing),
      "missing content seal cannot produce a selection token");
}
bool test_source_lease_prevents_mutation_until_released() {
  using ytec::clonecore::UniqueHandle;
  const auto root=std::filesystem::current_path()/
      (L"driver-source-lease-"+std::to_wstring(GetCurrentProcessId())+
       L"-"+std::to_wstring(GetTickCount64()));
  const auto package=root/L"package";
  const auto nested=package/L"nested";
  const auto inf=package/L"storage.inf";
  const auto cat=package/L"storage.cat";
  const auto sys=nested/L"control.sys";
  std::error_code error;
  if(!std::filesystem::create_directories(nested,error) || error){return false;}
  struct Cleanup final {
    std::filesystem::path root;
    ~Cleanup(){std::error_code ignored;
      for(const auto& relative:{L"package/nested/control.sys",L"package/storage.inf",
          L"package/storage.cat",L"package/unexpected.sys",L"tools/dism.exe",L"tools",L"mount",L"package/nested",L"package",L""}) {
        std::filesystem::remove(root/relative,ignored);
      }
    }
  } cleanup{root};
  const auto empty=ytec::mediabuilder::hold_driver_source_tree(package);
  if(!expect(!empty && empty.error().native_code==ERROR_FILE_NOT_FOUND,
      "empty source cannot acquire a successful lease")){return false;}
  for(const auto& entry:std::array<std::pair<std::filesystem::path,std::string>,3U>{
      std::pair{inf,std::string("synthetic inf")},
      std::pair{cat,std::string("synthetic catalog")},
      std::pair{sys,std::string("synthetic sys")}}) {
    std::ofstream file(entry.first,std::ios::binary);file<<entry.second;
    if(!file){return false;}
  }
  auto opened=ytec::mediabuilder::hold_driver_source_tree(package);
  if(!expect(opened.has_value(),"regular synthetic source tree lease")){return false;}
  auto lease=opened.take_value();
  if(!expect(lease && lease->fingerprint().file_count==3U && lease->fingerprint().total_bytes==43U,
      "lease describes every nested source file")){return false;}
  UniqueHandle read(CreateFileW(sys.c_str(),GENERIC_READ,FILE_SHARE_READ,
      nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
  const bool readable=expect(read.valid(),"DISM-compatible read still permitted");
  bool blocked=true;
  for(const auto& path:{inf,cat,sys}) {
    UniqueHandle writer(CreateFileW(path.c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    const DWORD write_error=GetLastError();
    UniqueHandle deleter(CreateFileW(path.c_str(),DELETE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    const DWORD delete_error=GetLastError();
    blocked=expect(!writer.valid() && write_error==ERROR_SHARING_VIOLATION &&
        !deleter.valid() && delete_error==ERROR_SHARING_VIOLATION,
        "all source files deny write and delete while lease is alive") && blocked;
  }
  const BOOL renamed=MoveFileExW(root.c_str(),(root.native()+L"-renamed").c_str(),0U);
  const bool parent_held=expect(!renamed && GetLastError()==ERROR_SHARING_VIOLATION,
      "source ancestor cannot be renamed during injection");
  if(renamed){MoveFileExW((root.native()+L"-renamed").c_str(),root.c_str(),0U);}
  bool directory_writes_blocked=true;
  for(const auto& path:{root,package,nested}) {
    UniqueHandle directory_writer(CreateFileW(path.c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    directory_writes_blocked=expect(!directory_writer.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,
        "non-volume-root directory write access remains denied during source lease")&&directory_writes_blocked;
  }
  const bool fresh=expect(lease->revalidate().has_value(),"unchanged held source passes revalidation");
  // Directory handles do not freeze membership. A new entry must be noticed.
  {std::ofstream extra(package/L"unexpected.sys",std::ios::binary);extra<<"unexpected";}
  const auto changed=lease->revalidate();
  const bool detects_addition=expect(!changed && changed.error().code==ytec::clonecore::ErrorCode::identity_mismatch,
      "a newly added file invalidates the source tree");
  read.reset();lease.reset();
  UniqueHandle writer_after(CreateFileW(sys.c_str(),GENERIC_WRITE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
      nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
  const bool released=expect(writer_after.valid(),"source lease releases all file handles");
  const auto writer_conflict=ytec::mediabuilder::hold_driver_source_tree(package);
  const bool rejects_writer=expect(!writer_conflict && writer_conflict.error().native_code==ERROR_SHARING_VIOLATION,
      "preexisting writer prevents acquiring an immutable source lease");
  writer_after.reset();
  std::filesystem::create_directory(root/L"tools",error);
  std::filesystem::create_directory(root/L"mount",error);
  {std::ofstream dism(root/L"tools/dism.exe",std::ios::binary);dism<<"unsigned test executable";}
  const auto missing_api=ytec::mediabuilder::hold_signed_dism_api_runtime_tree(root/L"tools/dism.exe");
  const bool missing_api_rejected=expect(!missing_api && missing_api.error().code==ytec::clonecore::ErrorCode::verification_failed &&
      missing_api.error().native_code==ERROR_FILE_NOT_FOUND,"exact dismapi.dll must be present and held before any runtime can be accepted");
  auto evidence=valid_evidence('a',DriverOrigin::manufacturer_folder);
  evidence.inf_path=inf;evidence.catalog_path=cat;evidence.package_root=package;
  const std::array<DriverPackageCandidate,1U> candidates{
      ytec::mediabuilder::evaluate_driver_candidate(evidence)};
  auto adk=verified_adk();adk.dism_path=root/L"tools/dism.exe";
  const std::array<std::string,1U> selected{hash_text('a')};
  auto plan=ytec::mediabuilder::build_driver_injection_plan(adk,root/L"mount",candidates,selected);
  if(!expect(plan.has_value(),"unsigned native DISM rejection fixture plan")){return false;}
  const auto untrusted=ytec::mediabuilder::hold_driver_injection_sources(plan.value());
  const bool trust_rejected=expect(!untrusted && untrusted.error().code==ytec::clonecore::ErrorCode::verification_failed,
      "claimed trust evidence cannot replace native Microsoft executable trust verification");
  UniqueHandle after_failure(CreateFileW(inf.c_str(),GENERIC_WRITE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
  const bool failure_released=expect(after_failure.valid(),"native trust failure releases the source holds");
  return readable && blocked && parent_held && directory_writes_blocked && fresh && detects_addition && released &&
      rejects_writer && trust_rejected && failure_released && missing_api_rejected;
}

ytec::mediabuilder::AdkCandidateReport verified_adk() {
  return ytec::mediabuilder::AdkCandidateReport{
      .architecture = L"amd64",
      .dism_path = L"C:\\VerifiedADK\\Deployment Tools\\amd64\\DISM\\dism.exe",
      .microsoft_tools_trusted = true,
      .media_creation_permitted = true,
  };
}

// The only double is the external WIM/DISM boundary. A successful command
// requires a fresh validation lease; no real WIM or host driver is modified.
class InjectionSession final : public ytec::mediabuilder::IDriverInjectionSession {
 public:
  ytec::clonecore::Status finish() override {
    if(finish_error){return ytec::clonecore::Status::failure({.code=ytec::clonecore::ErrorCode::query_failed,.native_code=ERROR_BUSY,
        .operation=L"Synthetic terminal SDK",.message=L"unknown"});}
    return ytec::clonecore::success_status();
  }
  bool finish_error{};
  InjectionSession(std::size_t fail_check, std::uint32_t exit_code,
      std::size_t& launch_attempts, bool only_usb)
      : fail_check_(fail_check), exit_code_(exit_code), launch_attempts_(launch_attempts), only_usb_(only_usb) {}
  ytec::clonecore::Status revalidate_before_command(
      const ytec::mediabuilder::DriverInjectionPlan&, std::size_t index) override {
    if (index == fail_check_) {
      return ytec::clonecore::Status::failure({
          .code=ytec::clonecore::ErrorCode::identity_mismatch,
          .native_code=ERROR_INVALID_DATA,.operation=L"Test changed driver",
          .message=L"Changed after selection"});
    }
    authorized_index_=index;
    return ytec::clonecore::success_status();
  }
  ytec::clonecore::Result<std::uint32_t> add_driver(
      const ytec::mediabuilder::DriverInjectionCommand& command) override {
    ++launch_attempts_;
    const std::wstring path=executed_==0U && !only_usb_
        ? L"/Driver:C:\\DriverStore\\storage\\storage.inf"
        : L"/Driver:C:\\DriverStore\\usb\\usb.inf";
    if (authorized_index_!=executed_ || command.executable!=L"C:\\VerifiedADK\\Deployment Tools\\amd64\\DISM\\dism.exe" ||
        command.arguments!=std::vector<std::wstring>{L"/English",L"/Image:C:\\OwnedMedia\\mount",L"/Add-Driver",path}) {
      return ytec::clonecore::Result<std::uint32_t>::failure({
          .code=ytec::clonecore::ErrorCode::identity_mismatch,
          .native_code=ERROR_INVALID_DATA,.operation=L"Test unauthorized DISM",
          .message=L"Missing fresh validation or wrong command"});
    }
    authorized_index_=static_cast<std::size_t>(-1);++executed_;
    return ytec::clonecore::Result<std::uint32_t>::success(exit_code_);
  }
 private:
  std::size_t fail_check_{};
  std::uint32_t exit_code_{};
  std::size_t authorized_index_{static_cast<std::size_t>(-1)};
  std::size_t executed_{};
  std::size_t& launch_attempts_;
  bool only_usb_{};
};
class InjectionPlatform final : public ytec::mediabuilder::IDriverInjectionPlatform {
 public:
  bool finish_error{};
  bool owned_mount_matches{true};
  bool return_null_session{};
  std::size_t fail_check{static_cast<std::size_t>(-1)};
  std::uint32_t exit_code{};
  std::size_t launch_attempts{};
  bool only_usb{};
  ytec::clonecore::Result<std::unique_ptr<ytec::mediabuilder::IDriverInjectionSession>> open_verified_session(
      const ytec::mediabuilder::DriverInjectionPlan&) override {
    using Result=ytec::clonecore::Result<std::unique_ptr<ytec::mediabuilder::IDriverInjectionSession>>;
    if (!owned_mount_matches) {
      return Result::failure({.code=ytec::clonecore::ErrorCode::identity_mismatch,
          .native_code=ERROR_INVALID_DATA,.operation=L"Test different WIM",
          .message=L"Not the bound owned mount"});
    }
    if(return_null_session){return Result::success(nullptr);}
    auto session=std::make_unique<InjectionSession>(fail_check,exit_code,launch_attempts,only_usb);
    session->finish_error=finish_error;return Result::success(std::move(session));
  }
};
bool test_injection_revalidates_each_selected_command_and_requires_zero_exit() {
  std::array<DriverPackageCandidate,2U> candidates{
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('a')),
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('b'))};
  const std::array<std::string,2U> selected{hash_text('a'),hash_text('b')};
  auto plan=ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(),L"C:\\OwnedMedia\\mount",candidates,selected);
  if (!expect(plan.has_value(),"valid selected injection fixture")){return false;}
  InjectionPlatform good;
  auto result=ytec::mediabuilder::execute_driver_injection(plan.value(),good);
  if (!expect(result && result.value().completed_commands==2U,
          "all selected commands require fresh validation before success")){return false;}
  InjectionPlatform unknown_shutdown;unknown_shutdown.finish_error=true;
  const auto unknown=ytec::mediabuilder::execute_driver_injection(plan.value(),unknown_shutdown);
  if(!expect(!unknown&&unknown.error().native_code==ERROR_BUSY&&unknown_shutdown.launch_attempts==2U,
      "all commands exiting zero cannot hide unknown SDK shutdown in a success report")){return false;}
  const std::array<std::string,1U> usb_selection{hash_text('b')};
  auto usb_plan=ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(),L"C:\\OwnedMedia\\mount",candidates,usb_selection);
  if(!expect(usb_plan.has_value(),"single explicit USB fixture")){return false;}
  InjectionPlatform usb_only;usb_only.only_usb=true;
  auto usb_result=ytec::mediabuilder::execute_driver_injection(usb_plan.value(),usb_only);
  if(!expect(usb_result && usb_result.value().completed_commands==1U && usb_only.launch_attempts==1U,
      "execution consumes only the explicitly selected USB, not the unselected storage driver")){return false;}
  InjectionPlatform changed;changed.fail_check=1U;
  auto changed_result=ytec::mediabuilder::execute_driver_injection(plan.value(),changed);
  if (!expect(!changed_result && changed_result.error().code==ytec::clonecore::ErrorCode::identity_mismatch && changed.launch_attempts==1U,
          "second driver change prevents completion after first command")){return false;}
  InjectionPlatform wrong_mount;wrong_mount.owned_mount_matches=false;
  auto mount_result=ytec::mediabuilder::execute_driver_injection(plan.value(),wrong_mount);
  if (!expect(!mount_result && mount_result.error().code==ytec::clonecore::ErrorCode::identity_mismatch && wrong_mount.launch_attempts==0U,
          "wrong owned WIM rejected before driver execution")){return false;}
  InjectionPlatform restart;restart.exit_code=3010U;
  auto restart_result=ytec::mediabuilder::execute_driver_injection(plan.value(),restart);
  return expect(!restart_result && restart_result.error().native_code==3010U && restart.launch_attempts==1U,
      "nonzero DISM exit including reboot request is not silently accepted");
}

bool test_injection_empty_plan_and_null_session_are_rejected() {
  InjectionPlatform platform;
  auto empty=ytec::mediabuilder::execute_driver_injection(
      ytec::mediabuilder::DriverInjectionPlan{},platform);
  const bool empty_ok=expect(!empty && empty.error().code==ytec::clonecore::ErrorCode::invalid_argument,
      "empty plan cannot report successful driver injection");
  const std::array<DriverPackageCandidate,1U> candidates{
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('a'))};
  const std::array<std::string,1U> selected{hash_text('a')};
  auto plan=ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(),L"C:\\OwnedMedia\\mount",candidates,selected);
  if(!expect(plan.has_value(),"null-session fixture plan")){return false;}
  platform.return_null_session=true;
  auto null=ytec::mediabuilder::execute_driver_injection(plan.value(),platform);
  const bool null_ok=expect(!null && null.error().native_code==ERROR_INVALID_HANDLE,
      "missing verified mount/source lease cannot execute commands");
  return empty_ok && null_ok;
}

bool test_current_pc_trusted_x64_is_recommended() {
  const auto candidate = ytec::mediabuilder::evaluate_driver_candidate(
      valid_evidence('a'));
  return expect(candidate.selectable, "verified current driver selectable") &&
         expect(
             candidate.recommended_for_current_pc,
             "verified current driver recommended");
}

bool test_unsigned_unknown_and_wrong_architecture_fail_closed() {
  auto unsigned_evidence = valid_evidence('a');
  unsigned_evidence.signature =
      DriverSignatureState::unsigned_or_untrusted;
  const auto unsigned_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(unsigned_evidence));

  auto unknown_evidence = valid_evidence('b');
  unknown_evidence.signature = DriverSignatureState::unknown;
  const auto unknown_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(unknown_evidence));

  auto wrong_architecture = valid_evidence('c');
  wrong_architecture.architecture = DriverArchitectureState::incompatible;
  const auto incompatible_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(wrong_architecture));

  return expect(!unsigned_candidate.selectable, "unsigned not selectable") &&
         expect(
             !unsigned_candidate.recommended_for_current_pc,
             "unsigned not recommended") &&
         expect(!unknown_candidate.selectable, "unknown trust not selectable") &&
         expect(
             !incompatible_candidate.selectable,
             "non-amd64 not selectable");
}

bool test_manufacturer_driver_requires_explicit_selection() {
  const auto candidate = ytec::mediabuilder::evaluate_driver_candidate(
      valid_evidence(
          'a',
          DriverOrigin::manufacturer_folder,
          DriverCategory::usb_controller));
  return expect(candidate.selectable, "verified manufacturer driver selectable") &&
         expect(
             !candidate.recommended_for_current_pc,
             "manufacturer driver not prechecked");
}

bool test_unsafe_tree_and_incomplete_evidence_fail_closed() {
  auto unsafe = valid_evidence('a');
  unsafe.path_state = DriverPathState::unsafe;
  const auto unsafe_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(std::move(unsafe));

  auto missing_hash = valid_evidence('b');
  missing_hash.package_tree_sha256.clear();
  const auto incomplete_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(missing_hash));

  auto unsupported = valid_evidence('c');
  unsupported.category = DriverCategory::unsupported;
  const auto unsupported_candidate =
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(unsupported));

  return expect(!unsafe_candidate.selectable, "unsafe tree not selectable") &&
         expect(
             !incomplete_candidate.selectable,
             "missing immutable fingerprint not selectable") &&
         expect(
             !unsupported_candidate.selectable,
             "unrelated device class not selectable");
}

bool test_japanese_list_view_exposes_all_decisions() {
  ytec::mediabuilder::DriverDiscoveryReport report{
      .origin = DriverOrigin::current_pc,
      .completed = true,
  };
  report.candidates.push_back(
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('a')));
  auto unsigned_evidence = valid_evidence('b');
  unsigned_evidence.signature = DriverSignatureState::unknown;
  report.candidates.push_back(ytec::mediabuilder::evaluate_driver_candidate(
      std::move(unsigned_evidence)));

  const auto view = ytec::mediabuilder::make_driver_candidate_list_view(report);
  return expect(view.size() == 2U, "two view rows") &&
         expect(view[0].initially_checked, "current trusted row prechecked") &&
         expect(
             view[0].selection_label.find(L"現在のPC") != std::wstring::npos,
             "recommended Japanese label") &&
         expect(!view[1].selectable, "unknown row disabled") &&
         expect(
             view[1].selection_label.find(L"安全側") != std::wstring::npos,
             "fail-closed Japanese label") &&
         expect(
             view[1].signature_label.find(L"不明") != std::wstring::npos,
             "unknown trust shown");
}

bool test_plan_contains_only_explicit_selection_and_no_force_unsigned() {
  std::array<DriverPackageCandidate, 2U> candidates{
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('a')),
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('b')),
  };
  const std::array<std::string, 1U> selected{hash_text('b')};
  const auto plan = ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(), L"C:\\WimMount", candidates, selected);
  if (!expect(static_cast<bool>(plan), "valid immutable plan")) {
    return false;
  }
  const auto& value = plan.value();
  const bool force_unsigned = std::any_of(
      value.commands()[0].arguments.begin(),
      value.commands()[0].arguments.end(),
      [](const std::wstring& argument) {
        return argument.find(L"ForceUnsigned") != std::wstring::npos;
      });
  return expect(value.items().size() == 1U, "only selected item") &&
         expect(
             value.items()[0].candidate_id == hash_text('b'),
             "exact selected id") &&
         expect(value.commands().size() == 1U, "one DISM command") &&
         expect(
             value.commands()[0].arguments[2] == L"/Add-Driver",
             "add-driver operation") &&
         expect(!force_unsigned, "ForceUnsigned never generated") &&
         expect(
             !ytec::mediabuilder::kDriverInjectionProductionExecutionConnected,
             "product execution remains honestly disconnected");
}

bool test_plan_rejects_implicit_duplicate_and_untrusted_selection() {
  std::array<DriverPackageCandidate, 1U> candidates{
      ytec::mediabuilder::evaluate_driver_candidate(valid_evidence('a')),
  };
  const std::array<std::string, 0U> empty{};
  const auto implicit = ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(), L"C:\\WimMount", candidates, empty);

  const std::array<std::string, 2U> duplicate{
      hash_text('a'), hash_text('a')};
  const auto duplicate_plan = ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(), L"C:\\WimMount", candidates, duplicate);

  auto untrusted_evidence = valid_evidence('b');
  untrusted_evidence.signature = DriverSignatureState::unknown;
  const std::array<DriverPackageCandidate, 1U> untrusted{
      ytec::mediabuilder::evaluate_driver_candidate(
          std::move(untrusted_evidence)),
  };
  const std::array<std::string, 1U> selected_untrusted{hash_text('b')};
  const auto untrusted_plan = ytec::mediabuilder::build_driver_injection_plan(
      verified_adk(), L"C:\\WimMount", untrusted, selected_untrusted);

  auto bad_adk = verified_adk();
  bad_adk.microsoft_tools_trusted = false;
  const std::array<std::string, 1U> selected{hash_text('a')};
  const auto untrusted_dism = ytec::mediabuilder::build_driver_injection_plan(
      bad_adk, L"C:\\WimMount", candidates, selected);

  return expect(!implicit, "implicit selection rejected") &&
         expect(!duplicate_plan, "duplicate selection rejected") &&
         expect(!untrusted_plan, "untrusted driver rejected") &&
         expect(!untrusted_dism, "untrusted DISM rejected");
}

bool test_live_current_pc_discovery_preserves_fail_closed_invariants() {
  const auto report =
      ytec::mediabuilder::discover_current_pc_driver_candidates();
  if (!expect(report.completed, "live read-only PnP discovery completed")) {
    return false;
  }
  std::size_t selectable_count{};
  for (const auto& candidate : report.candidates) {
    if (!expect(
            candidate.evidence.origin == DriverOrigin::current_pc,
            "live candidate source is current PC") ||
        !expect(
            candidate.evidence.category == DriverCategory::storage_controller ||
                candidate.evidence.category == DriverCategory::usb_controller,
            "live candidate is storage or USB only")) {
      return false;
    }
    if (candidate.selectable &&
        (!expect(
             candidate.evidence.architecture ==
                 DriverArchitectureState::amd64_verified,
             "selectable live driver is amd64") ||
         !expect(
             candidate.evidence.signature ==
                 DriverSignatureState::trusted_signed,
             "selectable live driver is trusted") ||
         !expect(
             candidate.evidence.path_state ==
                 DriverPathState::verified_regular_tree,
             "selectable live driver has safe tree"))) {
      return false;
    }
    if (candidate.selectable) {
      ++selectable_count;
    }
  }
  std::cout << "INFO: live current-PC driver candidates="
            << report.candidates.size()
            << ", selectable=" << selectable_count
            << ", diagnostics=" << report.diagnostics.size() << '\n';
  return expect(!report.candidates.empty(), "live related candidates found") &&
         expect(selectable_count != 0U, "live trusted amd64 candidate found");
}

}  // namespace

int main() {
  if(!test_selection_id_changes_when_reviewed_content_changes()){return 1;}
  // Unknown/unmounted drive letters are not local evidence. This fails if
  // the native drive-type gate is omitted and the path reaches CreateFile.
  bool unknown_drive_ok=false;
  const DWORD drives=GetLogicalDrives();
  for(unsigned index=25U;index>2U;--index) {
    if((drives & (1UL<<index))==0U) {
      const std::filesystem::path unknown=std::wstring(1U,static_cast<wchar_t>(L'A'+index))+L":\\driver-package";
      const auto rejected=ytec::mediabuilder::hold_driver_source_tree(unknown);
      unknown_drive_ok=expect(!rejected && rejected.error().code==ytec::clonecore::ErrorCode::invalid_argument &&
          rejected.error().native_code==ERROR_BAD_NETPATH,"unknown drive rejected by local-source admission before opening files");
      break;
    }
  }
  if(!expect(unknown_drive_ok,"unused drive admission case available")){return 1;}
  const bool source_lease_ok=test_source_lease_prevents_mutation_until_released();
  const bool execution_ok = test_injection_revalidates_each_selected_command_and_requires_zero_exit();
  const bool invalid_execution_ok = test_injection_empty_plan_and_null_session_are_rejected();
  const bool passed = source_lease_ok && execution_ok && invalid_execution_ok &&
                      test_current_pc_trusted_x64_is_recommended() &&
                      test_unsigned_unknown_and_wrong_architecture_fail_closed() &&
                      test_manufacturer_driver_requires_explicit_selection() &&
                      test_unsafe_tree_and_incomplete_evidence_fail_closed() &&
                      test_japanese_list_view_exposes_all_decisions() &&
                      test_plan_contains_only_explicit_selection_and_no_force_unsigned() &&
                      test_plan_rejects_implicit_duplicate_and_untrusted_selection() &&
                      test_live_current_pc_discovery_preserves_fail_closed_invariants();
  if (!passed) {
    return 1;
  }
  std::cout << "PASS: MediaBuilder driver selection and immutable plan tests\n";
  return 0;
}
