#pragma once

#include "ytec/mediabuilder/driver_selection.h"
#include <memory>

namespace ytec::mediabuilder {

struct DriverSourceTreeFingerprint final {
  std::string sha256;
  std::uint64_t total_bytes{};
  std::size_t file_count{};
};

// Keeps existing regular files read-only and denies deletion/rename of their
// directories and ancestors. Directory membership is rechecked, not frozen:
// newly added files invalidate revalidation. This is not a trust or WIM proof.
class IDriverSourceTreeLease {
 public:
  virtual ~IDriverSourceTreeLease() = default;
  [[nodiscard]] virtual const DriverSourceTreeFingerprint& fingerprint() const = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IDriverSourceTreeLease>>
hold_driver_source_tree(const std::filesystem::path& root);
// The exact dismapi.dll must already exist, be held read-only/no-delete, and
// be Microsoft-trusted before the caller can load code from this tree.
[[nodiscard]] clonecore::Result<std::unique_ptr<IDriverSourceTreeLease>>
hold_signed_dism_api_runtime_tree(const std::filesystem::path& dism_path);

// Holds selected packages and the DISM directory before repeating the native
// architecture/catalog/PnP/trust checks. The ordinary mount-directory check in
// the plan verifier does not prove product ownership or a mounted offline WIM.
class IDriverInjectionSourceLease {
 public:
  virtual ~IDriverInjectionSourceLease() = default;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IDriverInjectionSourceLease>>
hold_driver_injection_sources(const DriverInjectionPlan& plan);

}  // namespace ytec::mediabuilder
