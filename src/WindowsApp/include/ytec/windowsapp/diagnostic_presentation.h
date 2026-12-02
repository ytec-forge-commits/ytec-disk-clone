#pragma once

#include "ytec/windowsapp/first_run_guidance.h"
#include "ytec/windowsapp/localization.h"
#include "ytec/windowsapp/startup_data_policy.h"

namespace ytec::windowsapp {

// Presentation state only. Never use these reasons to grant write permission.
enum class StartupLogIsolationReason : std::uint8_t {
  awaiting_targets,
  protected_disk,
  identity_unverified,
  changed_after_probe,
  changed_after_log_creation,
  sink_attachment_failed,
};

enum class FirstRunGuidanceUiStatus : std::uint8_t {
  none,
  malformed,
  newer_schema,
  storage_unavailable,
  save_blocked,
  save_failed,
  saved,
  saved_with_backup,
};

// Render from typed state on each paint/language change. Raw diagnostics and
// paths stay outside primary UI text; the native code remains available.
[[nodiscard]] std::wstring format_startup_data_reason(
    const StartupDataPolicy& policy,
    StartupLogIsolationReason isolation,
    UiLanguage language);

[[nodiscard]] FirstRunGuidanceUiStatus first_run_guidance_inspection_status(
    FirstRunGuidanceDocumentState state) noexcept;

[[nodiscard]] std::wstring format_first_run_guidance_status(
    FirstRunGuidanceUiStatus status,
    std::uint32_t native_code,
    UiLanguage language);

}  // namespace ytec::windowsapp
