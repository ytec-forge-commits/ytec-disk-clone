#pragma once

#include "esp_capture_build.h"

#include "esp_source_topology.h"
#include "ytec/vssrequester/workflow.h"

#include <string_view>
#include <vector>

namespace ytec::vssrequester::detail {
struct EspSourceObservation final {
  EspVolume esp;
  GUID disk_id{};
  std::uint64_t disk_length{};
  DWORD logical_sector{};
  std::vector<EspVolume> volumes;
  std::vector<EspPartition> layout;
  DWORD volume_serial{};
  bool operator==(const EspSourceObservation&) const noexcept = default;
};

[[nodiscard]] clonecore::Result<EspSourceObservation> observe_esp_source(
    std::wstring_view asr_volume, std::span<const SnapshotMapping> mappings);
}
