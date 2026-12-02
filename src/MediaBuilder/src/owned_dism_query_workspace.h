#pragma once
#include "ytec/mediabuilder/owned_media_wim.h"
namespace ytec::mediabuilder::detail {
// A new native-issued journal for each confirmed SDK initialization.
// Prior query journals are never adopted, overwritten or deleted.
class OwnedDismQueryWorkspace final {
 public:
  ~OwnedDismQueryWorkspace();
  [[nodiscard]] const std::filesystem::path& scratch_path() const;
  [[nodiscard]] const std::filesystem::path& log_path() const;
  [[nodiscard]] clonecore::Status revalidate() const;
 private:
  class State;
  explicit OwnedDismQueryWorkspace(std::unique_ptr<State>);
  std::unique_ptr<State> state_;
  friend clonecore::Result<std::unique_ptr<OwnedDismQueryWorkspace>>
      create_owned_dism_query_workspace(std::shared_ptr<OwnedMediaWim>);
};
[[nodiscard]] clonecore::Result<std::unique_ptr<OwnedDismQueryWorkspace>>
create_owned_dism_query_workspace(std::shared_ptr<OwnedMediaWim>);
}
