#pragma once

#include "ytec/windowsapp/online_image_restore_resume.h"
#include "ytec/windowsapp/localization.h"

namespace ytec::windowsapp {

// Internal UI binding. Digests/operation IDs are never rendered to users.
struct WindowsRestoreResumeReviewV1 final {
  operationcore::ResumeSlotBinding binding;
  clonecore::StableDiskIdentity target;
  operationcore::Sha256Digest initial_layout_hash{};
  std::uint64_t verified_bytes{};
  std::uint64_t expected_bytes{};
  bool rescue_mode{};
};
struct WindowsRestoreResumeExecutionV1 final {
  OnlineImageRestoreRequest request;
  OnlineImageRestoreResumeCommand command;
};
struct WindowsRestoreResumeResultViewV1 final {
  std::wstring title;
  std::wstring details;
  bool partial_loss{};
  bool checkpoint_retained{};
};
struct WindowsWholeRestoreConfirmationViewV1 final {
  std::wstring first_title;
  std::wstring first_details;
  std::wstring second_details;
  std::wstring action_label;
};

struct WindowsRestoreResumeStopViewV1 final {
  std::wstring title;
  std::wstring summary;
  std::wstring next_action;
  std::wstring safety_guidance;
  bool resumable_record_reviewed{};
  UiLanguage language{UiLanguage::japanese};
};

// The caller supplies only a freshly validated review; null means continuity
// is unproven. This presentation never authorizes a resume or a new restore.
[[nodiscard]] WindowsRestoreResumeStopViewV1
make_windows_restore_resume_stop_view_v1(
    clonecore::ErrorCode code,
    const std::optional<WindowsRestoreResumeReviewV1>& fresh_review,
    UiLanguage language);

[[nodiscard]] clonecore::Result<WindowsWholeRestoreConfirmationViewV1>
make_windows_whole_restore_confirmation_v1(
    const diskmodel::DiskInfo& target,
    const std::optional<WindowsRestoreResumeReviewV1>& resume,
    UiLanguage language);

// New operations that cannot prove persistent continuity retain the existing
// one-shot writer behind its global slot admission. Existing resume never falls back.
[[nodiscard]] bool supports_windows_persistent_restore_v1(const diskmodel::DiskInfo& target) noexcept;

[[nodiscard]] clonecore::Result<std::optional<WindowsRestoreResumeReviewV1>>
make_windows_restore_resume_review_v1(const operationcore::ResumeSlotRecord& record);

// Recheck the displayed binding against a freshly observed fixed record, then
// bind the user's newly selected target to the durable original layout. This
// does not authorize I/O; the native controller still re-verifies every field.
[[nodiscard]] clonecore::Result<WindowsRestoreResumeExecutionV1>
make_windows_restore_resume_execution_v1(
    const WindowsRestoreResumeReviewV1& reviewed,
    const operationcore::ResumeSlotRecord& fresh_record,
    const OnlineImageRestoreRequest& reselected);

[[nodiscard]] clonecore::Result<WindowsRestoreResumeResultViewV1>
make_windows_restore_resume_result_view_v1(
    const restoreresume::DirectImageRestoreResumeOutcome& outcome,
    UiLanguage language);

} // namespace ytec::windowsapp
