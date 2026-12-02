#pragma once

#include "ytec/restoreresume/request.h"

#include <functional>

namespace ytec::winpeapp {

// Immutable, directly reviewed selection in the current WinPE session. It
// contains no reservation/job identifier and cannot defer execution to a
// later boot.
using restoreresume::DirectImageRestoreRequest;

struct DirectImageRestoreReport final {
  imageformat::TsumugiPhysicalRestoreReport physical;
  bool active_rescue_media_checked{};
  bool direct_execution_only{};
};

using restoreresume::ActiveRescueMediaTargetQuery;
using restoreresume::DirectImageRestoreDependencies;

[[nodiscard]] clonecore::Result<imageformat::Sha256Digest>
hash_direct_image_restore_target_layout(
    const diskmodel::DiskInfo& target);

// Exact/rescue whole-disk restore, exact existing-partition placement, and a
// new GPT/MBR partition in reviewed unallocated space are supported. Shrink
// placement remains fail-closed. Both a successful and a failed destructive
// attempt leave the target offline.
[[nodiscard]] clonecore::Result<DirectImageRestoreReport>
execute_direct_image_restore(
    const DirectImageRestoreRequest& request,
    const DirectImageRestoreDependencies& dependencies);

// Builds the audited Windows/WinPE physical-I/O dependencies. The active
// rescue-media resolver remains mandatory and is supplied by the PE bootstrap
// once it has bound the currently booted Y-TEC medium to a stable identity.
[[nodiscard]] DirectImageRestoreDependencies
make_direct_image_restore_windows_dependencies(
    ActiveRescueMediaTargetQuery active_rescue_media_query);

[[nodiscard]] clonecore::Result<DirectImageRestoreReport>
execute_direct_image_restore_with_windows_apis(
    const DirectImageRestoreRequest& request,
    ActiveRescueMediaTargetQuery active_rescue_media_query);

}  // namespace ytec::winpeapp
