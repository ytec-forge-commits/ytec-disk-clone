#pragma once

#include "ytec/clonecore/block_device.h"

#include <cstddef>
#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ytec::vssrequester {

// Bounded values from one ESP acquisition and the requester's VSS set.
// A separate Recovery ReAgent.xml has its own optional length and digest.
struct EspNtfsEvidence final {
  struct File final {
    std::uint64_t length{};
    std::array<std::byte, 32> sha256{};
    bool operator==(const File&) const = default;
  };
  std::array<File, 3> files{};  // ReAgent.xml, Winre.wim, boot.sdi.
  std::array<std::byte, 16> disk_id{}, esp_partition_id{},
      windows_partition_id{}, recovery_partition_id{};
  std::array<wchar_t, 39> recovery_loader_id{};
  std::array<wchar_t, 32> recovery_directory{};
  std::optional<File> recovery_xml;
  bool operator==(const EspNtfsEvidence&) const = default;
};

// A byte reader for one already-verified, exclusively moved ESP image. This
// does not establish ASR, source-disk or VSS authority; the owning requester
// must verify those separately before a product callback may use this route.
// The backend retains the strong callback lease. The reader must fail after
// that lease ends, including if a caller retains the reader itself.
// A backend-owned epoch guard is required and runs before and after each read.
// A failed or throwing guard revokes this reader permanently. A caller-supplied
// guard alone does not establish acquisition or product copy authority.
[[nodiscard]] clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_callback_esp_reader(std::vector<std::byte>&& retained_bytes,
    std::uint32_t logical_sector_size, std::weak_ptr<char> callback_lease,
    std::uint32_t owner_thread_id,
    std::function<clonecore::Status()> revalidate_epoch);

// One callback-scoped pair from the same retained acquisition. The BCD bytes
// are immutable through this interface. This value is not ASR or target-write
// authority: the owning requester must bind physical ESP identity and the
// same-set NTFS evidence separately, and consumers must revalidate the epoch.
class CallbackEspDelivery;
using CallbackEspDeliveryFactory =
    std::function<clonecore::Result<CallbackEspDelivery>()>;

class CallbackEspDelivery final {
 public:
  CallbackEspDelivery(CallbackEspDelivery&&) noexcept = default;
  CallbackEspDelivery& operator=(CallbackEspDelivery&&) noexcept = default;
  CallbackEspDelivery(const CallbackEspDelivery&) = delete;
  CallbackEspDelivery& operator=(const CallbackEspDelivery&) = delete;

  [[nodiscard]] const std::wstring& snapshot_set_id() const noexcept {
    return snapshot_set_id_;
  }
  [[nodiscard]] const clonecore::ISourceDiskReader& esp_reader() const noexcept {
    return *esp_;
  }
  [[nodiscard]] std::span<const std::byte> retained_bcd() const noexcept {
    return bcd_;
  }
  [[nodiscard]] bool locked_log_uncompared() const noexcept {
    return locked_log_uncompared_;
  }

 private:
  friend clonecore::Result<CallbackEspDeliveryFactory>
  make_callback_esp_delivery(std::wstring snapshot_set_id,
      std::vector<std::byte>&& retained_esp,
      std::vector<std::byte>&& retained_bcd,
      std::uint32_t logical_sector_size, std::weak_ptr<char> callback_lease,
      std::uint32_t owner_thread_id,
      std::function<clonecore::Status()> revalidate_epoch,
      bool locked_log_uncompared);
  CallbackEspDelivery(std::wstring snapshot_set_id,
      std::unique_ptr<clonecore::ISourceDiskReader> esp,
      std::vector<std::byte> bcd, bool locked_log_uncompared) noexcept;
  std::wstring snapshot_set_id_;
  std::unique_ptr<clonecore::ISourceDiskReader> esp_;
  std::vector<std::byte> bcd_;
  bool locked_log_uncompared_{};
};

// The copyable factory shares a one-use state; only the owning thread and a
// live callback lease may consume it. Epoch guards run before and after the
// reader is assembled. A failed guard, exception or second call never releases
// a partial ESP/BCD pair. A wrong-thread call does not consume owner access.
[[nodiscard]] clonecore::Result<CallbackEspDeliveryFactory>
make_callback_esp_delivery(std::wstring snapshot_set_id,
    std::vector<std::byte>&& retained_esp,
    std::vector<std::byte>&& retained_bcd,
    std::uint32_t logical_sector_size, std::weak_ptr<char> callback_lease,
    std::uint32_t owner_thread_id,
    std::function<clonecore::Status()> revalidate_epoch,
    bool locked_log_uncompared = false);

}  // namespace ytec::vssrequester
