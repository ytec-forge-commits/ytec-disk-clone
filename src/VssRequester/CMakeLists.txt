add_library(
  VssRequester
  STATIC
    src/workflow.cpp
    src/asr_bcd.cpp
    src/asr_esp.cpp
    src/callback_esp_reader.cpp
    src/snapshot_reader.cpp
    src/snapshot_metadata.cpp
    src/snapshot_plan.cpp
    src/tsumugi_snapshot.cpp
    src/online_tsumugi_backup.cpp
    src/diff_area_monitor.cpp
    src/windows_diff_area_observer.cpp
    src/esp_native_acquisition.cpp
    src/esp_native_ntfs.cpp
    src/esp_source_observation.cpp
    src/esp_captured_bcd.cpp
    src/esp_loaded_bcd.cpp
    src/esp_file_ledger.cpp
    src/esp_native_files.cpp
    src/esp_winre_registration.cpp
    src/esp_bcd_tree.cpp
    src/windows_backend.cpp
)

add_library(ytec::vss_requester ALIAS VssRequester)

target_include_directories(
  VssRequester
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(
  VssRequester
  PUBLIC
    ytec::clone_core
    ytec::image_format
  PRIVATE
    ytec::boot_repair
    Ole32
    OleAut32
    VssApi
)

target_compile_definitions(VssRequester PRIVATE YTEC_VSS_ESP_CLONE_SOURCE)
ytec_configure_target(VssRequester)

# Legacy dcimg VSS bridge retained for regression tests only. Current Windows
# and PE products link ytec::vss_requester, never this target.
add_library(
  LegacyVssImage
  STATIC
    src/snapshot_image.cpp
    src/snapshot_copy.cpp
    src/online_backup.cpp
)

add_library(ytec::legacy_vss_image ALIAS LegacyVssImage)

target_include_directories(
  LegacyVssImage
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(
  LegacyVssImage
  PUBLIC
    ytec::legacy_image_format
    ytec::vss_requester
)

ytec_configure_target(LegacyVssImage)
