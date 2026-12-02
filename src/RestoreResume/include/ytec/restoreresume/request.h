#pragma once

#include "ytec/imageformat/tsumugi_physical_restore.h"

#include <functional>

namespace ytec::restoreresume {

struct DirectImageRestoreRequest final {
  imageformat::TsumugiImageVerifyRequest image;
  imageformat::Sha256Digest expected_image_global_hash{};
  imageformat::Sha256Digest expected_source_state_hash{};
  clonecore::StableDiskIdentity expected_target;
  imageformat::Sha256Digest expected_target_layout_hash{};
  std::optional<imageformat::
      TsumugiPhysicalIndividualPartitionRestoreSelection>
      individual_partition;
  clonecore::TargetConfirmation confirmation;
  bool administrator{};
  clonecore::DiskOperationCallbacks callbacks;
};

// This dependency must resolve the protected boot medium by stable identity in the
// current product session. A false result means the resolver positively proved the
// selected target is not that medium; uncertainty is returned as failure.
using ActiveRescueMediaTargetQuery = std::function<clonecore::Result<bool>(
    const clonecore::StableDiskIdentity&,
    const clonecore::TargetConfirmation&)>;

struct DirectImageRestoreDependencies final {
  ActiveRescueMediaTargetQuery is_active_rescue_media;
  imageformat::TsumugiPhysicalRestoreDependencies physical;
  // False for the current physical factory: it cannot reopen the exact same
  // randomly generated incomplete GPT/MBR transaction after process restart.
  // The Resume controller refuses all transfer I/O while this remains false.
  bool persistent_exact_resume_capable{};
  // Native metadata publication after verified/offline completion, before
  // checkpoint disposal. Non-OS adapters have no partition cache to publish.
  std::function<clonecore::Status(const DirectImageRestoreRequest&)> publish_verified_final_layout;
};

}  // namespace ytec::restoreresume
