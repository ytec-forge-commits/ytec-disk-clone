add_library(
  UiSupport
  STATIC
    src/branding.cpp
    src/error_presentation.cpp
    src/private_fonts.cpp
)

add_library(ytec::ui_support ALIAS UiSupport)

target_include_directories(
  UiSupport
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(
  UiSupport
  PUBLIC
    ytec::clone_core
  PRIVATE
    gdi32
)

ytec_configure_target(UiSupport)

set(
  YTEC_LINE_SEED_FONT_RESOURCE
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/line_seed_fonts.rc"
  PARENT_SCOPE
)

set(
  YTEC_BRAND_RESOURCE
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/brand_assets.rc"
  PARENT_SCOPE
)

set(_ytec_brand_dependencies)
foreach(_asset IN ITEMS brand-mark drive-hdd drive-sata-ssd drive-nvme-ssd
    menu-clone menu-create-image menu-restore-image menu-boot-repair
    menu-rescue-media menu-diagnostics)
  list(APPEND _ytec_brand_dependencies
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/brand/${_asset}.bgra")
endforeach()
set(YTEC_BRAND_DEPENDENCIES "${_ytec_brand_dependencies}" PARENT_SCOPE)
