#include "ytec/vssrequester/callback_esp_reader.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <new>
#include <utility>

namespace ytec::vssrequester {
namespace {

constexpr std::size_t kMaxEspBytes = 1U << 30;
constexpr std::size_t kMaxReadBytes = 16U << 20;
constexpr std::size_t kMaxBcdBytes = 16U << 20;

clonecore::Error reader_error(clonecore::ErrorCode code, DWORD native,
    std::wstring_view operation, std::wstring_view message) {
  return {code, native, std::wstring(operation), std::wstring(message)};
}

class CallbackEspReader final : public clonecore::ISourceDiskReader {
 public:
  CallbackEspReader(std::vector<std::byte> bytes, std::uint32_t sector,
      std::weak_ptr<char> lease, std::uint32_t thread,
      std::function<clonecore::Status()> epoch) noexcept
      : bytes_(std::move(bytes)), sector_(sector), lease_(std::move(lease)),
        thread_(thread), epoch_(std::move(epoch)) {}

  [[nodiscard]] std::uint64_t size_bytes() const noexcept override {
    return bytes_.size();
  }

  [[nodiscard]] std::uint32_t logical_sector_size() const noexcept override {
    return sector_;
  }

  [[nodiscard]] clonecore::Result<std::vector<std::byte>> read(
      std::uint64_t offset, std::size_t length) const override {
    using R = clonecore::Result<std::vector<std::byte>>;
    // This reader may outlive its owner, but an expired lease must be checked
    // before any retained buffer access. It never renews an expired callback.
    const auto active = lease_.lock();
    if (!active || GetCurrentThreadId() != thread_)
      return R::failure(reader_error(clonecore::ErrorCode::access_denied,
          ERROR_INVALID_HANDLE, L"VSS ESP callback lifetime",
          L"保持ESPの所有callback外です。 / Outside the owning ESP callback."));
    if (revoked_)
      return R::failure(reader_error(clonecore::ErrorCode::access_denied,
          ERROR_INVALID_HANDLE, L"VSS ESP epoch revocation",
          L"保持ESPの世代確認は失効済みです。 / Retained ESP epoch was revoked."));
    if (length == 0U || length > kMaxReadBytes ||
        offset > bytes_.size() || length > bytes_.size() - offset)
      return R::failure(reader_error(clonecore::ErrorCode::invalid_argument,
          ERROR_INVALID_PARAMETER, L"VSS ESP retained read range",
          L"保持ESPの読取り範囲が無効です。 / Invalid retained ESP read range."));
    const auto check_epoch = [this]() -> clonecore::Status {
      try {
        auto status = epoch_();
        if (!status) revoked_ = true;
        return status;
      } catch (...) {
        revoked_ = true;
        return clonecore::Status::failure(reader_error(
            clonecore::ErrorCode::verification_failed, ERROR_INVALID_DATA,
            L"VSS ESP epoch guard",
            L"保持ESPの世代確認に失敗しました。 / Retained ESP epoch guard failed."));
      }
    };
    const auto before = check_epoch();
    if (!before) return R::failure(before.error());
    try {
      std::vector<std::byte> result(length);
      std::copy_n(bytes_.data() + static_cast<std::size_t>(offset),
          length, result.data());
      const auto after = check_epoch();
      if (!after) return R::failure(after.error());
      return R::success(std::move(result));
    } catch (const std::bad_alloc&) {
      return R::failure(reader_error(clonecore::ErrorCode::io_failed,
          ERROR_NOT_ENOUGH_MEMORY, L"VSS ESP retained read allocation",
          L"保持ESPの読取り領域を確保できません。 / Retained ESP read allocation failed."));
    }
  }

 private:
  const std::vector<std::byte> bytes_;
  const std::uint32_t sector_;
  const std::weak_ptr<char> lease_;
  const std::uint32_t thread_;
  const std::function<clonecore::Status()> epoch_;
  mutable bool revoked_{};
};

}  // namespace

CallbackEspDelivery::CallbackEspDelivery(std::wstring snapshot_set_id,
    std::unique_ptr<clonecore::ISourceDiskReader> esp,
    std::vector<std::byte> bcd, bool locked_log_uncompared) noexcept
    : snapshot_set_id_(std::move(snapshot_set_id)), esp_(std::move(esp)),
      bcd_(std::move(bcd)), locked_log_uncompared_(locked_log_uncompared) {}

clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>
make_callback_esp_reader(std::vector<std::byte>&& retained_bytes,
    std::uint32_t logical_sector_size, std::weak_ptr<char> callback_lease,
    std::uint32_t owner_thread_id,
    std::function<clonecore::Status()> revalidate_epoch) {
  using R = clonecore::Result<std::unique_ptr<clonecore::ISourceDiskReader>>;
  if (retained_bytes.empty() || retained_bytes.size() > kMaxEspBytes ||
      (logical_sector_size != 512U && logical_sector_size != 4096U) ||
      retained_bytes.size() % logical_sector_size != 0U ||
      owner_thread_id == 0U || GetCurrentThreadId() != owner_thread_id ||
      callback_lease.expired() || !revalidate_epoch)
    return R::failure(reader_error(clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER, L"VSS ESP retained reader admission",
        L"保持ESPのReader条件が無効です。 / Invalid retained ESP reader admission."));
  try {
    std::unique_ptr<clonecore::ISourceDiskReader> reader =
        std::make_unique<CallbackEspReader>(std::move(retained_bytes),
            logical_sector_size, std::move(callback_lease), owner_thread_id,
            std::move(revalidate_epoch));
    return R::success(std::move(reader));
  } catch (const std::bad_alloc&) {
    return R::failure(reader_error(clonecore::ErrorCode::io_failed,
        ERROR_NOT_ENOUGH_MEMORY, L"VSS ESP retained reader allocation",
        L"保持ESPのReaderを確保できません。 / Retained ESP reader allocation failed."));
  }
}

clonecore::Result<CallbackEspDeliveryFactory> make_callback_esp_delivery(
    std::wstring snapshot_set_id, std::vector<std::byte>&& retained_esp,
    std::vector<std::byte>&& retained_bcd,
    std::uint32_t logical_sector_size, std::weak_ptr<char> callback_lease,
    std::uint32_t owner_thread_id,
    std::function<clonecore::Status()> revalidate_epoch,
    bool locked_log_uncompared) {
  using R = clonecore::Result<CallbackEspDeliveryFactory>;
  if (snapshot_set_id.empty() || snapshot_set_id.size() > 64U ||
      snapshot_set_id.find(L'\0') != std::wstring::npos ||
      retained_esp.empty() || retained_esp.size() > kMaxEspBytes ||
      (logical_sector_size != 512U && logical_sector_size != 4096U) ||
      retained_esp.size() % logical_sector_size != 0U ||
      retained_bcd.empty() || retained_bcd.size() > kMaxBcdBytes ||
      owner_thread_id == 0U || GetCurrentThreadId() != owner_thread_id ||
      callback_lease.expired() || !revalidate_epoch)
    return R::failure(reader_error(clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER, L"VSS ESP delivery admission",
        L"保持ESPとBCDの受渡し条件が無効です。 / Invalid retained ESP and BCD delivery admission."));
  try {
    struct State final {
      std::wstring set;
      std::vector<std::byte> esp, bcd;
      std::weak_ptr<char> lease;
      std::uint32_t sector{}, thread{};
      std::function<clonecore::Status()> epoch;
      bool locked_log_uncompared{};
      std::atomic_bool consumed{false};
    };
    auto state = std::make_shared<State>();
    state->set = std::move(snapshot_set_id);
    state->esp = std::move(retained_esp);
    state->bcd = std::move(retained_bcd);
    state->lease = std::move(callback_lease);
    state->sector = logical_sector_size;
    state->thread = owner_thread_id;
    state->epoch = std::move(revalidate_epoch);
    state->locked_log_uncompared = locked_log_uncompared;
    CallbackEspDeliveryFactory factory = [state]() ->
        clonecore::Result<CallbackEspDelivery> {
      using D = clonecore::Result<CallbackEspDelivery>;
      if (GetCurrentThreadId() != state->thread || state->lease.expired())
        return D::failure(reader_error(clonecore::ErrorCode::access_denied,
            ERROR_INVALID_HANDLE, L"VSS ESP delivery lifetime",
            L"保持ESPの所有callback外です。 / Outside the owning ESP callback."));
      if (state->consumed.exchange(true))
        return D::failure(reader_error(clonecore::ErrorCode::access_denied,
            ERROR_INVALID_HANDLE, L"VSS ESP delivery reuse",
            L"保持ESPは受渡し済みです。 / Retained ESP was already delivered."));
      const auto check_epoch = [&]() -> clonecore::Status {
        try { return state->epoch(); }
        catch (...) {
          return clonecore::Status::failure(reader_error(
              clonecore::ErrorCode::verification_failed, ERROR_INVALID_DATA,
              L"VSS ESP delivery epoch",
              L"保持ESPの世代確認に失敗しました。 / Retained ESP epoch check failed."));
        }
      };
      const auto before = check_epoch();
      if (!before) return D::failure(before.error());
      try {
        auto reader = make_callback_esp_reader(std::move(state->esp),
            state->sector, state->lease, state->thread, state->epoch);
        if (!reader) return D::failure(reader.error());
        const auto after = check_epoch();
        if (!after) return D::failure(after.error());
        return D::success(CallbackEspDelivery(std::move(state->set),
            reader.take_value(), std::move(state->bcd),
            state->locked_log_uncompared));
      } catch (...) {
        return D::failure(reader_error(clonecore::ErrorCode::verification_failed,
            ERROR_INVALID_DATA, L"VSS ESP delivery",
            L"保持ESPとBCDの受渡しに失敗しました。 / Retained ESP and BCD delivery failed."));
      }
    };
    return R::success(std::move(factory));
  } catch (const std::bad_alloc&) {
    return R::failure(reader_error(clonecore::ErrorCode::io_failed,
        ERROR_NOT_ENOUGH_MEMORY, L"VSS ESP delivery allocation",
        L"保持ESPの受渡し領域を確保できません。 / Retained ESP delivery allocation failed."));
  }
}

}  // namespace ytec::vssrequester
