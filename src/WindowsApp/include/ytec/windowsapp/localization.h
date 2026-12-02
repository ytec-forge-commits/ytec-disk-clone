#pragma once

#include <cstdint>
#include <string_view>

namespace ytec::windowsapp {

enum class UiLanguage : std::uint8_t {
  japanese,
  english,
};

// Keep these identifiers independent from control IDs so the same catalog can
// be used by the Windows and WinPE product surfaces.
enum class StringId : std::uint16_t {
  product_name,
  navigation_clone_drive,
  navigation_create_image,
  navigation_restore_image,
  navigation_repair_boot,
  navigation_rescue_media,
  navigation_logs_and_diagnostics,
  heading_clone_drive,
  heading_create_image,
  heading_restore_image,
  heading_repair_boot,
  heading_rescue_media,
  heading_logs_and_diagnostics,
  action_reload,
  action_continue_to_safety_review,
  action_start_clone,
  action_choose_save_location,
  action_choose_image,
  action_start_image_creation,
  action_start_image_restore,
  action_start_boot_repair,
  action_start_rescue_media_creation,
  safety_application_does_not_write_source_destination_overwritten,
  safety_verify_stable_identity,
  safety_type_uppercase_ok,
  safety_fail_closed_on_unknown_state,
  safety_unverified_is_not_success,
  pause_unavailable,
  pause_request,
  pause_cancel_request,
  pause_resume,
  pause_cancelling,
  pause_completed,
  action_cancel_restore,
  action_cancelling_restore,
  mode_exact,
  mode_shrink,
  mode_rescue,
  partition_style_preserve,
  partition_style_mbr_to_gpt,
  verification_complete,
  verification_fast,
  media_kind_iso,
  media_kind_usb,
  media_profile_2011,
  media_profile_2023,
  media_usb_initialize,
  media_usb_refresh,
  media_fs_ntfs,
  media_fs_exfat,
  action_verifying_image,
  action_checking_adk_gate,
  action_creating_usb,
  action_creating_iso,
  action_create_another_usb,
  action_create_another_iso,
  action_checking_adk_winpe,
  action_adk_guide_recheck,
  action_check_media_environment,
  action_inspecting_usb_ownership,
  action_choose_iso_destination,
  action_review_usb_creation,
  action_review_usb_admin,
  action_review_media_creation,
  action_review_media_admin,
  action_check_selection,
  action_preparing_contents_list,
  action_creating_support_zip,
  action_save_support_zip,
  action_diagnostic_only,
  action_checking_adk_management,
  action_partition_capacity,
  action_checking_updates,
  action_check_updates,
  action_post_migration_running,
  action_post_migration,
  action_safety_guide,
  action_browse_destination,
  action_show_drive_details,
  action_hide_drive_details,
  clone_selection_guidance,
  clone_review_notice,
  brand_tagline,
  count,
};

using WindowsLanguageId = std::uint16_t;
using WindowsLanguageIdProvider = WindowsLanguageId (*)() noexcept;

// Only Japanese and English are supported. Any other Windows primary language
// deliberately falls back to Japanese rather than selecting a partial locale.
[[nodiscard]] UiLanguage language_from_windows_language_id(
    WindowsLanguageId language_id) noexcept;

// The optional provider keeps operating-system detection deterministic in
// tests. Passing nullptr uses the current user's Windows UI language.
[[nodiscard]] UiLanguage determine_default_ui_language(
    WindowsLanguageIdProvider provider = nullptr) noexcept;

// Invalid or future UiLanguage values fall back to Japanese. Invalid StringId
// values return an empty view and must not be presented as translated text.
[[nodiscard]] std::wstring_view localized_string(
    UiLanguage language,
    StringId id) noexcept;

}  // namespace ytec::windowsapp
