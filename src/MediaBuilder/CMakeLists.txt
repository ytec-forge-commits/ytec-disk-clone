add_library(
  MediaBuilder
  STATIC
    src/adk_detection.cpp
    src/efi_boot_file.cpp
    src/driver_selection.cpp
    src/driver_execution.cpp
    src/windows_driver_execution.cpp
    src/owned_driver_process.cpp
    src/owned_dism_query_workspace.cpp
    src/owned_media_wim.cpp
    src/windows_wim_mount_inspector.cpp
    src/windows_adk_environment.cpp
    src/windows_driver_inventory.cpp
)

target_include_directories(
  MediaBuilder
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# The SDK header is build-time only; Microsoft DLLs remain in the installed
# ADK and are resolved/verified at runtime, never copied to the product.
find_path(YTEC_DISM_SDK_INCLUDE_DIR dismapi.h
  PATHS "C:/Program Files (x86)/Windows Kits/10/Assessment and Deployment Kit/Deployment Tools/SDKs/DismApi/Include"
        "C:/Program Files/Windows Kits/10/Assessment and Deployment Kit/Deployment Tools/SDKs/DismApi/Include")
if(YTEC_DISM_SDK_INCLUDE_DIR)
  target_include_directories(MediaBuilder PRIVATE "${YTEC_DISM_SDK_INCLUDE_DIR}")
  target_compile_definitions(MediaBuilder PRIVATE YTEC_HAVE_DISM_SDK=1)
else()
  target_compile_definitions(MediaBuilder PRIVATE YTEC_HAVE_DISM_SDK=0)
  message(STATUS "ADK DISM SDK absent: native WIM mount inspector unavailable in this build")
endif()

target_link_libraries(
  MediaBuilder
  PUBLIC
    ytec::clone_core
  PRIVATE
    ytec::boot_repair
    ytec::image_format
    Advapi32
    bcrypt
    Msi
    setupapi
    Version
)

ytec_configure_target(MediaBuilder)
add_library(ytec::media_builder ALIAS MediaBuilder)

add_executable(
  ytec-winpe-environment
  src/adk_diagnostic_main.cpp
)

target_link_libraries(
  ytec-winpe-environment
  PRIVATE
    ytec::media_builder
)

ytec_configure_target(ytec-winpe-environment)

add_library(ytec-rescue-wim-bridge SHARED src/rescue_wim_bridge.cpp)
target_include_directories(ytec-rescue-wim-bridge PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(_rescue_pins "${CMAKE_CURRENT_BINARY_DIR}/rescue_payload_pins.h")
add_custom_command(OUTPUT "${_rescue_pins}"
  COMMAND ${CMAKE_COMMAND} "-DPIN_ROOT=${PROJECT_SOURCE_DIR}"
    "-DPIN_CLI=$<TARGET_FILE:ytec-winpe-app>" "-DPIN_GUI=$<TARGET_FILE:ytec-winpe-gui>"
    "-DPIN_OUTPUT=${_rescue_pins}" -P "${PROJECT_SOURCE_DIR}/cmake/GenerateRescuePayloadPins.cmake"
  DEPENDS ytec-winpe-app ytec-winpe-gui
    "${PROJECT_SOURCE_DIR}/cmake/GenerateRescuePayloadPins.cmake"
    "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/NOTICE"
    "${PROJECT_SOURCE_DIR}/THIRD-PARTY-NOTICES.txt" "${PROJECT_SOURCE_DIR}/SBOM.spdx.json"
    "${PROJECT_SOURCE_DIR}/licenses/README.md" "${PROJECT_SOURCE_DIR}/licenses/LINE-Seed-JP-OFL-1.1.txt"
    "${PROJECT_SOURCE_DIR}/licenses/Zstandard-BSD-3-Clause.txt" "${PROJECT_SOURCE_DIR}/licenses/Argon2-Apache-2.0.txt"
  VERBATIM)
target_sources(ytec-rescue-wim-bridge PRIVATE "${_rescue_pins}")
target_include_directories(ytec-rescue-wim-bridge PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(ytec-rescue-wim-bridge PRIVATE YTEC_RESCUE_BRIDGE_EXPORTS=1)
target_link_libraries(ytec-rescue-wim-bridge PRIVATE ytec::media_builder ytec::image_format Ole32)
ytec_configure_target(ytec-rescue-wim-bridge)
