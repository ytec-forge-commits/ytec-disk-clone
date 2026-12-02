#pragma once

#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error ESP source observation belongs to the isolated VSS diagnostic target
#endif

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
