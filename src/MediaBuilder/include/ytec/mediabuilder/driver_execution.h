#pragma once
#include "ytec/mediabuilder/driver_selection.h"
#include <memory>

namespace ytec::mediabuilder {

// A native session must bind the product-owned mounted WIM and hold all
// selected source packages/DISM read-only against replacement while alive.
// Revalidation repeats the mounted-image binding and current trust/content
// checks immediately before each command. It never authorizes an online OS.
class IDriverInjectionSession {
 public:
  virtual ~IDriverInjectionSession() = default;
  [[nodiscard]] virtual clonecore::Status revalidate_before_command(
      const DriverInjectionPlan&, std::size_t index) = 0;
  [[nodiscard]] virtual clonecore::Result<std::uint32_t> add_driver(
      const DriverInjectionCommand&) = 0;
  [[nodiscard]] virtual clonecore::Status finish()=0;
};
class IDriverInjectionPlatform {
 public:
  virtual ~IDriverInjectionPlatform() = default;
  [[nodiscard]] virtual clonecore::Result<std::unique_ptr<IDriverInjectionSession>>
  open_verified_session(const DriverInjectionPlan&) = 0;
};
// External boundary owned for the full session. Production binds concrete
// owned-WIM identity and native input leases here. Launch may return only
// before process creation or after confirmed process termination.
class IDriverInjectionExecutionContext {
 public:
  virtual ~IDriverInjectionExecutionContext()=default;
  [[nodiscard]] virtual clonecore::Status revalidate()=0;
  [[nodiscard]] virtual clonecore::Result<std::uint32_t> launch(
      const DriverInjectionCommand&)=0;
  [[nodiscard]] virtual clonecore::Status finish()=0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IDriverInjectionSession>>
make_ordered_driver_injection_session(const DriverInjectionPlan&,
    std::unique_ptr<IDriverInjectionExecutionContext>);
class OwnedMediaWim;
// One native session only. Its caller must mount the sealed owned working WIM
// first. On ordinary failure discard only after a successful hold release;
// unknown native state blocks unmount until parent process exit and inspection.
// This factory never authorizes an online
// OS, legacy path-only mounts, arbitrary runners, or unchecked source evidence.
[[nodiscard]] clonecore::Result<std::unique_ptr<IDriverInjectionPlatform>>
make_windows_driver_injection_platform(const AdkCandidateReport&,
    std::shared_ptr<OwnedMediaWim>);
struct DriverInjectionExecutionReport final {
  std::size_t completed_commands{};
};
// Caller owns the WIM transaction: any failure prevents media publication.
// Discard only after release succeeds; unknown SDK state requires process exit
// and exact-mount inspection. Success also requires confirmed SDK shutdown,
// but does not prove WIM commit or final media validity.
[[nodiscard]] clonecore::Result<DriverInjectionExecutionReport>
execute_driver_injection(const DriverInjectionPlan&, IDriverInjectionPlatform&);

}  // namespace ytec::mediabuilder
