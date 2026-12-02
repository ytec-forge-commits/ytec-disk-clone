#pragma once
#include "ytec/mediabuilder/adk_detection.h"
#include <array>

namespace ytec::mediabuilder {
struct StagedMediaWimSeal final {
  std::uint64_t bytes{};
  std::array<std::byte,32U> sha256{};
};
struct MountedMediaWimObservation final {
  std::filesystem::path mount_path;
  std::filesystem::path image_file_path;
  std::uint32_t image_index{};
  bool read_write{};
  bool ready{};
};
struct RescueWimImageObservation final {
  std::uint32_t image_index{};
  std::uint32_t architecture{};
  std::uint32_t major_version{};
  std::uint32_t build{};
  std::uint64_t image_bytes{};
  std::wstring installation_type;
};
class IWimMountInspector {
 public:
  virtual ~IWimMountInspector()=default;
  [[nodiscard]] virtual clonecore::Result<std::vector<MountedMediaWimObservation>> inspect()=0;
  [[nodiscard]] virtual clonecore::Status close()=0;
  // Fixed native operations only: installed ADK inputs and the fresh concrete
  // owner are revalidated internally. No path, index, flags or runner enters.
  [[nodiscard]] virtual clonecore::Status mount_owned_rescue_wim(){
    return clonecore::Status::failure({.code=clonecore::ErrorCode::unsupported_platform,
        .native_code=ERROR_NOT_SUPPORTED,.operation=L"所有WIMのマウント",.message=L"実WIMのマウント経路がありません"});
  }
  // Reidentify the exact writable mount before releasing working holds and
  // committing. Failure after a native write attempt quarantines the owner.
  [[nodiscard]] virtual clonecore::Status commit_owned_rescue_wim(){
    return clonecore::Status::failure({.code=clonecore::ErrorCode::unsupported_platform,
        .native_code=ERROR_NOT_SUPPORTED,.operation=L"所有WIMの保存",.message=L"実WIMの保存経路がありません"});
  }
  [[nodiscard]] virtual clonecore::Status discard_owned_rescue_wim(){
    return clonecore::Status::failure({.code=clonecore::ErrorCode::unsupported_platform,
        .native_code=ERROR_NOT_SUPPORTED,.operation=L"所有WIMの破棄",.message=L"実WIMの破棄経路がありません"});
  }
  [[nodiscard]] virtual clonecore::Status add_owned_japanese_font(){
    return clonecore::Status::failure({.code=clonecore::ErrorCode::unsupported_platform,
        .native_code=ERROR_NOT_SUPPORTED,.operation=L"所有WIMの日本語フォント",.message=L"フォントの追加経路がありません"});
  }
  // Only the native adapter can inspect its concretely owned, sealed WIM.
  // No caller path or architecture/trust flag is accepted.
  [[nodiscard]] virtual clonecore::Result<RescueWimImageObservation> inspect_owned_rescue_wim(){
    return clonecore::Result<RescueWimImageObservation>::failure({.code=clonecore::ErrorCode::unsupported_platform,
        .native_code=ERROR_NOT_SUPPORTED,.operation=L"所有WIMの形式照会",.message=L"この照会経路では実WIM形式を確認できません"});
  }
};
// Only the native CreateDirectory-exclusive factory below can create an owner.
// The caller must derive the seal from its freshly verified ADK base WinPE WIM.
// Capture runs before mounting, while the media builder is quiescent.
// This owns the working object, not the original ADK input or final media.
class OwnedWimServicingLease;
class ReadOnlyMediaWimLease;
class OwnedMediaWim final : public std::enable_shared_from_this<OwnedMediaWim> {
 public:
  ~OwnedMediaWim();
  OwnedMediaWim(const OwnedMediaWim&)=delete;
  OwnedMediaWim& operator=(const OwnedMediaWim&)=delete;
  [[nodiscard]] const std::filesystem::path& root() const;
  [[nodiscard]] std::filesystem::path mount_path() const;
  [[nodiscard]] std::filesystem::path wim_path() const;
  [[nodiscard]] clonecore::Status capture_staged_wim(const StagedMediaWimSeal&);
  [[nodiscard]] clonecore::Status revalidate_mounted_wim(IWimMountInspector&);
  [[nodiscard]] clonecore::Result<std::unique_ptr<OwnedWimServicingLease>> reserve_servicing();
  // One-way fail-stop latch. Unknown native API state requires parent process
  // exit; no caller can clear it or unmount through the normal release API.
  void quarantine_binding_until_process_exit();
  // Close working-WIM/mount holds before the caller's commit/discard. Root
  // ownership remains held; this terminal binding cannot be sealed again.
  [[nodiscard]] clonecore::Status release_staged_wim_for_unmount();
  // Acquire once after releasing servicing holds and completing unmount.
  // Excludes existing/new writers and replacement throughout ISO/USB reads.
  // This is a byte/identity hold, not evidence of successful commit or boot.
  [[nodiscard]] clonecore::Result<std::unique_ptr<ReadOnlyMediaWimLease>>
  hold_quiescent_wim_for_reading();
  [[nodiscard]] clonecore::Status revalidate_source_wim();
  [[nodiscard]] clonecore::Result<StagedMediaWimSeal> source_wim_seal() const;
  // Read-only metadata; returned flags do not authorize native servicing.
  [[nodiscard]] clonecore::Result<AdkCandidateReport> installed_adk_report() const;
  [[nodiscard]] clonecore::Status revalidate_installed_adk_inputs();
 private:
  class State;
  explicit OwnedMediaWim(std::unique_ptr<State>);
  void end_servicing();
  std::unique_ptr<State> state_;
  friend class OwnedWimServicingLease;
  friend clonecore::Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_work_area(const std::filesystem::path&);
  friend clonecore::Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_from_source(
      const std::filesystem::path&,const std::filesystem::path&);
  friend clonecore::Result<std::shared_ptr<OwnedMediaWim>> create_owned_media_wim_from_installed_adk(
      const std::filesystem::path&,const std::filesystem::path&);
};
class ReadOnlyMediaWimLease final {
 public:
  ~ReadOnlyMediaWimLease();
  ReadOnlyMediaWimLease(const ReadOnlyMediaWimLease&)=delete;
  ReadOnlyMediaWimLease& operator=(const ReadOnlyMediaWimLease&)=delete;
  [[nodiscard]] const std::filesystem::path& wim_path() const;
  [[nodiscard]] const StagedMediaWimSeal& seal() const;
  [[nodiscard]] clonecore::Status revalidate();
 private:
  class State;
  explicit ReadOnlyMediaWimLease(std::unique_ptr<State>);
  std::unique_ptr<State> state_;
  friend class OwnedMediaWim;
};
// A private native-issued token owns the binding for the whole session. There
// is no public early-unlock method; the owning session ends it by destruction.
class OwnedWimServicingLease final {
 public:
  ~OwnedWimServicingLease();
  OwnedWimServicingLease(const OwnedWimServicingLease&)=delete;
  OwnedWimServicingLease& operator=(const OwnedWimServicingLease&)=delete;
 private:
  explicit OwnedWimServicingLease(std::shared_ptr<OwnedMediaWim>);
  std::shared_ptr<OwnedMediaWim> owner_;
  friend class OwnedMediaWim;
};
[[nodiscard]] clonecore::Result<std::shared_ptr<OwnedMediaWim>>
create_owned_media_wim_work_area(const std::filesystem::path& new_root);

// Local byte staging only, not ADK/signature/format/mount authorization.
// Holds the ordinary single-link source and ancestors read-only, creates
// only a fresh root, copies/flushes/read-verifies and seals its working WIM.
// Original input holds survive servicing release and the media reader.
// Failed fresh output is retained; nothing is adopted or overwritten.
[[nodiscard]] clonecore::Result<std::shared_ptr<OwnedMediaWim>>
create_owned_media_wim_from_source(const std::filesystem::path& new_root,
    const std::filesystem::path& source_wim);

// No caller-supplied report/verifier/trust flag. Reinspect the actual local
// installed amd64 ADK using the native environment; hold its DISM/runtime,
// media/font/tool trees and scripts together with the original WIM and owner.
// This prepares byte inputs, never mounts/services images or publishes media.
[[nodiscard]] clonecore::Result<std::shared_ptr<OwnedMediaWim>>
create_owned_media_wim_from_installed_adk(const std::filesystem::path& new_root,
    const std::filesystem::path& installed_adk_root);

// Loads only the Microsoft-signed installed ADK DISM API, with its existing
// files held and DLL search limited to that directory and Windows System32.
// Uses an explicit caller-owned log/scratch directory. Requires elevation;
// never requests UAC, mounts images, services WIMs or cleans global mountpoints.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWimMountInspector>>
make_windows_wim_mount_inspector(const AdkCandidateReport&,
    std::shared_ptr<OwnedMediaWim> owned_work_area);
}  // namespace ytec::mediabuilder
