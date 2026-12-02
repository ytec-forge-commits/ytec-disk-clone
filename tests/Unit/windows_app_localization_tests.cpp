#include "ytec/windowsapp/localization.h"
#include "ytec/windowsapp/diagnostic_presentation.h"
#include "ytec/windowsapp/combo_labels.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {

void check(const bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

ytec::windowsapp::WindowsLanguageId english_ui_language() noexcept {
  return 0x0809U;
}

void verify_language_detection() {
  using ytec::windowsapp::UiLanguage;
  using ytec::windowsapp::language_from_windows_language_id;

  check(
      language_from_windows_language_id(0x0411U) == UiLanguage::japanese,
      "Japanese Windows UI must select Japanese");
  check(
      language_from_windows_language_id(0x0409U) == UiLanguage::english &&
          language_from_windows_language_id(0x0809U) ==
              UiLanguage::english,
      "every English Windows sublanguage must select English");
  check(
      language_from_windows_language_id(0x040CU) == UiLanguage::japanese,
      "unsupported Windows UI languages must fall back to Japanese");
  check(
      ytec::windowsapp::determine_default_ui_language(
          english_ui_language) == UiLanguage::english,
      "injected Windows UI language must be used for deterministic tests");
}

void verify_catalog() {
  using ytec::windowsapp::StringId;
  using ytec::windowsapp::UiLanguage;
  using ytec::windowsapp::localized_string;

  const auto count = static_cast<unsigned int>(StringId::count);
  for (unsigned int index = 0U; index < count; ++index) {
    const auto id = static_cast<StringId>(index);
    check(
        !localized_string(UiLanguage::japanese, id).empty(),
        "every StringId must have a Japanese string");
    check(
        !localized_string(UiLanguage::english, id).empty(),
        "every StringId must have an English string");
  }

  const auto invalid_language = static_cast<UiLanguage>(0xFFU);
  check(
      localized_string(invalid_language, StringId::safety_type_uppercase_ok) ==
          localized_string(
              UiLanguage::japanese,
              StringId::safety_type_uppercase_ok),
      "unsupported UiLanguage values must fall back to Japanese");
  check(
      localized_string(
          UiLanguage::english,
          static_cast<StringId>(0xFFFFU)).empty(),
      "invalid StringId values must not return unrelated text");
}

void verify_core_safety_meaning() {
  using ytec::windowsapp::StringId;
  using ytec::windowsapp::UiLanguage;
  using ytec::windowsapp::localized_string;

  const auto japanese_confirmation = localized_string(
      UiLanguage::japanese, StringId::safety_type_uppercase_ok);
  const auto english_confirmation = localized_string(
      UiLanguage::english, StringId::safety_type_uppercase_ok);
  check(
      japanese_confirmation.find(L"OK") != std::wstring_view::npos &&
          english_confirmation.find(L"OK") != std::wstring_view::npos,
      "both languages must preserve the exact uppercase OK confirmation");

  const auto japanese_identity = localized_string(
      UiLanguage::japanese, StringId::safety_verify_stable_identity);
  const auto english_identity = localized_string(
      UiLanguage::english, StringId::safety_verify_stable_identity);
  check(
      japanese_identity.find(L"シリアル末尾") != std::wstring_view::npos &&
          english_identity.find(L"serial-number suffix") !=
              std::wstring_view::npos,
      "both languages must require stable identity details");
}

void verify_combo_relabel_preserves_choices() {
  // A real native list catches changes to item data/order or an unintended
  // reset to the first (potentially destructive) mode on language switching.
  const HWND parent = CreateWindowExW(0, L"STATIC", L"", 0,
      0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
  if (parent == nullptr) {
    check(false, "create hidden test parent");
    return;
  }
  const HWND combo = CreateWindowExW(0, L"COMBOBOX", L"",
      WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 100, 100,
      parent, nullptr, nullptr, nullptr);
  if (combo == nullptr) {
    DestroyWindow(parent);
    check(false, "create hidden test combo");
    return;
  }
  constexpr std::array<std::wstring_view, 3> original{L"exact", L"shrink", L"rescue"};
  constexpr std::array<std::wstring_view, 3> translated{L"通常", L"縮小", L"救出"};
  constexpr std::array<LPARAM, 3> identities{0x100000001LL, 27, 93};
  for (std::size_t index = 0; index < original.size(); ++index) {
    check(SendMessageW(combo, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(original[index].data())) ==
        static_cast<LRESULT>(index), "seed native choices");
    SendMessageW(combo, CB_SETITEMDATA, index, identities[index]);
  }
  SendMessageW(combo, CB_SETCURSEL, 2, 0);
  EnableWindow(combo, FALSE);
  check(ytec::windowsapp::relabel_combo_choices(combo, translated),
      "language switch must relabel an existing native list");
  check(SendMessageW(combo, CB_GETCOUNT, 0, 0) == 3 &&
      SendMessageW(combo, CB_GETCURSEL, 0, 0) == 2 && !IsWindowEnabled(combo),
      "language switch must preserve selection, count and disabled state");
  for (std::size_t index = 0; index < identities.size(); ++index) {
    check(SendMessageW(combo, CB_GETITEMDATA, index, 0) == identities[index],
        "every choice must retain its full-width identity");
    std::array<wchar_t, 32> text{};
    SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
    check(std::wstring_view(text.data()) == translated[index],
        "labels must change in their original order");
  }
  SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
  check(ytec::windowsapp::relabel_combo_choices(combo, original) &&
      SendMessageW(combo, CB_GETCURSEL, 0, 0) == CB_ERR,
      "an unselected list must remain unselected");
  check(!ytec::windowsapp::relabel_combo_choices(combo,
      std::span(translated).first(2)) &&
      SendMessageW(combo, CB_GETCOUNT, 0, 0) == 3,
      "mismatched choices must be refused without resetting the list");
  check(!ytec::windowsapp::relabel_combo_choices(parent, translated) &&
      !ytec::windowsapp::relabel_combo_choices(nullptr, translated),
      "only native combo controls may be relabelled");
  DestroyWindow(parent);
}

void verify_typed_diagnostic_rendering() {
  using namespace ytec::windowsapp;
  StartupDataPolicy policy{.storage=StartupDataStorage::unavailable,
      .issue=StartupDataIssue::write_probe_failed,
      .data_directory=L"D:\\SyntheticPrivate\\hidden", .diagnostic=L"password=synthetic-secret",
      .native_code=12345};
  const auto english = format_startup_data_reason(policy,
      StartupLogIsolationReason::awaiting_targets, UiLanguage::english);
  check(english.find(L"read-back") != std::wstring::npos &&
      english.find(L"12345") != std::wstring::npos,
      "a failed write probe must explain its failed checks and retain the native code in English");
  check(english.find(L"synthetic-secret") == std::wstring::npos &&
      english.find(L"SyntheticPrivate") == std::wstring::npos,
      "primary diagnostic reasons must not copy raw secrets or local paths");
  policy.storage=StartupDataStorage::bounded_ram;
  policy.issue=StartupDataIssue::none;
  policy.native_code=0;
  for (const auto reason : {StartupLogIsolationReason::awaiting_targets,
      StartupLogIsolationReason::protected_disk,StartupLogIsolationReason::identity_unverified,
      StartupLogIsolationReason::changed_after_probe,StartupLogIsolationReason::changed_after_log_creation,
      StartupLogIsolationReason::sink_attachment_failed}) {
    for (const auto language : {UiLanguage::japanese,UiLanguage::english}) {
      const auto text=format_startup_data_reason(policy,reason,language);
      check(!text.empty() && text.size()<512,"all RAM isolation states need bounded localized explanations");
      if (language==UiLanguage::english) {
        for (const auto character:text) {
          check(!(character>=0x3040 && character<=0x9FFF),
              "an English isolation reason must not retain a Japanese primary explanation");
        }
      }
    }
  }
  const auto before=policy;
  const auto protected_text=format_startup_data_reason(policy,
      StartupLogIsolationReason::protected_disk,UiLanguage::english);
  const auto waiting_text=format_startup_data_reason(policy,
      StartupLogIsolationReason::awaiting_targets,UiLanguage::english);
  check(protected_text.find(L"same physical disk")!=std::wstring::npos &&
      waiting_text.find(L"identified")!=std::wstring::npos && protected_text!=waiting_text,
      "permanent source/target isolation must not be rendered as still waiting for identification");
  check(policy.storage==before.storage && policy.issue==before.issue &&
      policy.diagnostic==before.diagnostic && policy.native_code==before.native_code,
      "language rendering must never alter the startup write/storage decision");
  for (const auto language : {UiLanguage::japanese,UiLanguage::english}) {
    for (const auto issue : {StartupDataIssue::executable_path_unavailable,
        StartupDataIssue::executable_path_invalid,StartupDataIssue::application_directory_unsafe,
        StartupDataIssue::data_directory_unavailable,StartupDataIssue::data_directory_unsafe,
        StartupDataIssue::write_probe_failed,StartupDataIssue::unexpected_failure}) {
      policy.storage=StartupDataStorage::unavailable; policy.issue=issue;
      const auto text=format_startup_data_reason(policy,StartupLogIsolationReason::awaiting_targets,language);
      check(!text.empty() && text.size()<512,
          "every blocked storage reason must remain present and bounded in both languages");
    }
  }
  policy.storage=static_cast<StartupDataStorage>(255);
  check(format_startup_data_reason(policy,StartupLogIsolationReason::awaiting_targets,UiLanguage::english)
      .find(L"could not be verified")!=std::wstring::npos,
      "unknown storage must not be presented as successfully verified");
  check(format_startup_data_reason(policy,StartupLogIsolationReason::awaiting_targets,static_cast<UiLanguage>(255))==
      format_startup_data_reason(policy,StartupLogIsolationReason::awaiting_targets,UiLanguage::japanese),
      "unsupported diagnostic locale must use the Japanese fallback");
  using State=FirstRunGuidanceDocumentState;
  using Status=FirstRunGuidanceUiStatus;
  check(first_run_guidance_inspection_status(State::malformed)==Status::malformed &&
      first_run_guidance_inspection_status(State::newer_schema)==Status::newer_schema &&
      first_run_guidance_inspection_status(State::storage_unavailable)==Status::storage_unavailable &&
      first_run_guidance_inspection_status(State::acknowledged)==Status::none &&
      first_run_guidance_inspection_status(static_cast<State>(255))==Status::storage_unavailable,
      "inspection must distinguish preserved malformed/newer settings and never imply a successful save");
  check(format_first_run_guidance_status(Status::newer_schema,0,UiLanguage::english).find(L"newer")!=std::wstring::npos &&
      format_first_run_guidance_status(Status::save_failed,55,UiLanguage::english).find(L"55")!=std::wstring::npos &&
      format_first_run_guidance_status(Status::saved_with_backup,0,UiLanguage::english).find(L"backup")!=std::wstring::npos &&
      format_first_run_guidance_status(Status::none,0,UiLanguage::english).empty(),
      "guide diagnostics must render preservation, save failure codes and retained recovery backups distinctly");
  for (const auto language : {UiLanguage::japanese,UiLanguage::english}) {
    for (const auto status : {Status::malformed,Status::newer_schema,Status::storage_unavailable,
        Status::save_blocked,Status::save_failed,Status::saved,Status::saved_with_backup}) {
      const auto text=format_first_run_guidance_status(status,0,language);
      check(!text.empty() && text.size()<512,"every guide result needs bounded bilingual text");
    }
  }
}
}  // namespace

int main() {
  verify_language_detection();
  verify_catalog();
  verify_core_safety_meaning();
  verify_combo_relabel_preserves_choices();
  verify_typed_diagnostic_rendering();
  std::cout << "windows app localization tests: PASS\n";
  return 0;
}
