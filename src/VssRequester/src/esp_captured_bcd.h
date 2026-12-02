#pragma once

#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error ESP capture diagnostic only
#endif

#include "ytec/clonecore/fat32_snapshot.h"

namespace ytec::vssrequester::detail {

// Accepts the single Windows BCD file from the validated FAT inventory.
// Storage and extraction scratch use the caller's BCD memory resource.
class EspCapturedBcd final {
 public:
  explicit EspCapturedBcd(std::pmr::memory_resource& memory);
  EspCapturedBcd(const EspCapturedBcd&) = delete;
  EspCapturedBcd& operator=(const EspCapturedBcd&) = delete;

  [[nodiscard]] bool observe(const clonecore::Fat32SnapshotNodeView& entry,
      std::span<const std::byte> held_esp, clonecore::Fat32SnapshotCheckpoint checkpoint,
      void* context);
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept;

 private:
  std::pmr::vector<std::byte> bcd_;
  bool seen_{};
  bool ready_{};
};
}
