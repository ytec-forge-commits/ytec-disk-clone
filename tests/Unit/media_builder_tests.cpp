#include "ytec/mediabuilder/adk_detection.h"

#include <Windows.h>

#include <filesystem>
#include <array>
#include <cwctype>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace {

using ytec::mediabuilder::PathKind;

struct MockEntry final {
  PathKind kind{PathKind::missing};
  std::string contents;
  bool microsoft_trusted{};
};

class MockAdkEnvironment final
    : public ytec::mediabuilder::IAdkEnvironment {
 public:
  void add_directory(const std::filesystem::path& path) {
    entries_[key(path)] = MockEntry{PathKind::directory, {}, false};
  }

  void add_file(
      const std::filesystem::path& path,
      std::string contents = {},
      bool microsoft_trusted = false) {
    entries_[key(path)] = MockEntry{
        PathKind::regular_file,
        std::move(contents),
        microsoft_trusted,
    };
  }

  void add_reparse_point(const std::filesystem::path& path) {
    entries_[key(path)] = MockEntry{PathKind::reparse_point, {}, false};
  }

  [[nodiscard]] ytec::clonecore::Result<PathKind> classify_path(
      const std::filesystem::path& path) override {
    const auto found = entries_.find(key(path));
    return ytec::clonecore::Result<PathKind>::success(
        found == entries_.end() ? PathKind::missing : found->second.kind);
  }

  [[nodiscard]] ytec::clonecore::Result<std::string> read_text_file(
      const std::filesystem::path& path,
      std::size_t maximum_bytes) override {
    const auto found = entries_.find(key(path));
    if (found == entries_.end() ||
        found->second.kind != PathKind::regular_file) {
      return ytec::clonecore::Result<std::string>::failure(
          test_error(ERROR_FILE_NOT_FOUND));
    }
    if (found->second.contents.size() > maximum_bytes) {
      return ytec::clonecore::Result<std::string>::failure(
          test_error(ERROR_FILE_TOO_LARGE));
    }
    return ytec::clonecore::Result<std::string>::success(
        found->second.contents);
  }

  [[nodiscard]] ytec::clonecore::Status verify_microsoft_signed_executable(
      const std::filesystem::path& path) override {
    const auto found = entries_.find(key(path));
    if (found != entries_.end() && found->second.microsoft_trusted) {
      return ytec::clonecore::success_status();
    }
    return ytec::clonecore::Status::failure(
        test_error(static_cast<DWORD>(TRUST_E_NOSIGNATURE)));
  }

  [[nodiscard]] ytec::clonecore::Result<ytec::mediabuilder::FileVersion>
  query_file_version(const std::filesystem::path& path) override {
    const auto found = file_versions_.find(key(path));
    return ytec::clonecore::Result<ytec::mediabuilder::FileVersion>::success(
        found == file_versions_.end() ? file_version_ : found->second);
  }

  [[nodiscard]] ytec::clonecore::Result<std::wstring>
  query_msi_product_version(std::wstring_view code) override {
    const auto error = product_errors_.find(std::wstring(code));
    if (error != product_errors_.end()) {
      return ytec::clonecore::Result<std::wstring>::failure(test_error(error->second));
    }
    if (current_cohort_) {
      const auto found=products_.find(std::wstring(code));
      if(found==products_.end()) {return ytec::clonecore::Result<std::wstring>::failure(test_error(ERROR_UNKNOWN_PRODUCT));}
      return ytec::clonecore::Result<std::wstring>::success(found->second);
    }
    if(code!=L"{7C2ACA41-3E86-6C9C-D31E-E893512BD9BA}") {
      return ytec::clonecore::Result<std::wstring>::failure(test_error(ERROR_UNKNOWN_PRODUCT));
    }
    return ytec::clonecore::Result<std::wstring>::success(product_version_);
  }

  // Expected metadata comes from the audited source, independently of the
  // detector's release profile.
  [[nodiscard]] ytec::clonecore::Result<std::string> query_file_sha256(
      const std::filesystem::path& path,std::uint64_t expected_bytes) override {
    const auto found=digests_.find(key(path));
    if(found==digests_.end() || found->second.first!=expected_bytes) {
      return ytec::clonecore::Result<std::string>::failure(test_error(ERROR_BAD_LENGTH));
    }
    return ytec::clonecore::Result<std::string>::success(found->second.second);
  }

  void set_current_product(std::wstring code,std::wstring version) {
    current_cohort_=true;products_[std::move(code)]=std::move(version);
  }
  void remove_current_product(std::wstring_view code) {products_.erase(std::wstring(code));}
  void set_digest(const std::filesystem::path& path,std::uint64_t bytes,std::string digest) {
    digests_[key(path)]={bytes,std::move(digest)};
  }
  void set_product_error(std::wstring code, DWORD error) {
    product_errors_[std::move(code)] = error;
  }
  void set_path_version(const std::filesystem::path& path,
                        ytec::mediabuilder::FileVersion version) {
    file_versions_[key(path)] = version;
  }

  [[nodiscard]] ytec::clonecore::Result<bool> is_msi_patch_applied(
      std::wstring_view,
      std::wstring_view) override {
    return ytec::clonecore::Result<bool>::success(patches_applied_);
  }

  void set_file_version(ytec::mediabuilder::FileVersion version) {
    file_version_ = version;
  }

  void set_product_version(std::wstring version) {
    product_version_ = std::move(version);
  }

  void set_patches_applied(bool applied) {
    patches_applied_ = applied;
  }

 private:
  static std::wstring key(const std::filesystem::path& path) {
    std::wstring value = path.lexically_normal().native();
    for (wchar_t& character : value) {
      character = static_cast<wchar_t>(towlower(character));
    }
    return value;
  }

  static ytec::clonecore::Error test_error(DWORD native_code) {
    return ytec::clonecore::Error{
        ytec::clonecore::ErrorCode::verification_failed,
        native_code,
        L"MockAdkEnvironment",
        L"mock failure",
    };
  }

  std::map<std::wstring, MockEntry> entries_;
  bool current_cohort_{};
  std::map<std::wstring,std::wstring> products_;
  std::map<std::wstring,DWORD> product_errors_;
  std::map<std::wstring,ytec::mediabuilder::FileVersion> file_versions_;
  std::map<std::wstring,std::pair<std::uint64_t,std::string>> digests_;
  ytec::mediabuilder::FileVersion file_version_{
      10U, 0U, 26100U, 8972U};
  std::wstring product_version_{L"10.1.26100.2454"};
  bool patches_applied_{true};
};

struct AdkPaths final {
  std::filesystem::path root{L"C:\\MockADK"};
  std::filesystem::path deployment{root / L"Deployment Tools"};
  std::filesystem::path winpe{root / L"Windows Preinstallation Environment"};
  std::filesystem::path copype{winpe / L"copype.cmd"};
  std::filesystem::path make_media{winpe / L"MakeWinPEMedia.cmd"};
  std::filesystem::path dism{
      deployment / L"amd64" / L"DISM" / L"dism.exe"};
  std::filesystem::path oscdimg{
      deployment / L"amd64" / L"Oscdimg" / L"oscdimg.exe"};
  std::filesystem::path wim{
      winpe / L"amd64" / L"en-us" / L"winpe.wim"};
};

void add_complete_layout(
    MockAdkEnvironment& environment,
    const AdkPaths& paths,
    std::string make_media_contents = "if /I %1==/bootex echo supported") {
  environment.add_directory(paths.root);
  environment.add_directory(paths.deployment);
  environment.add_directory(paths.winpe);
  environment.add_file(paths.copype, "@echo off");
  environment.add_file(
      paths.make_media, std::move(make_media_contents));
  environment.add_file(paths.dism, {}, true);
  environment.add_file(paths.oscdimg, {}, true);
  environment.add_file(paths.wim);
}

bool has_diagnostic(
    const ytec::mediabuilder::AdkCandidateReport& report,
    std::string_view code) {
  for (const auto& diagnostic : report.diagnostics) {
    if (diagnostic.code == code) {
      return true;
    }
  }
  return false;
}

bool expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
  }
  return true;
}

constexpr std::array<std::wstring_view,9> kCurrentProducts{
  L"{A748CBCD-A4EA-8B0E-26F4-8361852E3D5A}",L"{6E30C55D-3215-F656-5C0F-5DC148F16E82}",
  L"{BE487CBE-40A4-4A08-2D36-B4A13FC3E584}",L"{CFCDD5A7-FCA2-78B6-2A43-A30C5411FFAE}",
  L"{3EDA100C-328E-E7CB-F374-03FADB19E73B}",L"{D0C2EFF9-83FA-CF5C-57FB-CC322859B360}",
  L"{649819FE-9A8C-F268-8544-6EE2DE26DE74}",L"{B8AF719B-8125-6051-ADF1-675DBD8B9B78}",
  L"{345B3E17-D011-5E85-E2F7-DBF7595C6BFF}"};
struct CurrentPin {std::filesystem::path path;std::uint64_t bytes;std::string hash;};
std::array<CurrentPin,6> current_pins(const AdkPaths& p) {
  return {{{p.dism,334272,"D1C3112796A419A9ABB4EA6163ECFD50204C4868628F2EFCB3BFF74EA7F2B8C4"},
    {p.dism.parent_path()/L"dismapi.dll",1337768,"081192A3E4DF9BC6DDC9C12BDF061D8A0DF31C3515FC3E32B2E4DFB1D9CFF45C"},
    {p.oscdimg,154024,"D2709F8099DDD202BC41BCB399ECD5638503C6466F416D1A321769AF83A70C3A"},
    {p.wim,340134390,"FBCBDB1C6651AB3A69384E9D4F95F2C02321318603849453B252E21E827C8197"},
    {p.copype,6262,"7AA313CDF0E51B8C6992A80A4EFF2B85F4C914B8DD07A9620862D013F51794D6"},
    {p.make_media,8075,"B22F8638042186661C59F1539CED5909F02B27BD86553ABAA8EA2AA80E695938"}}};
}
void add_current_layout(MockAdkEnvironment& e,const AdkPaths& p) {
  add_complete_layout(e,p);
  e.add_file(p.dism.parent_path()/L"dismapi.dll",{},true);
  e.set_file_version({10,0,26100,9457});e.set_patches_applied(false);
  for(const auto code:kCurrentProducts) {e.set_current_product(std::wstring(code),L"10.1.26100.9457");}
  for(const auto& pin:current_pins(p)) {e.set_digest(pin.path,pin.bytes,pin.hash);}
}
// Catches a detector that keeps applying old MSP GUIDs to a new release or
// trusts only a version string instead of the exact current installed cohort.
bool test_exact_current_release_permits_media_without_claiming_legacy_patches() {
  MockAdkEnvironment e;const AdkPaths p;add_current_layout(e,p);
  const auto r=ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",e);
  return expect(r.media_creation_permitted,"exact installed9457 cohort permits local media") &&
    expect(r.version_and_servicing_verified,"current integrated release verified") &&
    expect(!r.oscdimg_servicing_patch_applied && !r.dism_servicing_patch_applied,"do not fabricate old MSP application");
}
bool test_current_release_rejects_each_missing_or_mixed_msi() {
  const AdkPaths p;
  for(const auto code:kCurrentProducts) {
    MockAdkEnvironment absent;add_current_layout(absent,p);absent.remove_current_product(code);
    if(!expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",absent).media_creation_permitted,"missing current MSI rejects permission")){return false;}
    MockAdkEnvironment mixed;add_current_layout(mixed,p);mixed.set_current_product(std::wstring(code),L"10.1.26100.2454");
    if(!expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",mixed).media_creation_permitted,"mixed current MSI rejects permission")){return false;}
  }
  return true;
}
bool test_current_release_rejects_each_changed_or_wrong_length_payload() {
  const AdkPaths p;
  for(const auto& pin:current_pins(p)) {
    MockAdkEnvironment changed;add_current_layout(changed,p);changed.set_digest(pin.path,pin.bytes,std::string(64,'0'));
    if(!expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",changed).media_creation_permitted,"changed current payload rejects permission")){return false;}
    MockAdkEnvironment length;add_current_layout(length,p);length.set_digest(pin.path,pin.bytes+1,pin.hash);
    if(!expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",length).media_creation_permitted,"wrong payload length rejects permission")){return false;}
  }
  return true;
}
bool test_current_release_rejects_unsigned_or_reparse_api() {
  const AdkPaths p;const auto api=p.dism.parent_path()/L"dismapi.dll";
  MockAdkEnvironment untrusted;add_current_layout(untrusted,p);untrusted.add_file(api,{},false);
  MockAdkEnvironment reparse;add_current_layout(reparse,p);reparse.add_reparse_point(api);
  return expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",untrusted).media_creation_permitted,"unsigned current API rejects permission") &&
    expect(!ytec::mediabuilder::inspect_adk_candidate(p.root,L"amd64",reparse).media_creation_permitted,"reparse current API rejects permission");
}

bool test_unreadable_current_registration_does_not_fall_back_to_legacy() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.set_product_error(
      std::wstring(kCurrentProducts.front()), ERROR_ACCESS_DENIED);
  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.base_layout_ready, "legacy layout is otherwise ready") &&
         expect(!report.media_creation_permitted, "unreadable registration blocks legacy fallback") &&
         expect(has_diagnostic(report, "ADK_CURRENT_VERSION_QUERY_FAILED"),
                "current registration failure is diagnosed");
}

bool test_current_release_rejects_each_unexpected_dism_version() {
  const AdkPaths paths;
  for (const auto& path : {paths.dism, paths.dism.parent_path() / L"dismapi.dll"}) {
    for (const auto version : {
             ytec::mediabuilder::FileVersion{10, 0, 26100, 8972},
             ytec::mediabuilder::FileVersion{10, 0, 26100, 9999}}) {
      MockAdkEnvironment environment;
      add_current_layout(environment, paths);
      environment.set_path_version(path, version);
      const auto report = ytec::mediabuilder::inspect_adk_candidate(
          paths.root, L"amd64", environment);
      if (!expect(!report.media_creation_permitted,
                  "old or unknown newer DISM does not pass exact release") ||
          !expect(has_diagnostic(report, "ADK_CURRENT_DISM_VERSION_MISMATCH"),
                  "unexpected DISM version is diagnosed")) {
        return false;
      }
    }
  }
  return true;
}

bool test_verified_layout_permits_media_creation() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.deployment_tools_present, "deployment tools present") &&
         expect(report.winpe_addon_present, "WinPE add-on present") &&
         expect(report.microsoft_tools_trusted, "Microsoft tools trusted") &&
         expect(report.bootex_supported, "/bootex detected") &&
         expect(report.base_layout_ready, "base layout ready") &&
         expect(report.bootex_layout_ready, "bootex layout ready") &&
         expect(report.version_and_servicing_verified, "servicing verified") &&
         expect(report.oscdimg_servicing_patch_applied, "Oscdimg patch") &&
         expect(report.dism_servicing_patch_applied, "DISM patch") &&
         expect(report.media_creation_permitted, "media creation permitted") &&
         expect(has_diagnostic(report, "ADK_LAYOUT_READY"), "ready diagnostic") &&
         expect(
             has_diagnostic(
                 report, "ADK_VERSION_SERVICING_VERIFIED"),
             "servicing verified diagnostic");
}

bool test_missing_servicing_patch_fails_closed() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.set_patches_applied(false);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.base_layout_ready, "layout remains ready") &&
         expect(!report.version_and_servicing_verified, "servicing blocked") &&
         expect(!report.media_creation_permitted, "creation blocked") &&
         expect(
             has_diagnostic(
                 report, "ADK_OSCDIMG_SERVICING_PATCH_MISSING"),
             "Oscdimg patch diagnostic") &&
         expect(
             has_diagnostic(report, "ADK_DISM_SERVICING_PATCH_MISSING"),
             "DISM patch diagnostic");
}

bool test_unexpected_dism_version_fails_closed() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.set_file_version({10U, 0U, 26100U, 2454U});

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.base_layout_ready, "layout remains ready") &&
         expect(!report.version_and_servicing_verified, "version blocked") &&
         expect(!report.media_creation_permitted, "creation blocked") &&
         expect(
             has_diagnostic(report, "ADK_DISM_VERSION_UNSUPPORTED"),
             "DISM version diagnostic");
}

bool test_unexpected_product_version_fails_closed() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.set_product_version(L"10.1.99999.1");

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.base_layout_ready, "layout remains ready") &&
         expect(!report.version_and_servicing_verified, "product blocked") &&
         expect(!report.media_creation_permitted, "creation blocked") &&
         expect(
             has_diagnostic(report, "ADK_VERSION_UNSUPPORTED"),
             "product version diagnostic");
}

bool test_old_layout_stays_base_only() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths, "@echo off");

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(report.base_layout_ready, "base layout remains ready") &&
         expect(!report.bootex_layout_ready, "bootex layout blocked") &&
         expect(
             has_diagnostic(report, "ADK_BOOTEX_NOT_SUPPORTED"),
             "missing bootex warning");
}

bool test_missing_winpe_addon_fails_closed() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  environment.add_directory(paths.root);
  environment.add_directory(paths.deployment);
  environment.add_file(paths.dism, {}, true);
  environment.add_file(paths.oscdimg, {}, true);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(!report.base_layout_ready, "base layout blocked") &&
         expect(
             has_diagnostic(report, "ADK_WINPE_ADDON_MISSING"),
             "WinPE add-on diagnostic");
}

bool test_reparse_tool_is_rejected() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.add_reparse_point(paths.oscdimg);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(!report.base_layout_ready, "reparse blocks readiness") &&
         expect(
             has_diagnostic(report, "ADK_REPARSE_POINT_REJECTED"),
             "reparse diagnostic");
}

bool test_unsigned_tool_is_rejected() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);
  environment.add_file(paths.oscdimg, {}, false);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"amd64", environment);
  return expect(!report.microsoft_tools_trusted, "unsigned tool untrusted") &&
         expect(!report.base_layout_ready, "unsigned tool blocks readiness") &&
         expect(
             has_diagnostic(report, "ADK_MICROSOFT_SIGNATURE_REQUIRED"),
             "signature diagnostic");
}

bool test_non_amd64_is_rejected() {
  MockAdkEnvironment environment;
  const AdkPaths paths;
  add_complete_layout(environment, paths);

  const auto report = ytec::mediabuilder::inspect_adk_candidate(
      paths.root, L"x86", environment);
  return expect(!report.base_layout_ready, "x86 blocked") &&
         expect(
             has_diagnostic(report, "ADK_ARCHITECTURE_UNSUPPORTED"),
             "architecture diagnostic");
}

}  // namespace

int main() {
  const bool passed = test_exact_current_release_permits_media_without_claiming_legacy_patches() &&
                      test_current_release_rejects_each_missing_or_mixed_msi() &&
                      test_current_release_rejects_each_changed_or_wrong_length_payload() &&
                      test_current_release_rejects_unsigned_or_reparse_api() &&
                      test_unreadable_current_registration_does_not_fall_back_to_legacy() &&
                      test_current_release_rejects_each_unexpected_dism_version() &&
                      test_verified_layout_permits_media_creation() &&
                      test_missing_servicing_patch_fails_closed() &&
                      test_unexpected_dism_version_fails_closed() &&
                      test_unexpected_product_version_fails_closed() &&
                      test_old_layout_stays_base_only() &&
                      test_missing_winpe_addon_fails_closed() &&
                      test_reparse_tool_is_rejected() &&
                      test_unsigned_tool_is_rejected() &&
                      test_non_amd64_is_rejected();
  if (!passed) {
    return 1;
  }
  std::cout << "PASS: MediaBuilder ADK detection tests\n";
  return 0;
}
