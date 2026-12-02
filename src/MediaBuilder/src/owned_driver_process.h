#pragma once
#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/mediabuilder/owned_media_wim.h"
namespace ytec::mediabuilder::detail {
// Internal preparation data only: this API cannot launch a process. The native
// session consumes a newly prepared spec while retaining the concrete owner.
struct OwnedDriverLaunchSpec final {
  DriverInjectionCommand command;
  std::vector<wchar_t> environment;
  std::filesystem::path working_directory,log_path,scratch_path;
};
class OwnedDriverProcessWorkspace final {
 public:
  ~OwnedDriverProcessWorkspace();
  OwnedDriverProcessWorkspace(const OwnedDriverProcessWorkspace&)=delete;
  OwnedDriverProcessWorkspace& operator=(const OwnedDriverProcessWorkspace&)=delete;
  [[nodiscard]] clonecore::Result<OwnedDriverLaunchSpec> launch_spec(std::size_t) const;
 private:
  class State;
  explicit OwnedDriverProcessWorkspace(std::unique_ptr<State>);
  std::unique_ptr<State> state_;
  friend clonecore::Result<std::unique_ptr<OwnedDriverProcessWorkspace>> create_owned_driver_process_workspace(
      std::shared_ptr<OwnedMediaWim>,const DriverInjectionPlan&);
};
[[nodiscard]] clonecore::Result<std::unique_ptr<OwnedDriverProcessWorkspace>> create_owned_driver_process_workspace(
    std::shared_ptr<OwnedMediaWim>,const DriverInjectionPlan&);
}
