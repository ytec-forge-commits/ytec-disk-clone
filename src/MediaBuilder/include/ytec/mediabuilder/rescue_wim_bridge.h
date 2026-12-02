#pragma once
#include <cstdint>
#ifdef YTEC_RESCUE_BRIDGE_EXPORTS
#define YTEC_RESCUE_BRIDGE_API __declspec(dllexport)
#else
#define YTEC_RESCUE_BRIDGE_API __declspec(dllimport)
#endif

// Resident, synchronous, versioned ABI. Strings are copied/bounded before any
// output is created. intent: 0=no drivers, 1=current PC, 2=manufacturer, 3=both.
// A selected intent requires nonempty explicit IDs; it cannot become baseline.
struct YTecRescueWimRequestV1 final {
  std::uint32_t struct_bytes{},abi_version{1U},driver_intent{},reserved{};
  const wchar_t* new_root{};
  const wchar_t* installed_adk_root{};
  const wchar_t* product_package_root{};
  const wchar_t* manufacturer_root{};
  const char* selected_ids{}; // LF-delimited ASCII; bytes excludes final NUL.
  std::uint32_t selected_ids_bytes{},reserved2{};
};
struct YTecRescueWimResultV1 final {
  std::uint32_t struct_bytes{},abi_version{1U},completed_drivers{},reserved{};
  std::uint64_t wim_bytes{};
  char wim_sha256[65]{};
  char media_id[37]{};
};
// v2 preserves the v1 ABI and adds a fixed boot profile and optional existing
// media GUID for an already-authorized USB refresh. Neither supplies trust.
struct YTecRescueWimRequestV2 final {
  std::uint32_t struct_bytes{},abi_version{2U},driver_intent{},reserved{};
  const wchar_t* new_root{};
  const wchar_t* installed_adk_root{};
  const wchar_t* product_package_root{};
  const wchar_t* manufacturer_root{};
  const char* selected_ids{};
  std::uint32_t selected_ids_bytes{},reserved2{};
  std::uint32_t boot_profile{},reserved3{}; // 0=2011 CA, 1=2023 CA.
  const char* media_id{}; // null generates a new ID; otherwise exact ASCII GUID.
};
extern "C" {
// Creates only a new owned root and performs the fixed WIM recipe. Success
// retains original inputs and the committed WIM in the opaque resident handle.
YTEC_RESCUE_BRIDGE_API std::uint32_t __stdcall YTecCreateRescueWimV1(
    const YTecRescueWimRequestV1*,std::uint64_t* retained_handle) noexcept;
YTEC_RESCUE_BRIDGE_API std::uint32_t __stdcall YTecCreateRescueWimV2(
    const YTecRescueWimRequestV2*,std::uint64_t* retained_handle) noexcept;
YTEC_RESCUE_BRIDGE_API std::uint32_t __stdcall YTecQueryRescueWimV1(
    std::uint64_t retained_handle,YTecRescueWimResultV1*) noexcept;
// Release only after all synchronous ISO/USB consumers have completed.
YTEC_RESCUE_BRIDGE_API std::uint32_t __stdcall YTecCloseRescueWimV1(
    std::uint64_t retained_handle) noexcept;
}
