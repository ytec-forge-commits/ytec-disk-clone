#pragma once

#include "ytec/vssrequester/asr_esp.h"
#include "ytec/vssrequester/workflow.h"

#include <span>
#include <string_view>

namespace ytec::vssrequester::detail {
// Call only with fields already verified against the owning VSS operation.
[[nodiscard]] clonecore::Result<AsrEspFileSet> describe_latched_asr_esp(
    std::wstring_view snapshot_set, std::span<const SnapshotMapping> mappings,
    std::span<const AsrBcdMetadata> metadata,
    std::span<const AsrWriterObservation> after_prepare,
    std::span<const AsrWriterObservation> after_snapshot);
}
