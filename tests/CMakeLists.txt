add_executable(
  ytec-operation-core-tests
  Unit/operation_core_tests.cpp
)

target_link_libraries(
  ytec-operation-core-tests
  PRIVATE
    ytec::operation_core
)

ytec_configure_target(ytec-operation-core-tests)
add_test(NAME ytec-operation-core-tests COMMAND ytec-operation-core-tests)

add_executable(
  ytec-resume-slot-tests
  Unit/resume_slot_tests.cpp
)

target_link_libraries(
  ytec-resume-slot-tests
  PRIVATE
    ytec::operation_core
)

ytec_configure_target(ytec-resume-slot-tests)
add_test(NAME ytec-resume-slot-tests COMMAND ytec-resume-slot-tests)

add_executable(
  ytec-windows-resume-slot-platform-tests
  Unit/windows_resume_slot_platform_tests.cpp
)

target_link_libraries(
  ytec-windows-resume-slot-platform-tests
  PRIVATE
    ytec::operation_core
)

ytec_configure_target(ytec-windows-resume-slot-platform-tests)
add_test(
  NAME ytec-windows-resume-slot-platform-tests
  COMMAND ytec-windows-resume-slot-platform-tests
)

add_executable(
  ytec-operation-power-tests
  Unit/operation_power_tests.cpp
)

target_link_libraries(
  ytec-operation-power-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-operation-power-tests)
add_test(NAME ytec-operation-power-tests COMMAND ytec-operation-power-tests)

add_executable(
  ytec-completion-power-action-tests
  Unit/completion_power_action_tests.cpp
)

target_link_libraries(
  ytec-completion-power-action-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-completion-power-action-tests)
add_test(
  NAME ytec-completion-power-action-tests
  COMMAND ytec-completion-power-action-tests
)

add_executable(
  ytec-windows-completion-power-ui-tests
  Unit/windows_completion_power_ui_tests.cpp
)

target_link_libraries(
  ytec-windows-completion-power-ui-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-completion-power-ui-tests)
add_test(
  NAME ytec-windows-completion-power-ui-tests
  COMMAND ytec-windows-completion-power-ui-tests
)

add_executable(
  ytec-post-migration-check-tests
  Unit/post_migration_check_tests.cpp
  ${PROJECT_SOURCE_DIR}/src/WindowsApp/src/post_migration_check.cpp
)

target_include_directories(
  ytec-post-migration-check-tests
  PRIVATE
    ${PROJECT_SOURCE_DIR}/src/WindowsApp/include
)

target_link_libraries(
  ytec-post-migration-check-tests
  PRIVATE
    ole32
    oleaut32
    wbemuuid
    ytec::boot_repair
    ytec::disk_model
)

target_compile_definitions(
  ytec-post-migration-check-tests
  PRIVATE
    YTEC_WINDOWS_APP_MAIN_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
)

ytec_configure_target(ytec-post-migration-check-tests)

add_test(
  NAME ytec-post-migration-check-tests
  COMMAND ytec-post-migration-check-tests
)

add_executable(
  ytec-winpe-completion-power-ui-tests
  Unit/winpe_completion_power_ui_tests.cpp
)

target_link_libraries(
  ytec-winpe-completion-power-ui-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-completion-power-ui-tests)
add_test(
  NAME ytec-winpe-completion-power-ui-tests
  COMMAND ytec-winpe-completion-power-ui-tests
)

add_executable(
  ytec-winpe-resume-slot-admission-tests
  Unit/winpe_resume_slot_admission_tests.cpp
)

target_link_libraries(
  ytec-winpe-resume-slot-admission-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-resume-slot-admission-tests)
add_test(
  NAME ytec-winpe-resume-slot-admission-tests
  COMMAND ytec-winpe-resume-slot-admission-tests
)

add_executable(
  ytec-windows-resume-slot-product-tests
  Unit/windows_resume_slot_product_tests.cpp
)

target_link_libraries(
  ytec-windows-resume-slot-product-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-resume-slot-product-tests)
add_test(
  NAME ytec-windows-resume-slot-product-tests
  COMMAND ytec-windows-resume-slot-product-tests
)

add_executable(
  ytec-manual-pause-tests
  Unit/manual_pause_tests.cpp
)

target_link_libraries(
  ytec-manual-pause-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-manual-pause-tests)
add_test(NAME ytec-manual-pause-tests COMMAND ytec-manual-pause-tests)

add_executable(
  ytec-tsumugi-crypto-tests
  Unit/tsumugi_crypto_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-crypto-tests
  PRIVATE
    ytec::image_format
    ytec::argon2
)

ytec_configure_target(ytec-tsumugi-crypto-tests)
add_test(NAME ytec-tsumugi-crypto-tests COMMAND ytec-tsumugi-crypto-tests)

add_executable(
  ytec-tsumugi-format-tests
  Unit/tsumugi_format_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-format-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-format-tests)
add_test(NAME ytec-tsumugi-format-tests COMMAND ytec-tsumugi-format-tests)

add_executable(
  ytec-tsumugi-stream-tests
  Unit/tsumugi_stream_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-stream-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-stream-tests)
add_test(NAME ytec-tsumugi-stream-tests COMMAND ytec-tsumugi-stream-tests)

add_executable(
  ytec-tsumugi-v1-golden-corpus-tests
  Unit/tsumugi_v1_golden_corpus_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-v1-golden-corpus-tests
  PRIVATE
    ytec::image_format
)

target_compile_definitions(
  ytec-tsumugi-v1-golden-corpus-tests
  PRIVATE
    YTEC_IMAGE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ImageGolden"
)

ytec_configure_target(ytec-tsumugi-v1-golden-corpus-tests)
add_test(
  NAME ytec-tsumugi-v1-golden-corpus-tests
  COMMAND ytec-tsumugi-v1-golden-corpus-tests
)
set_tests_properties(
  ytec-tsumugi-v1-golden-corpus-tests
  PROPERTIES TIMEOUT 120
)

add_executable(
  ytec-tsumugi-manifest-tests
  Unit/tsumugi_manifest_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-manifest-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-manifest-tests)
add_test(NAME ytec-tsumugi-manifest-tests COMMAND ytec-tsumugi-manifest-tests)

add_executable(
  ytec-tsumugi-image-service-tests
  Unit/tsumugi_image_service_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-image-service-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-image-service-tests)
add_test(
  NAME ytec-tsumugi-image-service-tests
  COMMAND ytec-tsumugi-image-service-tests
)

add_executable(
  ytec-tsumugi-restore-transaction-tests
  Unit/tsumugi_restore_transaction_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-restore-transaction-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-restore-transaction-tests)
add_test(
  NAME ytec-tsumugi-restore-transaction-tests
  COMMAND ytec-tsumugi-restore-transaction-tests
)

add_executable(
  ytec-tsumugi-restore-layout-tests
  Unit/tsumugi_restore_layout_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-restore-layout-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-restore-layout-tests)
add_test(
  NAME ytec-tsumugi-restore-layout-tests
  COMMAND ytec-tsumugi-restore-layout-tests
)

add_executable(
  ytec-tsumugi-shrink-construction-layout-tests
  Unit/tsumugi_shrink_construction_layout_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-shrink-construction-layout-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-shrink-construction-layout-tests)
add_test(
  NAME ytec-tsumugi-shrink-construction-layout-tests
  COMMAND ytec-tsumugi-shrink-construction-layout-tests
)

add_executable(
  ytec-tsumugi-restore-layout-io-tests
  Unit/tsumugi_restore_layout_io_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-restore-layout-io-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-restore-layout-io-tests)
add_test(
  NAME ytec-tsumugi-restore-layout-io-tests
  COMMAND ytec-tsumugi-restore-layout-io-tests
)

add_executable(
  ytec-tsumugi-physical-restore-tests
  Unit/tsumugi_physical_restore_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-physical-restore-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-physical-restore-tests)
add_test(
  NAME ytec-tsumugi-physical-restore-tests
  COMMAND ytec-tsumugi-physical-restore-tests
)

add_executable(
  ytec-rescue-copy-tests
  Unit/rescue_copy_tests.cpp
)

target_link_libraries(
  ytec-rescue-copy-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-rescue-copy-tests)
add_test(NAME ytec-rescue-copy-tests COMMAND ytec-rescue-copy-tests)

add_executable(
  ytec-unit-tests
  Unit/unit_tests.cpp
)

target_link_libraries(
  ytec-unit-tests
  PRIVATE
    ytec::clone_core
    ytec::disk_model
)

ytec_configure_target(ytec-unit-tests)
add_test(NAME ytec-unit-tests COMMAND ytec-unit-tests)

add_executable(
  ytec-log-privacy-tests
  Unit/log_privacy_tests.cpp
)

target_link_libraries(
  ytec-log-privacy-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-log-privacy-tests)
add_test(NAME ytec-log-privacy-tests COMMAND ytec-log-privacy-tests)

add_executable(
  ytec-shrink-layout-tests
  Unit/shrink_layout_tests.cpp
)

target_link_libraries(
  ytec-shrink-layout-tests
  PRIVATE
    ytec::migration_core
)

ytec_configure_target(ytec-shrink-layout-tests)
add_test(NAME ytec-shrink-layout-tests COMMAND ytec-shrink-layout-tests)

add_executable(
  ytec-direct-clone-plan-tests
  Unit/direct_clone_plan_tests.cpp
)

target_link_libraries(
  ytec-direct-clone-plan-tests
  PRIVATE
    ytec::migration_core
)

ytec_configure_target(ytec-direct-clone-plan-tests)
add_test(
  NAME ytec-direct-clone-plan-tests
  COMMAND ytec-direct-clone-plan-tests
)

add_executable(
  ytec-direct-shrink-target-contract-tests
  Unit/direct_shrink_target_contract_tests.cpp
)

target_link_libraries(
  ytec-direct-shrink-target-contract-tests
  PRIVATE
    ytec::direct_shrink_target
)

ytec_configure_target(ytec-direct-shrink-target-contract-tests)
add_test(
  NAME ytec-direct-shrink-target-contract-tests
  COMMAND ytec-direct-shrink-target-contract-tests
)

add_executable(
  ytec-winpe-offline-ntfs-direct-shrink-product-tests
  Unit/winpe_offline_ntfs_direct_shrink_product_tests.cpp
)

target_link_libraries(
  ytec-winpe-offline-ntfs-direct-shrink-product-tests
  PRIVATE
    ytec::winpe_app_logic
)

target_compile_definitions(
  ytec-winpe-offline-ntfs-direct-shrink-product-tests
  PRIVATE
    YTEC_WINPE_GUI_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WinPEApp/src/gui_main.cpp"
    YTEC_WINPE_DIRECT_SHRINK_PRODUCT_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WinPEApp/src/offline_ntfs_direct_shrink_product.cpp"
)

ytec_configure_target(ytec-winpe-offline-ntfs-direct-shrink-product-tests)
add_test(
  NAME ytec-winpe-offline-ntfs-direct-shrink-product-tests
  COMMAND ytec-winpe-offline-ntfs-direct-shrink-product-tests
)

add_executable(
  ytec-file-system-recreate-tests
  Unit/file_system_recreate_tests.cpp
)

target_link_libraries(
  ytec-file-system-recreate-tests
  PRIVATE
    ytec::migration_core
)

ytec_configure_target(ytec-file-system-recreate-tests)
add_test(
  NAME ytec-file-system-recreate-tests
  COMMAND ytec-file-system-recreate-tests
)

add_executable(
  ytec-windows-file-system-recreate-tests
  Unit/windows_file_system_recreate_tests.cpp
)

target_link_libraries(
  ytec-windows-file-system-recreate-tests
  PRIVATE
    ytec::migration_engine
    ytec::migration_core
    ytec::image_format
)

ytec_configure_target(ytec-windows-file-system-recreate-tests)
add_test(
  NAME ytec-windows-file-system-recreate-tests
  COMMAND ytec-windows-file-system-recreate-tests
)

add_executable(
  ytec-windows-clone-partition-capacity-review-tests
  Unit/windows_clone_partition_capacity_review_tests.cpp
)

target_link_libraries(
  ytec-windows-clone-partition-capacity-review-tests
  PRIVATE
    ytec::windows_app
)

target_compile_definitions(
  ytec-windows-clone-partition-capacity-review-tests
  PRIVATE
    YTEC_WINDOWS_APP_MAIN_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
)

ytec_configure_target(ytec-windows-clone-partition-capacity-review-tests)
add_test(
  NAME ytec-windows-clone-partition-capacity-review-tests
  COMMAND ytec-windows-clone-partition-capacity-review-tests
)

add_executable(
  ytec-windows-app-progress-tests
  Unit/windows_app_progress_tests.cpp
)

target_link_libraries(
  ytec-windows-app-progress-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-app-progress-tests)
add_test(
  NAME ytec-windows-app-progress-tests
  COMMAND ytec-windows-app-progress-tests
)

add_executable(
  ytec-windows-online-direct-clone-tests
  Unit/windows_online_direct_clone_tests.cpp
)

target_link_libraries(
  ytec-windows-online-direct-clone-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-direct-clone-tests)
add_test(
  NAME ytec-windows-online-direct-clone-tests
  COMMAND ytec-windows-online-direct-clone-tests
)

add_executable(ytec-windows-online-gpt-capture-values-tests
  Unit/windows_online_gpt_capture_values_tests.cpp)
target_link_libraries(ytec-windows-online-gpt-capture-values-tests PRIVATE
  ytec::windows_app)
ytec_configure_target(ytec-windows-online-gpt-capture-values-tests)
add_test(NAME ytec-windows-online-gpt-capture-values-tests
  COMMAND ytec-windows-online-gpt-capture-values-tests)

add_executable(
  ytec-windows-online-direct-shrink-clone-tests
  Unit/windows_online_direct_shrink_clone_tests.cpp
)

target_link_libraries(
  ytec-windows-online-direct-shrink-clone-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-direct-shrink-clone-tests)
add_test(
  NAME ytec-windows-online-direct-shrink-clone-tests
  COMMAND ytec-windows-online-direct-shrink-clone-tests
)

add_executable(
  ytec-windows-direct-shrink-clone-platform-tests
  Unit/windows_direct_shrink_clone_platform_tests.cpp
)

target_link_libraries(
  ytec-windows-direct-shrink-clone-platform-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-direct-shrink-clone-platform-tests)
add_test(
  NAME ytec-windows-direct-shrink-clone-platform-tests
  COMMAND ytec-windows-direct-shrink-clone-platform-tests
)

add_executable(
  ytec-windows-app-layout-tests
  Unit/windows_app_layout_tests.cpp
  ${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc
)

target_link_libraries(
  ytec-windows-app-layout-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-app-layout-tests)
add_test(
  NAME ytec-windows-app-layout-tests
  COMMAND ytec-windows-app-layout-tests
)

add_executable(
  ytec-windows-app-localization-tests
  Unit/windows_app_localization_tests.cpp
)

target_link_libraries(
  ytec-windows-app-localization-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-app-localization-tests)
add_test(
  NAME ytec-windows-app-localization-tests
  COMMAND ytec-windows-app-localization-tests
)

add_executable(
  ytec-ui-support-font-tests
  Unit/ui_support_font_tests.cpp
  ${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc
  ${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc
)

target_include_directories(ytec-ui-support-font-tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")

target_link_libraries(
  ytec-ui-support-font-tests
  PRIVATE
    ytec::ui_support
    ytec::windows_app
)

ytec_configure_target(ytec-ui-support-font-tests)
add_test(
  NAME ytec-ui-support-font-tests
  COMMAND ytec-ui-support-font-tests
)

add_executable(
  ytec-ui-support-error-presentation-tests
  Unit/ui_support_error_presentation_tests.cpp
)

target_link_libraries(
  ytec-ui-support-error-presentation-tests
  PRIVATE
    ytec::ui_support
)

ytec_configure_target(ytec-ui-support-error-presentation-tests)
add_test(
  NAME ytec-ui-support-error-presentation-tests
  COMMAND ytec-ui-support-error-presentation-tests
)

add_executable(
  ytec-windows-online-image-create-tests
  Unit/windows_online_image_create_tests.cpp
)

target_link_libraries(
  ytec-windows-online-image-create-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-image-create-tests)
add_test(
  NAME ytec-windows-online-image-create-tests
  COMMAND ytec-windows-online-image-create-tests
)

add_executable(
  ytec-windows-online-image-restore-tests
  Unit/windows_online_image_restore_tests.cpp
)

target_link_libraries(
  ytec-windows-online-image-restore-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-image-restore-tests)
add_test(
  NAME ytec-windows-online-image-restore-tests
  COMMAND ytec-windows-online-image-restore-tests
)

add_executable(
  ytec-windows-online-image-restore-operation-tests
  Unit/windows_online_image_restore_operation_tests.cpp
)

target_link_libraries(
  ytec-windows-online-image-restore-operation-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-image-restore-operation-tests)
add_test(
  NAME ytec-windows-online-image-restore-operation-tests
  COMMAND ytec-windows-online-image-restore-operation-tests
)

add_executable(
  ytec-windows-system-state-tests
  Unit/windows_system_state_tests.cpp
)

add_executable(ytec-windows-online-restore-resume-storage-tests
  Unit/windows_online_restore_resume_storage_tests.cpp)
target_link_libraries(ytec-windows-online-restore-resume-storage-tests PRIVATE ytec::windows_app)
ytec_configure_target(ytec-windows-online-restore-resume-storage-tests)
add_test(NAME ytec-windows-online-restore-resume-storage-tests
  COMMAND ytec-windows-online-restore-resume-storage-tests)

# Explicit VM invocation only: read-only native host proof; never a host CTest.
add_executable(ytec-windows-restore-resume-storage-acceptance
  Integration/windows_restore_resume_storage_acceptance.cpp)
target_link_libraries(ytec-windows-restore-resume-storage-acceptance PRIVATE ytec::windows_app)
ytec_configure_target(ytec-windows-restore-resume-storage-acceptance)

# Explicit destructive synthetic-VM acceptance only; NEVER a host CTest.
add_executable(ytec-windows-restore-resume-product-tests Unit/windows_restore_resume_product_tests.cpp)
target_link_libraries(ytec-windows-restore-resume-product-tests PRIVATE ytec::windows_app)
ytec_configure_target(ytec-windows-restore-resume-product-tests)
add_test(NAME ytec-windows-restore-resume-product-tests COMMAND ytec-windows-restore-resume-product-tests)

# Explicit destructive synthetic-VM acceptance only; NEVER a host CTest.
add_executable(ytec-windows-restore-resume-transfer-acceptance
  Integration/windows_restore_resume_transfer_acceptance.cpp)
target_link_libraries(ytec-windows-restore-resume-transfer-acceptance PRIVATE ytec::windows_app)
ytec_configure_target(ytec-windows-restore-resume-transfer-acceptance)

# Regular synthetic image fixture / read-only disk verification on the dedicated VM.
# NEVER a host CTest and no physical writer in this executable.
add_executable(ytec-windows-restore-product-fixture Integration/windows_restore_product_fixture.cpp)
target_link_libraries(ytec-windows-restore-product-fixture PRIVATE ytec::windows_app)
ytec_configure_target(ytec-windows-restore-product-fixture)

target_link_libraries(
  ytec-windows-system-state-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-system-state-tests)
add_test(
  NAME ytec-windows-system-state-tests
  COMMAND ytec-windows-system-state-tests
)

add_executable(
  ytec-manual-update-tests
  Unit/manual_update_tests.cpp
)

target_link_libraries(
  ytec-manual-update-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-manual-update-tests)
add_test(NAME ytec-manual-update-tests COMMAND ytec-manual-update-tests)

add_executable(
  ytec-media-preflight-tests
  Unit/media_preflight_tests.cpp
)

target_link_libraries(
  ytec-media-preflight-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-media-preflight-tests)
add_test(
  NAME ytec-media-preflight-tests
  COMMAND ytec-media-preflight-tests
)

add_executable(
  ytec-adk-acquisition-tests
  Unit/adk_acquisition_tests.cpp
)

target_link_libraries(
  ytec-adk-acquisition-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-adk-acquisition-tests)
add_test(
  NAME ytec-adk-acquisition-tests
  COMMAND ytec-adk-acquisition-tests
)

add_executable(
  ytec-adk-consent-review-tests
  Unit/adk_consent_review_tests.cpp
)

target_link_libraries(
  ytec-adk-consent-review-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-adk-consent-review-tests)
add_test(
  NAME ytec-adk-consent-review-tests
  COMMAND ytec-adk-consent-review-tests
)

add_executable(
  ytec-adk-management-tests
  Unit/adk_management_tests.cpp
)

target_link_libraries(
  ytec-adk-management-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-adk-management-tests)
add_test(
  NAME ytec-adk-management-tests
  COMMAND ytec-adk-management-tests
)

add_executable(
  ytec-windows-adk-eula-extractor-tests
  Unit/windows_adk_eula_extractor_tests.cpp
)

target_link_libraries(
  ytec-windows-adk-eula-extractor-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-adk-eula-extractor-tests)
add_test(
  NAME ytec-windows-adk-eula-extractor-tests
  COMMAND ytec-windows-adk-eula-extractor-tests
)

add_executable(
  ytec-windows-data-rescue-clone-tests
  Unit/windows_data_rescue_clone_tests.cpp
)

target_link_libraries(
  ytec-windows-data-rescue-clone-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-data-rescue-clone-tests)
add_test(
  NAME ytec-windows-data-rescue-clone-tests
  COMMAND ytec-windows-data-rescue-clone-tests
)

add_executable(
  ytec-adk-patch-archive-tests
  Unit/adk_patch_archive_tests.cpp
)

target_link_libraries(
  ytec-adk-patch-archive-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-adk-patch-archive-tests)
add_test(
  NAME ytec-adk-patch-archive-tests
  COMMAND ytec-adk-patch-archive-tests
)

add_executable(
  ytec-windows-adk-acquisition-platform-tests
  Unit/windows_adk_acquisition_platform_tests.cpp
)

target_link_libraries(
  ytec-windows-adk-acquisition-platform-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-adk-acquisition-platform-tests)
add_test(
  NAME ytec-windows-adk-acquisition-platform-tests
  COMMAND ytec-windows-adk-acquisition-platform-tests
)

add_executable(
  ytec-media-wizard-tests
  Unit/media_wizard_tests.cpp
)

target_link_libraries(
  ytec-media-wizard-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-media-wizard-tests)
add_test(
  NAME ytec-media-wizard-tests
  COMMAND ytec-media-wizard-tests
)

add_executable(
  ytec-rescue-media-storage-tests
  Unit/rescue_media_storage_tests.cpp
)

target_link_libraries(
  ytec-rescue-media-storage-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-rescue-media-storage-tests)
add_test(
  NAME ytec-rescue-media-storage-tests
  COMMAND ytec-rescue-media-storage-tests
)

add_executable(
  ytec-rescue-media-inspection-tests
  Unit/rescue_media_inspection_tests.cpp
)

target_link_libraries(
  ytec-rescue-media-inspection-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-rescue-media-inspection-tests)
add_test(
  NAME ytec-rescue-media-inspection-tests
  COMMAND ytec-rescue-media-inspection-tests
)

add_executable(
  ytec-rescue-media-ui-tests
  Unit/rescue_media_ui_tests.cpp
)

target_link_libraries(
  ytec-rescue-media-ui-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-rescue-media-ui-tests)
add_test(
  NAME ytec-rescue-media-ui-tests
  COMMAND ytec-rescue-media-ui-tests
)

add_executable(
  ytec-usb-volume-mapping-tests
  Unit/usb_volume_mapping_tests.cpp
)

target_link_libraries(
  ytec-usb-volume-mapping-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-usb-volume-mapping-tests)
add_test(
  NAME ytec-usb-volume-mapping-tests
  COMMAND ytec-usb-volume-mapping-tests
)

add_executable(
  ytec-tsumugi-restore-preflight-tests
  Unit/tsumugi_restore_preflight_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-restore-preflight-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-tsumugi-restore-preflight-tests)
add_test(
  NAME ytec-tsumugi-restore-preflight-tests
  COMMAND ytec-tsumugi-restore-preflight-tests
)

add_executable(
  ytec-mock-tests
  Integration/mock_inventory_tests.cpp
)

target_link_libraries(
  ytec-mock-tests
  PRIVATE
    ytec::cli_tools
)

ytec_configure_target(ytec-mock-tests)
add_test(NAME ytec-mock-tests COMMAND ytec-mock-tests)

add_test(NAME ytec-winpe-app-help COMMAND ytec-winpe-app --help)
set_tests_properties(
  ytec-winpe-app-help
  PROPERTIES
    PASS_REGULAR_EXPRESSION "ytec-winpe-app"
)

add_executable(
  ytec-winpe-app-tests
  Unit/winpe_direct_app_tests.cpp
)

target_link_libraries(
  ytec-winpe-app-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-app-tests)
add_test(NAME ytec-winpe-app-tests COMMAND ytec-winpe-app-tests)

add_executable(
  ytec-winpe-mbr2gpt-direct-app-tests
  Unit/winpe_mbr2gpt_direct_app_tests.cpp
)

target_link_libraries(
  ytec-winpe-mbr2gpt-direct-app-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-mbr2gpt-direct-app-tests)
add_test(
  NAME ytec-winpe-mbr2gpt-direct-app-tests
  COMMAND ytec-winpe-mbr2gpt-direct-app-tests
)

add_executable(
  ytec-winpe-rescue-clone-tests
  Unit/winpe_rescue_clone_tests.cpp
)

target_link_libraries(
  ytec-winpe-rescue-clone-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-rescue-clone-tests)
add_test(
  NAME ytec-winpe-rescue-clone-tests
  COMMAND ytec-winpe-rescue-clone-tests
)

add_executable(
  ytec-winpe-direct-image-create-tests
  Unit/winpe_direct_image_create_tests.cpp
)

target_link_libraries(
  ytec-winpe-direct-image-create-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-direct-image-create-tests)
add_test(
  NAME ytec-winpe-direct-image-create-tests
  COMMAND ytec-winpe-direct-image-create-tests
)

add_executable(
  ytec-winpe-direct-image-restore-tests
  Unit/winpe_direct_image_restore_tests.cpp
)

target_link_libraries(
  ytec-winpe-direct-image-restore-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-direct-image-restore-tests)
add_test(
  NAME ytec-winpe-direct-image-restore-tests
  COMMAND ytec-winpe-direct-image-restore-tests
)

add_executable(
  ytec-winpe-direct-shrink-image-restore-tests
  Unit/winpe_direct_shrink_image_restore_tests.cpp
)

target_link_libraries(
  ytec-winpe-direct-shrink-image-restore-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-direct-shrink-image-restore-tests)
add_test(
  NAME ytec-winpe-direct-shrink-image-restore-tests
  COMMAND ytec-winpe-direct-shrink-image-restore-tests
)

add_executable(
  ytec-winpe-direct-image-restore-resume-tests
  Unit/winpe_direct_image_restore_resume_tests.cpp
)

target_link_libraries(
  ytec-winpe-direct-image-restore-resume-tests
  PRIVATE
    ytec::winpe_app_logic
    ytec::windows_app
)

ytec_configure_target(ytec-winpe-direct-image-restore-resume-tests)
add_test(
  NAME ytec-winpe-direct-image-restore-resume-tests
  COMMAND ytec-winpe-direct-image-restore-resume-tests
)

add_executable(
  ytec-tsumugi-physical-restore-resume-tests
  Unit/tsumugi_physical_restore_resume_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-physical-restore-resume-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-tsumugi-physical-restore-resume-tests)
add_test(
  NAME ytec-tsumugi-physical-restore-resume-tests
  COMMAND ytec-tsumugi-physical-restore-resume-tests
)

add_executable(
  ytec-winpe-active-rescue-media-tests
  Unit/winpe_active_rescue_media_tests.cpp
)

target_link_libraries(
  ytec-winpe-active-rescue-media-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-active-rescue-media-tests)
add_test(
  NAME ytec-winpe-active-rescue-media-tests
  COMMAND ytec-winpe-active-rescue-media-tests
)

add_executable(
  ytec-winpe-image-create-ui-tests
  Unit/winpe_image_create_ui_tests.cpp
)

target_link_libraries(
  ytec-winpe-image-create-ui-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-image-create-ui-tests)
add_test(
  NAME ytec-winpe-image-create-ui-tests
  COMMAND ytec-winpe-image-create-ui-tests
)

add_executable(
  ytec-winpe-tsumugi-password-ui-tests
  Unit/winpe_tsumugi_password_ui_tests.cpp
)

target_link_libraries(
  ytec-winpe-tsumugi-password-ui-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-tsumugi-password-ui-tests)
add_test(
  NAME ytec-winpe-tsumugi-password-ui-tests
  COMMAND ytec-winpe-tsumugi-password-ui-tests
)

add_executable(
  ytec-winpe-image-restore-ui-tests
  Unit/winpe_image_restore_ui_tests.cpp
)

target_link_libraries(
  ytec-winpe-image-restore-ui-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-image-restore-ui-tests)
add_test(
  NAME ytec-winpe-image-restore-ui-tests
  COMMAND ytec-winpe-image-restore-ui-tests
)

add_executable(
  ytec-winpe-automatic-boot-repair-ui-tests
  Unit/winpe_automatic_boot_repair_ui_tests.cpp
)

target_link_libraries(
  ytec-winpe-automatic-boot-repair-ui-tests
  PRIVATE
    ytec::winpe_app_logic
)

target_compile_definitions(
  ytec-winpe-automatic-boot-repair-ui-tests
  PRIVATE
    YTEC_WINPE_GUI_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WinPEApp/src/gui_main.cpp"
)

ytec_configure_target(ytec-winpe-automatic-boot-repair-ui-tests)
add_test(
  NAME ytec-winpe-automatic-boot-repair-ui-tests
  COMMAND ytec-winpe-automatic-boot-repair-ui-tests
)

add_executable(
  ytec-winpe-dashboard-tests
  Unit/winpe_dashboard_tests.cpp
)

target_link_libraries(
  ytec-winpe-dashboard-tests
  PRIVATE
    ytec::winpe_app_logic
)

ytec_configure_target(ytec-winpe-dashboard-tests)
add_test(NAME ytec-winpe-dashboard-tests COMMAND ytec-winpe-dashboard-tests)

add_executable(
  ytec-phase1-synthetic-tests
  Integration/synthetic_gpt_clone_tests.cpp
)

target_link_libraries(
  ytec-phase1-synthetic-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-phase1-synthetic-tests)
add_test(NAME ytec-phase1-synthetic-tests COMMAND ytec-phase1-synthetic-tests)

add_executable(
  ytec-boot-repair-tests
  Unit/boot_repair_tests.cpp
)

target_link_libraries(
  ytec-boot-repair-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-boot-repair-tests)
target_compile_definitions(ytec-boot-repair-tests PRIVATE
  YTEC_BCD_DEVICE_CORPUS="${PROJECT_SOURCE_DIR}/tests/TestData/BCDDevices")
add_test(NAME ytec-boot-repair-tests COMMAND ytec-boot-repair-tests)
add_executable(ytec-winre-metadata-transaction-tests Unit/winre_metadata_transaction_tests.cpp)
target_link_libraries(ytec-winre-metadata-transaction-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-winre-metadata-transaction-tests)
add_test(NAME ytec-winre-metadata-transaction-tests COMMAND ytec-winre-metadata-transaction-tests)
add_executable(ytec-winre-metadata-record-tests Unit/winre_metadata_record_tests.cpp)
target_link_libraries(ytec-winre-metadata-record-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-winre-metadata-record-tests)
add_test(NAME ytec-winre-metadata-record-tests COMMAND ytec-winre-metadata-record-tests)
add_executable(ytec-bcd-device-reference-tests Unit/bcd_device_reference_tests.cpp)
target_link_libraries(ytec-bcd-device-reference-tests PRIVATE ytec::boot_repair)
target_compile_definitions(ytec-bcd-device-reference-tests PRIVATE
  YTEC_BCD_DEVICE_CORPUS="${PROJECT_SOURCE_DIR}/tests/TestData/BCDDevices")
ytec_configure_target(ytec-bcd-device-reference-tests)
add_test(NAME ytec-bcd-device-reference-tests COMMAND ytec-bcd-device-reference-tests)
add_executable(ytec-winre-metadata-windows-vm-tests Integration/windows_winre_metadata_session_vm_tests.cpp)
target_link_libraries(ytec-winre-metadata-windows-vm-tests PRIVATE ytec::boot_repair ytec::image_format)
ytec_configure_target(ytec-winre-metadata-windows-vm-tests)
# Explicit isolated synthetic-VM execution only; never part of host CTest.
add_executable(ytec-winre-bcd-stage-windows-vm-tests Integration/windows_winre_bcd_stage_vm_tests.cpp)
target_link_libraries(ytec-winre-bcd-stage-windows-vm-tests PRIVATE ytec::boot_repair ytec::image_format)
ytec_configure_target(ytec-winre-bcd-stage-windows-vm-tests)
# Explicit isolated synthetic-VM execution only; never part of host CTest.
add_executable(ytec-servicing-process-runner-tests Integration/windows_servicing_process_runner_tests.cpp)
target_link_libraries(ytec-servicing-process-runner-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-servicing-process-runner-tests)
add_test(NAME ytec-servicing-process-runner-tests COMMAND ytec-servicing-process-runner-tests)
set_tests_properties(ytec-servicing-process-runner-tests PROPERTIES TIMEOUT 30)

add_executable(
  ytec-automatic-boot-repair-plan-tests
  Unit/automatic_boot_repair_plan_tests.cpp
)

target_link_libraries(
  ytec-automatic-boot-repair-plan-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-automatic-boot-repair-plan-tests)
add_test(
  NAME ytec-automatic-boot-repair-plan-tests
  COMMAND ytec-automatic-boot-repair-plan-tests
)

add_executable(
  ytec-automatic-boot-repair-windows-tests
  Unit/automatic_boot_repair_windows_tests.cpp
)

target_link_libraries(
  ytec-automatic-boot-repair-windows-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-automatic-boot-repair-windows-tests)
add_test(
  NAME ytec-automatic-boot-repair-windows-tests
  COMMAND ytec-automatic-boot-repair-windows-tests
)

add_executable(
  ytec-system-partition-creation-tests
  Unit/system_partition_creation_tests.cpp
)

target_link_libraries(
  ytec-system-partition-creation-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-system-partition-creation-tests)
add_test(
  NAME ytec-system-partition-creation-tests
  COMMAND ytec-system-partition-creation-tests
)

add_executable(
  ytec-clone-boot-finalization-tests
  Unit/clone_boot_finalization_tests.cpp
)

target_link_libraries(
  ytec-clone-boot-finalization-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-clone-boot-finalization-tests)
add_test(
  NAME ytec-clone-boot-finalization-tests
  COMMAND ytec-clone-boot-finalization-tests
)

add_executable(ytec-clone-source-winre-tests Unit/clone_source_winre_tests.cpp)
target_link_libraries(ytec-clone-source-winre-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-clone-source-winre-tests)
add_test(NAME ytec-clone-source-winre-tests COMMAND ytec-clone-source-winre-tests)

add_executable(ytec-clone-source-ntfs-bcd-snapshot-tests Unit/clone_source_ntfs_bcd_snapshot_tests.cpp)
target_link_libraries(ytec-clone-source-ntfs-bcd-snapshot-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-clone-source-ntfs-bcd-snapshot-tests)
add_test(NAME ytec-clone-source-ntfs-bcd-snapshot-tests COMMAND ytec-clone-source-ntfs-bcd-snapshot-tests)

add_executable(ytec-bcd-store-set-tests Unit/bcd_store_set_tests.cpp)
target_link_libraries(ytec-bcd-store-set-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-bcd-store-set-tests)
add_test(NAME ytec-bcd-store-set-tests COMMAND ytec-bcd-store-set-tests)

add_executable(ytec-windows-esp-bcd-store-members-tests Unit/windows_esp_bcd_store_members_tests.cpp)
target_link_libraries(ytec-windows-esp-bcd-store-members-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-esp-bcd-store-members-tests)
add_test(NAME ytec-windows-esp-bcd-store-members-tests COMMAND ytec-windows-esp-bcd-store-members-tests)

# Exact synthetic GPT disk only; never register with host CTest.
add_executable(ytec-windows-esp-bcd-xml-session-vm-tests EXCLUDE_FROM_ALL
  Integration/windows_esp_bcd_xml_session_vm_tests.cpp)
target_link_libraries(ytec-windows-esp-bcd-xml-session-vm-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-esp-bcd-xml-session-vm-tests)

# Two owned synthetic GPT disks only. Never register with host CTest.
add_executable(ytec-windows-esp-bcd-work-copy-vm-tests EXCLUDE_FROM_ALL
  Integration/windows_esp_bcd_work_copy_vm_tests.cpp)
target_link_libraries(ytec-windows-esp-bcd-work-copy-vm-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-esp-bcd-work-copy-vm-tests)

add_executable(ytec-windows-esp-bcd-store-members-vm-tests Integration/windows_esp_bcd_store_members_vm_tests.cpp)
target_link_libraries(ytec-windows-esp-bcd-store-members-vm-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-esp-bcd-store-members-vm-tests)

add_executable(ytec-windows-esp-bcd-xml-record-vm-tests Integration/windows_esp_bcd_xml_record_vm_tests.cpp)
target_link_libraries(ytec-windows-esp-bcd-xml-record-vm-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-esp-bcd-xml-record-vm-tests)

add_executable(ytec-esp-bcd-xml-record-tests Unit/esp_bcd_xml_record_tests.cpp)
target_link_libraries(ytec-esp-bcd-xml-record-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-esp-bcd-xml-record-tests)
add_test(NAME ytec-esp-bcd-xml-record-tests COMMAND ytec-esp-bcd-xml-record-tests)

add_executable(ytec-esp-bcd-xml-transaction-tests Unit/esp_bcd_xml_transaction_tests.cpp)
target_link_libraries(ytec-esp-bcd-xml-transaction-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-esp-bcd-xml-transaction-tests)
add_test(NAME ytec-esp-bcd-xml-transaction-tests COMMAND ytec-esp-bcd-xml-transaction-tests)

option(YTEC_BUILD_ESP_BCD_XML_LIBFUZZER
  "Build the opt-in in-memory ESP BCD/LOG and XML record fuzzer" OFF)
if(YTEC_BUILD_ESP_BCD_XML_LIBFUZZER)
  if(NOT MSVC OR MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "ESP BCD/LOG XML libFuzzer requires MSVC 19.50 or newer")
  endif()
  add_library(ytec-esp-bcd-xml-fuzz-codec STATIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/esp_bcd_xml_preparation.cpp
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/esp_bcd_xml_record.cpp
    ${PROJECT_SOURCE_DIR}/src/CloneCore/src/crc32.cpp)
  target_include_directories(ytec-esp-bcd-xml-fuzz-codec PUBLIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/include
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include
    ${PROJECT_SOURCE_DIR}/src/DiskModel/include)
  ytec_configure_target(ytec-esp-bcd-xml-fuzz-codec)
  target_compile_definitions(ytec-esp-bcd-xml-fuzz-codec PRIVATE
    _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-esp-bcd-xml-fuzz-codec PRIVATE
    /fsanitize=fuzzer /fsanitize=address /Zi)
  add_executable(ytec-esp-bcd-xml-libfuzzer
    EspBcdXmlFuzz/esp_bcd_xml_libfuzzer.cpp)
  target_link_libraries(ytec-esp-bcd-xml-libfuzzer PRIVATE ytec-esp-bcd-xml-fuzz-codec)
  ytec_configure_target(ytec-esp-bcd-xml-libfuzzer)
  target_compile_definitions(ytec-esp-bcd-xml-libfuzzer PRIVATE
    _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-esp-bcd-xml-libfuzzer PRIVATE
    /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-esp-bcd-xml-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()

add_executable(ytec-windows-winre-cloned-preparation-tests Unit/windows_winre_cloned_preparation_tests.cpp)
target_link_libraries(ytec-windows-winre-cloned-preparation-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-winre-cloned-preparation-tests)
add_test(NAME ytec-windows-winre-cloned-preparation-tests COMMAND ytec-windows-winre-cloned-preparation-tests)

add_executable(
  ytec-mbr2gpt-tests
  Unit/mbr2gpt_tests.cpp
)

target_link_libraries(
  ytec-mbr2gpt-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-mbr2gpt-tests)
add_test(NAME ytec-mbr2gpt-tests COMMAND ytec-mbr2gpt-tests)

add_executable(
  ytec-mbr2gpt-layout-tests
  Unit/mbr2gpt_layout_tests.cpp
)

target_link_libraries(
  ytec-mbr2gpt-layout-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-mbr2gpt-layout-tests)
add_test(
  NAME ytec-mbr2gpt-layout-tests
  COMMAND ytec-mbr2gpt-layout-tests
)

add_executable(
  ytec-mbr2gpt-execution-tests
  Unit/mbr2gpt_execution_tests.cpp
)

target_link_libraries(
  ytec-mbr2gpt-execution-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-mbr2gpt-execution-tests)
add_test(
  NAME ytec-mbr2gpt-execution-tests
  COMMAND ytec-mbr2gpt-execution-tests
)

add_executable(
  ytec-winre-diagnostic-tests
  Unit/winre_diagnostic_tests.cpp
)

target_link_libraries(
  ytec-winre-diagnostic-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-winre-diagnostic-tests)
add_test(
  NAME ytec-winre-diagnostic-tests
  COMMAND ytec-winre-diagnostic-tests
)

add_executable(
  ytec-winre-registration-tests
  Unit/winre_registration_tests.cpp
)

target_link_libraries(
  ytec-winre-registration-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-winre-registration-tests)
add_test(
  NAME ytec-winre-registration-tests
  COMMAND ytec-winre-registration-tests
)

add_executable(
  ytec-vss-workflow-tests
  Unit/vss_workflow_tests.cpp
)

target_link_libraries(
  ytec-vss-workflow-tests
  PRIVATE
    ytec::vss_requester
)

ytec_configure_target(ytec-vss-workflow-tests)
add_test(NAME ytec-vss-workflow-tests COMMAND ytec-vss-workflow-tests)

add_executable(ytec-vss-asr-bcd-tests Unit/vss_asr_bcd_tests.cpp)
target_link_libraries(ytec-vss-asr-bcd-tests PRIVATE ytec::vss_requester)
ytec_configure_target(ytec-vss-asr-bcd-tests)
add_test(NAME ytec-vss-asr-bcd-tests COMMAND ytec-vss-asr-bcd-tests)

add_executable(ytec-fat32-snapshot-tests Unit/fat32_snapshot_tests.cpp)
target_link_libraries(ytec-fat32-snapshot-tests PRIVATE ytec::clone_core)
ytec_configure_target(ytec-fat32-snapshot-tests)
add_test(NAME ytec-fat32-snapshot-tests COMMAND ytec-fat32-snapshot-tests)

add_executable(ytec-vss-asr-esp-tests Unit/vss_asr_esp_tests.cpp)
target_link_libraries(ytec-vss-asr-esp-tests PRIVATE ytec::vss_requester)
ytec_configure_target(ytec-vss-asr-esp-tests)
add_test(NAME ytec-vss-asr-esp-tests COMMAND ytec-vss-asr-esp-tests)

add_executable(ytec-vss-callback-esp-reader-tests Unit/vss_callback_esp_reader_tests.cpp)
target_link_libraries(ytec-vss-callback-esp-reader-tests PRIVATE ytec::vss_requester)
ytec_configure_target(ytec-vss-callback-esp-reader-tests)
add_test(NAME ytec-vss-callback-esp-reader-tests COMMAND ytec-vss-callback-esp-reader-tests)

add_executable(ytec-vss-esp-source-topology-tests Unit/vss_esp_source_topology_tests.cpp)
target_include_directories(ytec-vss-esp-source-topology-tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src"
  "${PROJECT_SOURCE_DIR}/src/VssRequester/include"
  "${PROJECT_SOURCE_DIR}/src/CloneCore/include")
ytec_configure_target(ytec-vss-esp-source-topology-tests)
add_test(NAME ytec-vss-esp-source-topology-tests COMMAND ytec-vss-esp-source-topology-tests)

add_executable(ytec-vss-esp-captured-bcd-tests Unit/vss_esp_captured_bcd_tests.cpp
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_captured_bcd.cpp")
target_include_directories(ytec-vss-esp-captured-bcd-tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src/CloneCore/include" "${PROJECT_SOURCE_DIR}/src/VssRequester/src")
target_compile_definitions(ytec-vss-esp-captured-bcd-tests PRIVATE YTEC_VSS_ESP_SOURCE_DIAGNOSTIC)
ytec_configure_target(ytec-vss-esp-captured-bcd-tests)
add_test(NAME ytec-vss-esp-captured-bcd-tests COMMAND ytec-vss-esp-captured-bcd-tests)

add_executable(ytec-vss-esp-bcd-tree-tests Unit/vss_esp_bcd_tree_tests.cpp
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_bcd_tree.cpp"
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_winre_registration.cpp"
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_loaded_bcd.cpp")
target_include_directories(ytec-vss-esp-bcd-tree-tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src")
target_compile_definitions(ytec-vss-esp-bcd-tree-tests PRIVATE YTEC_VSS_ESP_SOURCE_DIAGNOSTIC)
target_link_libraries(ytec-vss-esp-bcd-tree-tests PRIVATE ytec::boot_repair Advapi32)
ytec_configure_target(ytec-vss-esp-bcd-tree-tests)
add_test(NAME ytec-vss-esp-bcd-tree-tests COMMAND ytec-vss-esp-bcd-tree-tests)

add_executable(ytec-vss-esp-file-ledger-tests Unit/vss_esp_file_ledger_tests.cpp
  "${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_file_ledger.cpp")
target_include_directories(ytec-vss-esp-file-ledger-tests PRIVATE
  "${PROJECT_SOURCE_DIR}/src/CloneCore/include" "${PROJECT_SOURCE_DIR}/src/VssRequester/src")
target_compile_definitions(ytec-vss-esp-file-ledger-tests PRIVATE YTEC_VSS_ESP_SOURCE_DIAGNOSTIC)
ytec_configure_target(ytec-vss-esp-file-ledger-tests)
add_test(NAME ytec-vss-esp-file-ledger-tests COMMAND ytec-vss-esp-file-ledger-tests)

add_executable(
  ytec-vss-diff-area-monitor-tests
  Unit/vss_diff_area_monitor_tests.cpp
)

target_link_libraries(
  ytec-vss-diff-area-monitor-tests
  PRIVATE
    ytec::vss_requester
)

ytec_configure_target(ytec-vss-diff-area-monitor-tests)
add_test(
  NAME ytec-vss-diff-area-monitor-tests
  COMMAND ytec-vss-diff-area-monitor-tests
)

add_executable(
  ytec-windows-bcdboot-trust-tests
  Integration/windows_bcdboot_trust_tests.cpp
)

target_link_libraries(
  ytec-windows-bcdboot-trust-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-windows-bcdboot-trust-tests)
add_test(
  NAME ytec-windows-bcdboot-trust-tests
  COMMAND ytec-windows-bcdboot-trust-tests
)

add_executable(
  ytec-media-builder-tests
  Unit/media_builder_tests.cpp
)

target_link_libraries(
  ytec-media-builder-tests
  PRIVATE
    ytec::media_builder
)

ytec_configure_target(ytec-media-builder-tests)
add_test(NAME ytec-media-builder-tests COMMAND ytec-media-builder-tests)

add_executable(
  ytec-media-driver-selection-tests
  Unit/media_driver_selection_tests.cpp
)

target_link_libraries(
  ytec-media-driver-selection-tests
  PRIVATE
    ytec::media_builder
)

ytec_configure_target(ytec-media-driver-selection-tests)
add_executable(ytec-media-driver-source-lease-acceptance
  Integration/windows_driver_source_lease_acceptance.cpp)
target_link_libraries(ytec-media-driver-source-lease-acceptance PRIVATE ytec::media_builder)
ytec_configure_target(ytec-media-driver-source-lease-acceptance)
# Run explicitly on an approved ADK-equipped validation host; not default CTest.
add_executable(ytec-owned-media-wim-tests Unit/owned_media_wim_tests.cpp)
target_link_libraries(ytec-owned-media-wim-tests PRIVATE ytec::media_builder)
ytec_configure_target(ytec-owned-media-wim-tests)
add_test(NAME ytec-owned-media-wim-tests COMMAND ytec-owned-media-wim-tests)
add_executable(ytec-owned-media-wim-staging-tests Unit/owned_media_wim_staging_tests.cpp)
target_link_libraries(ytec-owned-media-wim-staging-tests PRIVATE ytec::media_builder)
ytec_configure_target(ytec-owned-media-wim-staging-tests)
add_test(NAME ytec-owned-media-wim-staging-tests COMMAND ytec-owned-media-wim-staging-tests)
add_executable(ytec-owned-adk-media-inputs-tests Unit/owned_adk_media_inputs_tests.cpp)
target_link_libraries(ytec-owned-adk-media-inputs-tests PRIVATE ytec::media_builder)
ytec_configure_target(ytec-owned-adk-media-inputs-tests)
add_test(NAME ytec-owned-adk-media-inputs-tests COMMAND ytec-owned-adk-media-inputs-tests)
if(YTEC_BUILD_DESTRUCTIVE_VM_TESTS)
  add_executable(ytec-owned-media-wim-acceptance Integration/windows_owned_media_wim_acceptance.cpp)
  target_link_libraries(ytec-owned-media-wim-acceptance PRIVATE ytec::media_builder ytec::boot_repair ytec::image_format)
  ytec_configure_target(ytec-owned-media-wim-acceptance)
  add_executable(ytec-current-sdk-owned-wim-acceptance Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_link_libraries(ytec-current-sdk-owned-wim-acceptance PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-owned-wim-acceptance)
  add_executable(ytec-current-sdk-owned-wim-diagnostic-v4 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-owned-wim-diagnostic-v4 PRIVATE YTEC_OWNED_WIM_DIAGNOSTIC_V4=1)
  target_link_libraries(ytec-current-sdk-owned-wim-diagnostic-v4 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-owned-wim-diagnostic-v4)
  add_executable(ytec-current-sdk-owned-wim-diagnostic-v5 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-owned-wim-diagnostic-v5 PRIVATE YTEC_OWNED_WIM_DIAGNOSTIC_V5=1)
  target_link_libraries(ytec-current-sdk-owned-wim-diagnostic-v5 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-owned-wim-diagnostic-v5)
  add_executable(ytec-current-sdk-driver-commit-acceptance-v6 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-driver-commit-acceptance-v6 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1)
  target_link_libraries(ytec-current-sdk-driver-commit-acceptance-v6 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-driver-commit-acceptance-v6)
  add_executable(ytec-current-sdk-driver-commit-acceptance-v7 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-driver-commit-acceptance-v7 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_COMMIT_RETRY_V7=1)
  target_link_libraries(ytec-current-sdk-driver-commit-acceptance-v7 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-driver-commit-acceptance-v7)
  add_executable(ytec-current-sdk-source-reader-acceptance-v8 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-source-reader-acceptance-v8 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1)
  target_link_libraries(ytec-current-sdk-source-reader-acceptance-v8 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-source-reader-acceptance-v8)
  add_executable(ytec-current-sdk-source-reader-acceptance-v9 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-source-reader-acceptance-v9 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_SOURCE_READER_RETRY_V9=1)
  target_link_libraries(ytec-current-sdk-source-reader-acceptance-v9 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-source-reader-acceptance-v9)
  add_executable(ytec-current-sdk-adk-inputs-acceptance-v10 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-adk-inputs-acceptance-v10 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-current-sdk-adk-inputs-acceptance-v10 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-adk-inputs-acceptance-v10)
  add_executable(ytec-current-sdk-wim-metadata-acceptance-v11 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-wim-metadata-acceptance-v11 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1 YTEC_OWNED_WIM_METADATA_V11=1)
  target_link_libraries(ytec-current-sdk-wim-metadata-acceptance-v11 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-wim-metadata-acceptance-v11)
  add_executable(ytec-current-sdk-wim-metadata-acceptance-v12 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-wim-metadata-acceptance-v12 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1 YTEC_OWNED_WIM_METADATA_V11=1 YTEC_OWNED_WIM_METADATA_RETRY_V12=1)
  target_link_libraries(ytec-current-sdk-wim-metadata-acceptance-v12 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-wim-metadata-acceptance-v12)
  add_executable(ytec-current-sdk-native-servicing-acceptance-v13 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-native-servicing-acceptance-v13 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1 YTEC_OWNED_WIM_METADATA_V11=1 YTEC_OWNED_WIM_NATIVE_SERVICING_V13=1)
  target_link_libraries(ytec-current-sdk-native-servicing-acceptance-v13 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-native-servicing-acceptance-v13)
  add_executable(ytec-current-sdk-native-servicing-acceptance-v14 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-native-servicing-acceptance-v14 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1 YTEC_OWNED_WIM_METADATA_V11=1 YTEC_OWNED_WIM_NATIVE_SERVICING_V13=1 YTEC_OWNED_WIM_NATIVE_SERVICING_RETRY_V14=1)
  target_link_libraries(ytec-current-sdk-native-servicing-acceptance-v14 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-native-servicing-acceptance-v14)
  add_executable(ytec-rescue-wim-bridge-acceptance-v15 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v15 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v15 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v15)
  add_executable(ytec-rescue-wim-bridge-acceptance-v16 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v16 PRIVATE YTEC_BRIDGE_ACCEPTANCE_RETRY_V16=1 YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v16 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v16)
  add_executable(ytec-rescue-wim-bridge-acceptance-v17 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v17 PRIVATE YTEC_BRIDGE_ACCEPTANCE_RETRY_V17=1 YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v17 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v17)
  add_executable(ytec-rescue-wim-bridge-acceptance-v18 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v18 PRIVATE YTEC_BRIDGE_BOOT_CACHE_V18=1 YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v18 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v18)
  add_executable(ytec-rescue-wim-bridge-acceptance-v19 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v19 PRIVATE YTEC_BRIDGE_BOOT_CACHE_V19=1 YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v19 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v19)
  add_executable(ytec-rescue-wim-bridge-acceptance-v20 Integration/windows_rescue_wim_bridge_acceptance.cpp)
  target_compile_definitions(ytec-rescue-wim-bridge-acceptance-v20 PRIVATE YTEC_BRIDGE_BOOT_CACHE_V20=1 YTEC_BRIDGE_BOOT_CACHE_V19=1 YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-bridge-acceptance-v20 PRIVATE ytec-rescue-wim-bridge ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-bridge-acceptance-v20)
  add_executable(ytec-rescue-wim-reopen-v17 Integration/windows_rescue_wim_reopen_v17.cpp)
  target_compile_definitions(ytec-rescue-wim-reopen-v17 PRIVATE YTEC_OWNED_WIM_COMMIT_V6=1 YTEC_OWNED_WIM_SOURCE_READER_V8=1 YTEC_OWNED_WIM_ADK_INPUTS_V10=1)
  target_link_libraries(ytec-rescue-wim-reopen-v17 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-rescue-wim-reopen-v17)
  add_executable(ytec-current-sdk-source-v8-recovery-v3 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-source-v8-recovery-v3 PRIVATE YTEC_OWNED_WIM_RECOVERY_V1=1 YTEC_OWNED_WIM_RECOVERY_RETRY_V2=1 YTEC_OWNED_WIM_RECOVERY_SOURCE_V8=1)
  target_link_libraries(ytec-current-sdk-source-v8-recovery-v3 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-source-v8-recovery-v3)
  add_executable(ytec-current-sdk-explicit-mount-recovery-v1 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-explicit-mount-recovery-v1 PRIVATE YTEC_OWNED_WIM_RECOVERY_V1=1)
  target_link_libraries(ytec-current-sdk-explicit-mount-recovery-v1 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-explicit-mount-recovery-v1)
  add_executable(ytec-current-sdk-explicit-mount-recovery-v2 Integration/windows_current_sdk_owned_wim_acceptance.cpp)
  target_compile_definitions(ytec-current-sdk-explicit-mount-recovery-v2 PRIVATE YTEC_OWNED_WIM_RECOVERY_V1=1 YTEC_OWNED_WIM_RECOVERY_RETRY_V2=1)
  target_link_libraries(ytec-current-sdk-explicit-mount-recovery-v2 PRIVATE ytec::media_builder ytec::image_format Iphlpapi)
  ytec_configure_target(ytec-current-sdk-explicit-mount-recovery-v2)
  add_executable(ytec-current-driver-input-probe Integration/windows_current_driver_input_probe.cpp)
  target_link_libraries(ytec-current-driver-input-probe PRIVATE ytec::media_builder)
  ytec_configure_target(ytec-current-driver-input-probe)
  add_executable(ytec-wim-handle-characterization Integration/windows_wim_handle_characterization.cpp)
  target_link_libraries(ytec-wim-handle-characterization PRIVATE ytec::media_builder ytec::boot_repair ytec::image_format)
  ytec_configure_target(ytec-wim-handle-characterization)
  if(YTEC_DISM_SDK_INCLUDE_DIR)
    add_executable(ytec-wim-root-share-probe Integration/windows_wim_root_share_probe.cpp)
    target_include_directories(ytec-wim-root-share-probe PRIVATE "${YTEC_DISM_SDK_INCLUDE_DIR}")
    target_link_libraries(ytec-wim-root-share-probe PRIVATE ytec::media_builder ytec::boot_repair ytec::image_format)
    ytec_configure_target(ytec-wim-root-share-probe)
  endif()
endif()
add_test(
  NAME ytec-media-driver-selection-tests
  COMMAND ytec-media-driver-selection-tests
)

add_executable(
  ytec-windows-adk-detection-tests
  Integration/windows_adk_detection_tests.cpp
)

target_link_libraries(
  ytec-windows-adk-detection-tests
  PRIVATE
    ytec::media_builder
)

ytec_configure_target(ytec-windows-adk-detection-tests)
add_test(
  NAME ytec-windows-adk-detection-tests
  COMMAND ytec-windows-adk-detection-tests
)

add_test(
  NAME ytec-winpe-environment-json
  COMMAND ytec-winpe-environment --json
)
set_tests_properties(
  ytec-winpe-environment-json
  PROPERTIES
    PASS_REGULAR_EXPRESSION "\\\"schemaVersion\\\": 1"
)

add_executable(
  ytec-physical-disk-tests
  Unit/physical_disk_tests.cpp
)

target_link_libraries(
  ytec-physical-disk-tests
  PRIVATE
    ytec::disk_model
)

ytec_configure_target(ytec-physical-disk-tests)
add_test(NAME ytec-physical-disk-tests COMMAND ytec-physical-disk-tests)

add_executable(
  ytec-connection-identity-tests
  Unit/connection_identity_tests.cpp
)

target_link_libraries(
  ytec-connection-identity-tests
  PRIVATE
    ytec::disk_model
)

ytec_configure_target(ytec-connection-identity-tests)
add_test(
  NAME ytec-connection-identity-tests
  COMMAND ytec-connection-identity-tests
)

add_executable(
  ytec-image-format-tests
  Unit/image_format_tests.cpp
)

target_link_libraries(
  ytec-image-format-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-image-format-tests)
add_test(NAME ytec-image-format-tests COMMAND ytec-image-format-tests)

add_executable(
  ytec-image-fuzz-tests
  ImageFuzz/image_fuzz_smoke.cpp
)

target_link_libraries(
  ytec-image-fuzz-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-image-fuzz-tests)
add_test(NAME ytec-image-fuzz-tests COMMAND ytec-image-fuzz-tests)
set_tests_properties(ytec-image-fuzz-tests PROPERTIES TIMEOUT 120)

option(YTEC_BUILD_WINRE_METADATA_LIBFUZZER "Build the opt-in in-memory WinRE record/journal fuzzer" OFF)
option(YTEC_BUILD_BCD_DEVICE_LIBFUZZER "Build the opt-in in-memory BCD device reference fuzzer" OFF)
option(YTEC_BUILD_FAT32_LIBFUZZER "Build the opt-in in-memory FAT32 snapshot fuzzer" OFF)
if(YTEC_BUILD_FAT32_LIBFUZZER)
  if(NOT MSVC OR MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "YTEC_BUILD_FAT32_LIBFUZZER requires MSVC 19.50 or newer")
  endif()
  add_library(ytec-fat32-fuzz-codec STATIC ${PROJECT_SOURCE_DIR}/src/CloneCore/src/fat32_snapshot.cpp)
  target_include_directories(ytec-fat32-fuzz-codec PUBLIC ${PROJECT_SOURCE_DIR}/src/CloneCore/include)
  ytec_configure_target(ytec-fat32-fuzz-codec)
  target_compile_definitions(ytec-fat32-fuzz-codec PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-fat32-fuzz-codec PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  add_executable(ytec-fat32-libfuzzer Fat32Fuzz/fat32_snapshot_libfuzzer.cpp)
  target_link_libraries(ytec-fat32-libfuzzer PRIVATE ytec-fat32-fuzz-codec)
  ytec_configure_target(ytec-fat32-libfuzzer)
  target_compile_definitions(ytec-fat32-libfuzzer PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-fat32-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-fat32-libfuzzer PRIVATE /INCREMENTAL:NO)
  add_executable(ytec-esp-file-ledger-libfuzzer
    Fat32Fuzz/esp_file_ledger_libfuzzer.cpp
    ${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_file_ledger.cpp)
  target_include_directories(ytec-esp-file-ledger-libfuzzer PRIVATE
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include ${PROJECT_SOURCE_DIR}/src/VssRequester/src)
  ytec_configure_target(ytec-esp-file-ledger-libfuzzer)
  target_compile_definitions(ytec-esp-file-ledger-libfuzzer PRIVATE
    YTEC_VSS_ESP_SOURCE_DIAGNOSTIC _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-esp-file-ledger-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-esp-file-ledger-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()
option(YTEC_BUILD_BCD_GRAPH_LIBFUZZER "Build the opt-in in-memory WinRE BCD graph/planner fuzzer" OFF)
if(YTEC_BUILD_BCD_GRAPH_LIBFUZZER)
  if(MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "YTEC_BUILD_BCD_GRAPH_LIBFUZZER requires MSVC 19.50 or newer")
  endif()
  # Compile the actual graph parser/planner/readback, not an uninstrumented
  # production library. The harness uses only immutable snapshot overloads.
  add_executable(ytec-bcd-graph-libfuzzer
    BCDGraphFuzz/bcd_graph_libfuzzer.cpp
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/registry_hive.cpp
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/bcd_device.cpp
    ${PROJECT_SOURCE_DIR}/src/CloneCore/src/error.cpp)
  target_include_directories(ytec-bcd-graph-libfuzzer PRIVATE
    ${PROJECT_SOURCE_DIR}/src/BootRepair/include
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include
    ${PROJECT_SOURCE_DIR}/src/DiskModel/include)
  target_link_libraries(ytec-bcd-graph-libfuzzer PRIVATE advapi32 ole32)
  ytec_configure_target(ytec-bcd-graph-libfuzzer)
  target_compile_definitions(ytec-bcd-graph-libfuzzer PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-bcd-graph-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-bcd-graph-libfuzzer PRIVATE /INCREMENTAL:NO)
  add_executable(ytec-esp-bcd-tree-libfuzzer
    BCDGraphFuzz/esp_bcd_tree_libfuzzer.cpp
    ${PROJECT_SOURCE_DIR}/src/VssRequester/src/esp_bcd_tree.cpp)
  target_include_directories(ytec-esp-bcd-tree-libfuzzer PRIVATE
    ${PROJECT_SOURCE_DIR}/src/VssRequester/src)
  ytec_configure_target(ytec-esp-bcd-tree-libfuzzer)
  target_compile_definitions(ytec-esp-bcd-tree-libfuzzer PRIVATE
    YTEC_VSS_ESP_SOURCE_DIAGNOSTIC _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-esp-bcd-tree-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-esp-bcd-tree-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()
if(YTEC_BUILD_BCD_DEVICE_LIBFUZZER)
  if(MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "YTEC_BUILD_BCD_DEVICE_LIBFUZZER requires MSVC 19.50 or newer")
  endif()
  add_executable(ytec-bcd-device-libfuzzer
    BCDDeviceFuzz/bcd_device_libfuzzer.cpp
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/bcd_device.cpp)
  target_include_directories(ytec-bcd-device-libfuzzer PRIVATE
    ${PROJECT_SOURCE_DIR}/src/BootRepair/include
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include)
  ytec_configure_target(ytec-bcd-device-libfuzzer)
  target_compile_definitions(ytec-bcd-device-libfuzzer PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-bcd-device-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-bcd-device-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()
if(YTEC_BUILD_WINRE_METADATA_LIBFUZZER)
  if(MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "YTEC_BUILD_WINRE_METADATA_LIBFUZZER requires MSVC 19.50 or newer")
  endif()
  # Instrument the exact parser, shared plan validator and CRC implementation;
  # the twin has no native file/session/record-store backend or disk I/O.
  add_library(ytec-winre-metadata-fuzz-codec STATIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/winre_metadata_record.cpp
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/winre_metadata_transaction.cpp
    ${PROJECT_SOURCE_DIR}/src/CloneCore/src/crc32.cpp)
  target_include_directories(ytec-winre-metadata-fuzz-codec PUBLIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/include
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include
    ${PROJECT_SOURCE_DIR}/src/DiskModel/include)
  ytec_configure_target(ytec-winre-metadata-fuzz-codec)
  target_compile_definitions(ytec-winre-metadata-fuzz-codec PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-winre-metadata-fuzz-codec PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  add_executable(ytec-winre-metadata-libfuzzer MetadataFuzz/winre_metadata_libfuzzer.cpp)
  target_link_libraries(ytec-winre-metadata-libfuzzer PRIVATE ytec-winre-metadata-fuzz-codec)
  ytec_configure_target(ytec-winre-metadata-libfuzzer)
  target_compile_definitions(ytec-winre-metadata-libfuzzer PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-winre-metadata-libfuzzer PRIVATE /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-winre-metadata-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()

option(
  YTEC_BUILD_IMAGE_LIBFUZZER
  "Build the opt-in MSVC coverage-guided .tsumugi v1 fuzz target"
  OFF
)

if(YTEC_BUILD_IMAGE_LIBFUZZER)
  if(MSVC_VERSION LESS 1950)
    message(FATAL_ERROR
      "YTEC_BUILD_IMAGE_LIBFUZZER requires MSVC 19.50 or newer")
  endif()

  # Compile a parser-only twin so coverage instrumentation never changes the
  # production ImageFormat target or normal test executables in this build.
  add_library(
    ytec-image-libfuzzer-format
    STATIC
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/compression.cpp
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/partition_snapshot.cpp
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/sha256.cpp
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/tsumugi.cpp
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/tsumugi_crypto.cpp
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/src/tsumugi_manifest.cpp
  )

  target_include_directories(
    ytec-image-libfuzzer-format
    PUBLIC
      ${PROJECT_SOURCE_DIR}/src/ImageFormat/include
  )

  # CloneCore is deliberately reused from the normal MSVC build graph. Keep
  # the MSVC STL annotation ABI consistent across that boundary; ASan still
  # instruments the parser twin and harness themselves.
  target_compile_definitions(
    ytec-image-libfuzzer-format
    PRIVATE
      _DISABLE_STRING_ANNOTATION
      _DISABLE_VECTOR_ANNOTATION
  )

  target_link_libraries(
    ytec-image-libfuzzer-format
    PUBLIC
      ytec::clone_core
    PRIVATE
      bcrypt
      advapi32
      ytec::argon2
      ytec::zstd
  )

  ytec_configure_target(ytec-image-libfuzzer-format)
  target_compile_options(
    ytec-image-libfuzzer-format
    PRIVATE
      /fsanitize=fuzzer
      /fsanitize=address
  )

  add_executable(
    ytec-image-libfuzzer
    ImageFuzz/image_fuzz_libfuzzer.cpp
  )

  target_link_libraries(
    ytec-image-libfuzzer
    PRIVATE
      ytec-image-libfuzzer-format
  )

  ytec_configure_target(ytec-image-libfuzzer)
  target_compile_definitions(
    ytec-image-libfuzzer
    PRIVATE
      _DISABLE_STRING_ANNOTATION
      _DISABLE_VECTOR_ANNOTATION
  )
  target_compile_options(
    ytec-image-libfuzzer
    PRIVATE
      /fsanitize=fuzzer
      /fsanitize=address
  )
  target_link_options(
    ytec-image-libfuzzer
    PRIVATE
      /INCREMENTAL:NO
  )
endif()

add_executable(
  ytec-backup-manifest-tests
  Unit/backup_manifest_tests.cpp
)

target_link_libraries(
  ytec-backup-manifest-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-backup-manifest-tests)
add_test(
  NAME ytec-backup-manifest-tests
  COMMAND ytec-backup-manifest-tests
)

add_executable(
  ytec-shrink-image-manifest-tests
  Unit/shrink_image_manifest_tests.cpp
)

target_link_libraries(
  ytec-shrink-image-manifest-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-shrink-image-manifest-tests)
add_test(
  NAME ytec-shrink-image-manifest-tests
  COMMAND ytec-shrink-image-manifest-tests
)

add_executable(
  ytec-migration-engine-tests
  Unit/migration_engine_tests.cpp
)

target_link_libraries(
  ytec-migration-engine-tests
  PRIVATE
    ytec::migration_engine
    ytec::windows_dism
)

ytec_configure_target(ytec-migration-engine-tests)
add_test(
  NAME ytec-migration-engine-tests
  COMMAND ytec-migration-engine-tests
)

add_executable(
  ytec-partition-snapshot-capture-tests
  Unit/partition_snapshot_capture_tests.cpp
)

target_link_libraries(
  ytec-partition-snapshot-capture-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-partition-snapshot-capture-tests)
add_test(
  NAME ytec-partition-snapshot-capture-tests
  COMMAND ytec-partition-snapshot-capture-tests
)

add_executable(
  ytec-dcimg-stream-tests
  Unit/dcimg_stream_tests.cpp
)

target_link_libraries(
  ytec-dcimg-stream-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-dcimg-stream-tests)
add_test(NAME ytec-dcimg-stream-tests COMMAND ytec-dcimg-stream-tests)

add_executable(
  ytec-windows-file-staging-tests
  Unit/windows_file_staging_tests.cpp
)

target_link_libraries(
  ytec-windows-file-staging-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-windows-file-staging-tests)
add_test(
  NAME ytec-windows-file-staging-tests
  COMMAND ytec-windows-file-staging-tests
)

add_executable(
  ytec-windows-tsumugi-destination-tests
  Unit/windows_tsumugi_destination_tests.cpp
)

target_link_libraries(
  ytec-windows-tsumugi-destination-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-windows-tsumugi-destination-tests)
add_test(
  NAME ytec-windows-tsumugi-destination-tests
  COMMAND ytec-windows-tsumugi-destination-tests
)

add_executable(
  ytec-windows-tsumugi-rescue-staging-tests
  Unit/windows_tsumugi_rescue_staging_tests.cpp
)

target_link_libraries(
  ytec-windows-tsumugi-rescue-staging-tests
  PRIVATE
    ytec::image_format
)

ytec_configure_target(ytec-windows-tsumugi-rescue-staging-tests)
add_test(
  NAME ytec-windows-tsumugi-rescue-staging-tests
  COMMAND ytec-windows-tsumugi-rescue-staging-tests
)

add_executable(
  ytec-restore-image-read-session-tests
  Unit/restore_image_read_session_tests.cpp
)

target_link_libraries(
  ytec-restore-image-read-session-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-restore-image-read-session-tests)
add_test(
  NAME ytec-restore-image-read-session-tests
  COMMAND ytec-restore-image-read-session-tests
)

add_executable(
  ytec-vss-snapshot-image-tests
  Unit/vss_snapshot_image_tests.cpp
)

target_link_libraries(
  ytec-vss-snapshot-image-tests
  PRIVATE
    ytec::legacy_vss_image
)

ytec_configure_target(ytec-vss-snapshot-image-tests)
add_test(
  NAME ytec-vss-snapshot-image-tests
  COMMAND ytec-vss-snapshot-image-tests
)

add_executable(
  ytec-tsumugi-snapshot-tests
  Unit/tsumugi_snapshot_tests.cpp
)

target_link_libraries(
  ytec-tsumugi-snapshot-tests
  PRIVATE
    ytec::vss_requester
)

ytec_configure_target(ytec-tsumugi-snapshot-tests)
add_test(
  NAME ytec-tsumugi-snapshot-tests
  COMMAND ytec-tsumugi-snapshot-tests
)

add_executable(
  ytec-vss-snapshot-plan-tests
  Unit/vss_snapshot_plan_tests.cpp
)

target_link_libraries(
  ytec-vss-snapshot-plan-tests
  PRIVATE
    ytec::vss_requester
)

ytec_configure_target(ytec-vss-snapshot-plan-tests)
add_test(
  NAME ytec-vss-snapshot-plan-tests
  COMMAND ytec-vss-snapshot-plan-tests
)

add_executable(
  ytec-online-backup-tests
  Unit/online_backup_tests.cpp
)

target_link_libraries(
  ytec-online-backup-tests
  PRIVATE
    ytec::legacy_vss_image
)

ytec_configure_target(ytec-online-backup-tests)
add_test(
  NAME ytec-online-backup-tests
  COMMAND ytec-online-backup-tests
)

add_executable(
  ytec-phase2-synthetic-restore-tests
  Integration/synthetic_image_restore_tests.cpp
)

target_link_libraries(
  ytec-phase2-synthetic-restore-tests
  PRIVATE
    ytec::legacy_image_format
)

ytec_configure_target(ytec-phase2-synthetic-restore-tests)
add_test(
  NAME ytec-phase2-synthetic-restore-tests
  COMMAND ytec-phase2-synthetic-restore-tests
)

add_executable(
  ytec-mbr-tests
  Unit/mbr_tests.cpp
)

target_link_libraries(
  ytec-mbr-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-mbr-tests)
add_test(NAME ytec-mbr-tests COMMAND ytec-mbr-tests)

add_executable(
  ytec-phase3-synthetic-tests
  Integration/synthetic_mbr_clone_tests.cpp
)

target_link_libraries(
  ytec-phase3-synthetic-tests
  PRIVATE
    ytec::clone_core
)

ytec_configure_target(ytec-phase3-synthetic-tests)
add_test(NAME ytec-phase3-synthetic-tests COMMAND ytec-phase3-synthetic-tests)

if(YTEC_BUILD_DESTRUCTIVE_VM_TESTS)
  add_library(
    ytec-vm-clone-execution
    STATIC
      VM/vm_clone_execution_service.cpp
  )

  target_include_directories(
    ytec-vm-clone-execution
    PUBLIC
      ${CMAKE_CURRENT_SOURCE_DIR}/VM
  )

  target_link_libraries(
    ytec-vm-clone-execution
    PUBLIC
      ytec::disk_model
      ytec::winpe_app_logic
  )

  target_compile_definitions(
    ytec-vm-clone-execution
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-vm-clone-execution)

  add_executable(
    ytec-phase1-physical-clone-vm
    VM/physical_clone_vm.cpp
  )

  target_link_libraries(
    ytec-phase1-physical-clone-vm
    PRIVATE
      ytec-vm-clone-execution
  )

  target_compile_definitions(
    ytec-phase1-physical-clone-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase1-physical-clone-vm)

  add_executable(
    ytec-product-mbr2gpt-verifier-vm
    VM/product_mbr2gpt_verifier_vm.cpp
  )

  target_link_libraries(
    ytec-product-mbr2gpt-verifier-vm
    PRIVATE
      ytec-vm-clone-execution
  )

  target_compile_definitions(
    ytec-product-mbr2gpt-verifier-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-product-mbr2gpt-verifier-vm)

  add_executable(
    ytec-phase1-bcdboot-vm
    VM/boot_repair_vm.cpp
  )

  target_link_libraries(
    ytec-phase1-bcdboot-vm
    PRIVATE
      ytec::boot_repair
      ytec::disk_model
  )

  target_compile_definitions(
    ytec-phase1-bcdboot-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase1-bcdboot-vm)

  add_executable(
    ytec-phase3-bcdboot-vm
    VM/mbr_boot_repair_vm.cpp
  )

  target_link_libraries(
    ytec-phase3-bcdboot-vm
    PRIVATE
      ytec-vm-clone-execution
      ytec::boot_repair
  )

  target_compile_definitions(
    ytec-phase3-bcdboot-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase3-bcdboot-vm)

  add_executable(
    ytec-phase4-mbr2gpt-vm
    VM/mbr2gpt_vm.cpp
  )

  target_link_libraries(
    ytec-phase4-mbr2gpt-vm
    PRIVATE
      ytec-vm-clone-execution
      ytec::boot_repair
  )

  target_compile_definitions(
    ytec-phase4-mbr2gpt-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase4-mbr2gpt-vm)

  add_executable(
    ytec-phase4-bcdboot-vm
    VM/boot_repair_vm.cpp
  )

  target_link_libraries(
    ytec-phase4-bcdboot-vm
    PRIVATE
      ytec::boot_repair
      ytec::disk_model
  )

  target_compile_definitions(
    ytec-phase4-bcdboot-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
      YTEC_VM_PHASE4_BCDBOOT=1
      YTEC_VM_BCDBOOT_TARGET_GIB=56
  )

  ytec_configure_target(ytec-phase4-bcdboot-vm)

  add_executable(
    ytec-phase5-vss-live-vm
    VM/vss_live_validation.cpp
  )

  target_link_libraries(
    ytec-phase5-vss-live-vm
    PRIVATE
      ytec::vss_requester
  )

  target_compile_definitions(
    ytec-phase5-vss-live-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase5-vss-live-vm)
  if(MSVC AND YTEC_ENABLE_MSVC_ANALYZE)
    # Windows SDK 10.0.26100のRegOpenKeyExW SAL注釈自体がC6553を出す。
    # 抑制はVirtualBox判定を持つVM専用ハーネス1ターゲットだけに限定する。
    target_compile_options(ytec-phase5-vss-live-vm PRIVATE /wd6553)
  endif()

  add_executable(
    ytec-phase5-file-staging-vm
    VM/file_staging_validation.cpp
  )

  target_link_libraries(
    ytec-phase5-file-staging-vm
    PRIVATE
      advapi32
      ytec::disk_model
      ytec::legacy_image_format
  )

  target_compile_definitions(
    ytec-phase5-file-staging-vm
    PRIVATE
      YTEC_VM_DESTRUCTIVE_TEST_ONLY=1
  )

  ytec_configure_target(ytec-phase5-file-staging-vm)
  if(MSVC AND YTEC_ENABLE_MSVC_ANALYZE)
    # Windows SDK 10.0.26100のRegOpenKeyExW SAL注釈自体がC6553を出す。
    # 抑制はVirtualBox判定を持つVM専用ハーネス1ターゲットだけに限定する。
    target_compile_options(ytec-phase5-file-staging-vm PRIVATE /wd6553)
  endif()

endif()

add_executable(
  ytec-startup-data-policy-tests
  Unit/startup_data_policy_tests.cpp
)

target_link_libraries(
  ytec-startup-data-policy-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-startup-data-policy-tests)
add_test(
  NAME ytec-startup-data-policy-tests
  COMMAND ytec-startup-data-policy-tests
)

add_executable(
  ytec-windows-first-run-guidance-tests
  Unit/windows_first_run_guidance_tests.cpp
)

target_include_directories(
  ytec-windows-first-run-guidance-tests
  PRIVATE
    ${PROJECT_SOURCE_DIR}/src/WindowsApp/src
)

target_link_libraries(
  ytec-windows-first-run-guidance-tests
  PRIVATE
    ytec::windows_app
)

target_compile_definitions(
  ytec-windows-first-run-guidance-tests
  PRIVATE
    YTEC_WINDOWS_APP_MAIN_SOURCE_PATH="${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
)

ytec_configure_target(ytec-windows-first-run-guidance-tests)
add_test(
  NAME ytec-windows-first-run-guidance-tests
  COMMAND ytec-windows-first-run-guidance-tests
)

add_executable(
  ytec-log-retention-tests
  Unit/log_retention_tests.cpp
)

target_link_libraries(
  ytec-log-retention-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-log-retention-tests)
add_test(
  NAME ytec-log-retention-tests
  COMMAND ytec-log-retention-tests
)

add_executable(
  ytec-support-zip-tests
  Unit/support_zip_tests.cpp
)

target_link_libraries(
  ytec-support-zip-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-support-zip-tests)
add_test(
  NAME ytec-support-zip-tests
  COMMAND ytec-support-zip-tests
)

add_executable(
  ytec-support-zip-ui-tests
  Unit/support_zip_ui_tests.cpp
)

target_link_libraries(
  ytec-support-zip-ui-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-support-zip-ui-tests)
add_test(
  NAME ytec-support-zip-ui-tests
  COMMAND ytec-support-zip-ui-tests
)

add_executable(
  ytec-disk-health-tests
  Unit/disk_health_tests.cpp
)

target_link_libraries(
  ytec-disk-health-tests
  PRIVATE
    ytec::disk_model
)

ytec_configure_target(ytec-disk-health-tests)
add_test(
  NAME ytec-disk-health-tests
  COMMAND ytec-disk-health-tests
)

add_executable(
  ytec-windows-online-shrink-image-tests
  Unit/windows_online_shrink_image_tests.cpp
)

target_link_libraries(
  ytec-windows-online-shrink-image-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-shrink-image-tests)
add_test(
  NAME ytec-windows-online-shrink-image-tests
  COMMAND ytec-windows-online-shrink-image-tests
)

add_executable(
  ytec-windows-online-shrink-image-plan-tests
  Unit/windows_online_shrink_image_plan_tests.cpp
)

target_link_libraries(
  ytec-windows-online-shrink-image-plan-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-shrink-image-plan-tests)
add_test(
  NAME ytec-windows-online-shrink-image-plan-tests
  COMMAND ytec-windows-online-shrink-image-plan-tests
)

add_executable(
  ytec-windows-shrink-restore-transaction-tests
  Unit/windows_shrink_restore_transaction_tests.cpp
)

target_link_libraries(
  ytec-windows-shrink-restore-transaction-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-shrink-restore-transaction-tests)
add_test(
  NAME ytec-windows-shrink-restore-transaction-tests
  COMMAND ytec-windows-shrink-restore-transaction-tests
)

add_executable(
  ytec-windows-shrink-restore-platform-tests
  Unit/windows_shrink_restore_platform_tests.cpp
)

target_link_libraries(
  ytec-windows-shrink-restore-platform-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-shrink-restore-platform-tests)
add_test(
  NAME ytec-windows-shrink-restore-platform-tests
  COMMAND ytec-windows-shrink-restore-platform-tests
)

add_executable(
  ytec-windows-online-shrink-image-restore-tests
  Unit/windows_online_shrink_image_restore_tests.cpp
)

target_link_libraries(
  ytec-windows-online-shrink-image-restore-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-online-shrink-image-restore-tests)
add_test(
  NAME ytec-windows-online-shrink-image-restore-tests
  COMMAND ytec-windows-online-shrink-image-restore-tests
)

add_executable(
  ytec-windows-ntfs-shrink-capture-tests
  Unit/windows_ntfs_shrink_capture_tests.cpp
)

target_link_libraries(
  ytec-windows-ntfs-shrink-capture-tests
  PRIVATE
    ytec::windows_app
)

ytec_configure_target(ytec-windows-ntfs-shrink-capture-tests)
add_test(
  NAME ytec-windows-ntfs-shrink-capture-tests
  COMMAND ytec-windows-ntfs-shrink-capture-tests
)

add_executable(
  ytec-nvram-repair-tests
  Unit/nvram_repair_tests.cpp
)

target_link_libraries(
  ytec-nvram-repair-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-nvram-repair-tests)
add_test(
  NAME ytec-nvram-repair-tests
  COMMAND ytec-nvram-repair-tests
)

add_executable(
  ytec-efi-delete-transaction-tests
  Unit/efi_delete_transaction_tests.cpp
)

target_link_libraries(
  ytec-efi-delete-transaction-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-efi-delete-transaction-tests)
add_test(
  NAME ytec-efi-delete-transaction-tests
  COMMAND ytec-efi-delete-transaction-tests
)

add_executable(
  ytec-efi-delete-transaction-windows-tests
  Unit/efi_delete_transaction_windows_tests.cpp
)

target_link_libraries(
  ytec-efi-delete-transaction-windows-tests
  PRIVATE
    ytec::boot_repair
)

ytec_configure_target(ytec-efi-delete-transaction-windows-tests)
add_test(
  NAME ytec-efi-delete-transaction-windows-tests
  COMMAND ytec-efi-delete-transaction-windows-tests
)

add_executable(ytec-media-driver-session-tests Unit/media_driver_session_tests.cpp)
target_link_libraries(ytec-media-driver-session-tests PRIVATE ytec::media_builder)
ytec_configure_target(ytec-media-driver-session-tests)
add_test(NAME ytec-media-driver-session-tests COMMAND ytec-media-driver-session-tests)

add_executable(ytec-rescue-wim-bridge-abi-tests Unit/rescue_wim_bridge_abi_tests.cpp)
target_link_libraries(ytec-rescue-wim-bridge-abi-tests PRIVATE ytec-rescue-wim-bridge)
ytec_configure_target(ytec-rescue-wim-bridge-abi-tests)
set_target_properties(ytec-rescue-wim-bridge-abi-tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/rescue-wim-bridge-abi-tests")
add_custom_target(ytec-rescue-wim-bridge-test-runtime
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/rescue-wim-bridge-abi-tests"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ytec-rescue-wim-bridge>" "${CMAKE_CURRENT_BINARY_DIR}/rescue-wim-bridge-abi-tests"
  DEPENDS ytec-rescue-wim-bridge
  VERBATIM)
add_dependencies(ytec-rescue-wim-bridge-abi-tests ytec-rescue-wim-bridge-test-runtime)
add_test(NAME ytec-rescue-wim-bridge-abi-tests COMMAND ytec-rescue-wim-bridge-abi-tests)

add_executable(ytec-efi-boot-file-tests Unit/efi_boot_file_tests.cpp)
target_link_libraries(ytec-efi-boot-file-tests PRIVATE ytec::media_builder)
ytec_configure_target(ytec-efi-boot-file-tests)
add_test(NAME ytec-efi-boot-file-tests COMMAND ytec-efi-boot-file-tests)

add_executable(ytec-winpe-ram-volume-mapping-tests Unit/winpe_ram_volume_mapping_tests.cpp)
target_link_libraries(ytec-winpe-ram-volume-mapping-tests PRIVATE ytec::restore_resume)
ytec_configure_target(ytec-winpe-ram-volume-mapping-tests)
add_test(NAME ytec-winpe-ram-volume-mapping-tests COMMAND ytec-winpe-ram-volume-mapping-tests)

set(_ytec_bridge_interop_runtime_arguments)
if(YTEC_ENABLE_ASAN)
  # Production binding restricts DLL dependencies to its own directory and
  # System32. Preload only the active compiler's runtime in this test host.
  get_filename_component(_ytec_bridge_compiler_directory "${CMAKE_CXX_COMPILER}" DIRECTORY)
  set(_ytec_bridge_asan_runtime "${_ytec_bridge_compiler_directory}/clang_rt.asan_dynamic-x86_64.dll")
  if(NOT EXISTS "${_ytec_bridge_asan_runtime}")
    message(FATAL_ERROR "Compiler ASan runtime required by managed interop test")
  endif()
  list(APPEND _ytec_bridge_interop_runtime_arguments -SanitizerRuntimePath "${_ytec_bridge_asan_runtime}")
endif()
add_test(NAME ytec-rescue-wim-managed-interop-tests
  COMMAND "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe"
    -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass
    -File "${PROJECT_SOURCE_DIR}/scripts/Test-RescueWimBridgeInterop.ps1"
    -DllPath "$<TARGET_FILE:ytec-rescue-wim-bridge>"
    ${_ytec_bridge_interop_runtime_arguments})

add_executable(ytec-media-driver-review-tests Unit/media_driver_review_tests.cpp)
target_link_libraries(ytec-media-driver-review-tests PRIVATE ytec::windows_app)
ytec_configure_target(ytec-media-driver-review-tests)
add_test(NAME ytec-media-driver-review-tests COMMAND ytec-media-driver-review-tests)

# Explicit isolated-VM GUI acceptance only. Never add this to host CTest:
# it creates its own windows and captures them, without media/disk execution.
add_executable(ytec-media-driver-picker-ui-acceptance WIN32
  Integration/media_driver_picker_ui_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-media-driver-picker-ui-acceptance PRIVATE
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_link_libraries(ytec-media-driver-picker-ui-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comctl32)
target_link_options(ytec-media-driver-picker-ui-acceptance PRIVATE
  "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
ytec_configure_target(ytec-media-driver-picker-ui-acceptance)

# Actual local-ADK ISO integration, explicitly invoked only inside the offline
# synthetic VM scratch fixture. It is deliberately excluded from host CTest.
add_executable(ytec-reviewed-media-iso-acceptance
  Integration/windows_reviewed_media_iso_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-reviewed-media-iso-acceptance PRIVATE
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_link_libraries(ytec-reviewed-media-iso-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comctl32)
ytec_configure_target(ytec-reviewed-media-iso-acceptance)

# Full actual main-window ISO flow. Explicit isolated-VM invocation only,
# never host CTest. Rename only the entrypoint on this target; retain every
# production inventory, admission, confirmation and writer path unchanged.
set_source_files_properties(
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc" PROPERTIES OBJECT_DEPENDS
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/assets/tsumugi-drive.ico")
set_source_files_properties("${YTEC_BRAND_RESOURCE}" PROPERTIES OBJECT_DEPENDS
  "${YTEC_BRAND_DEPENDENCIES}")

add_executable(ytec-main-media-acceptance
  Integration/windows_main_media_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.manifest"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-main-media-acceptance PRIVATE
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_compile_definitions(ytec-main-media-acceptance PRIVATE
  UNICODE _UNICODE wWinMain=ytec_product_main_entry
  YTEC_PRODUCT_VERSION="${YTEC_PRODUCT_VERSION}")
target_link_libraries(ytec-main-media-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comdlg32 comctl32 dwmapi
  ntdll shell32 shcore uxtheme)
target_link_options(ytec-main-media-acceptance PRIVATE
  "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
ytec_configure_target(ytec-main-media-acceptance)

# Native driver source evidence for offline VM WIM acceptance. Explicitly
# invoked under its guarded VM path; deliberately excluded from host CTest.
add_executable(ytec-driver-inventory-evidence
  Integration/windows_driver_inventory_evidence.cpp)
target_link_libraries(ytec-driver-inventory-evidence PRIVATE ytec::media_builder)
ytec_configure_target(ytec-driver-inventory-evidence)

# Actual clone main-window acceptance; fresh synthetic disk identities only.
# No behavior overrides and no host CTest registration.
add_executable(ytec-main-clone-acceptance
  Integration/windows_main_clone_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.manifest"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-main-clone-acceptance PRIVATE "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_compile_definitions(ytec-main-clone-acceptance PRIVATE
  UNICODE _UNICODE wWinMain=ytec_product_main_entry YTEC_PRODUCT_VERSION="${YTEC_PRODUCT_VERSION}")
target_link_libraries(ytec-main-clone-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comdlg32 comctl32 dwmapi ntdll shell32 shcore uxtheme)
target_link_options(ytec-main-clone-acceptance PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
ytec_configure_target(ytec-main-clone-acceptance)

# Real system clone through the same product entrypoint; isolated VM only.
# Stable identities and synthetic corpus are mandatory. Never host CTest.
add_executable(ytec-main-system-clone-acceptance
  Integration/windows_main_system_clone_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.manifest"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-main-system-clone-acceptance PRIVATE "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_compile_definitions(ytec-main-system-clone-acceptance PRIVATE
  UNICODE _UNICODE wWinMain=ytec_product_main_entry YTEC_PRODUCT_VERSION="${YTEC_PRODUCT_VERSION}")
target_link_libraries(ytec-main-system-clone-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comdlg32 comctl32 dwmapi ntdll shell32 shcore uxtheme)
target_link_options(ytec-main-system-clone-acceptance PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
ytec_configure_target(ytec-main-system-clone-acceptance)

add_executable(ytec-system-clone-boot-diagnostic Integration/windows_system_clone_boot_diagnostic.cpp)
target_link_libraries(ytec-system-clone-boot-diagnostic PRIVATE ytec::boot_repair ytec::disk_model ytec::ui_support)
target_link_options(ytec-system-clone-boot-diagnostic PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
ytec_configure_target(ytec-system-clone-boot-diagnostic)

# Explicit isolated-VM diagnostic; never execute against host disk inventory.
add_executable(ytec-clone-source-winre-vm-diagnostic EXCLUDE_FROM_ALL
  Integration/windows_clone_source_winre_vm_diagnostic.cpp)
target_link_libraries(ytec-clone-source-winre-vm-diagnostic PRIVATE ytec::boot_repair WindowsAppLogic)
ytec_configure_target(ytec-clone-source-winre-vm-diagnostic)

  add_executable(ytec-cloned-winre-target-vm-diagnostic EXCLUDE_FROM_ALL
    Integration/windows_cloned_winre_target_vm_diagnostic.cpp)
  target_link_libraries(ytec-cloned-winre-target-vm-diagnostic PRIVATE ytec::boot_repair)
  ytec_configure_target(ytec-cloned-winre-target-vm-diagnostic)

add_executable(ytec-windows-bcd-rename-tests Integration/windows_bcd_rename_tests.cpp)
target_link_libraries(ytec-windows-bcd-rename-tests PRIVATE ytec::boot_repair)
ytec_configure_target(ytec-windows-bcd-rename-tests)
add_test(NAME ytec-windows-bcd-rename-tests COMMAND ytec-windows-bcd-rename-tests)

# Same-process actual encrypted image/restore flow; isolated synthetic VM only.
add_executable(ytec-main-image-restore-acceptance
  Integration/windows_main_image_restore_acceptance.cpp
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/main.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/media_driver_picker.cpp"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.manifest"
  "${PROJECT_SOURCE_DIR}/src/WindowsApp/src/windows_app.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/line_seed_fonts.rc"
  "${PROJECT_SOURCE_DIR}/src/UiSupport/resources/brand_assets.rc")
target_include_directories(ytec-main-image-restore-acceptance PRIVATE "${PROJECT_SOURCE_DIR}/src/WindowsApp/src")
target_compile_definitions(ytec-main-image-restore-acceptance PRIVATE
  UNICODE _UNICODE wWinMain=ytec_product_main_entry YTEC_PRODUCT_VERSION="${YTEC_PRODUCT_VERSION}")
target_link_libraries(ytec-main-image-restore-acceptance PRIVATE
  ytec::windows_app ytec::ui_support comdlg32 comctl32 dwmapi ntdll shell32 shcore uxtheme bcrypt)
target_link_options(ytec-main-image-restore-acceptance PRIVATE "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
ytec_configure_target(ytec-main-image-restore-acceptance)

option(YTEC_BUILD_WINRE_STATUS_LIBFUZZER
  "Build the opt-in in-memory REAgentC status parser fuzz target" OFF)
if(YTEC_BUILD_WINRE_STATUS_LIBFUZZER)
  if(MSVC_VERSION LESS 1950)
    message(FATAL_ERROR "WinRE status libFuzzer requires MSVC 19.50 or newer")
  endif()
  # Only the production byte parser is instrumented; no process, disk, image
  # probe, registration transaction, metadata session or publication backend.
  add_library(ytec-winre-status-fuzz-codec STATIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/src/reagentc_status.cpp)
  target_include_directories(ytec-winre-status-fuzz-codec PUBLIC
    ${PROJECT_SOURCE_DIR}/src/BootRepair/include
    ${PROJECT_SOURCE_DIR}/src/CloneCore/include
    ${PROJECT_SOURCE_DIR}/src/DiskModel/include)
  ytec_configure_target(ytec-winre-status-fuzz-codec)
  target_compile_definitions(ytec-winre-status-fuzz-codec PRIVATE
    _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-winre-status-fuzz-codec PRIVATE
    /fsanitize=fuzzer /fsanitize=address /Zi)
  add_executable(ytec-winre-status-libfuzzer WinReStatusFuzz/reagentc_status_libfuzzer.cpp)
  target_link_libraries(ytec-winre-status-libfuzzer PRIVATE ytec-winre-status-fuzz-codec)
  ytec_configure_target(ytec-winre-status-libfuzzer)
  target_compile_definitions(ytec-winre-status-libfuzzer PRIVATE
    _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
  target_compile_options(ytec-winre-status-libfuzzer PRIVATE
    /fsanitize=fuzzer /fsanitize=address /Zi)
  target_link_options(ytec-winre-status-libfuzzer PRIVATE /INCREMENTAL:NO)
endif()
