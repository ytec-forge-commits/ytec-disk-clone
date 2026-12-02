#include "ytec/vssrequester/callback_esp_reader.h"

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

ytec::clonecore::Status active_epoch() {
  return ytec::clonecore::success_status();
}

void retained_bytes_are_read_only_within_the_callback() {
  auto lease = std::make_shared<char>();
  std::vector<std::byte> bytes(1024U);
  for (std::size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<std::byte>(i & 0xffU);
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::move(bytes), 512U, lease, GetCurrentThreadId(), active_epoch);
  check(made.has_value(), "A retained sector-aligned image must open");
  auto reader = made.take_value();
  check(reader->size_bytes() == 1024U && reader->logical_sector_size() == 512U,
      "The reader must report the exact retained image geometry");
  const auto first = reader->read(0U, 512U);
  const auto second = reader->read(512U, 512U);
  check(first.has_value() && second.has_value() &&
      first.value().size() == 512U && second.value().size() == 512U,
      "Both retained sectors must be readable");
  for (std::size_t i = 0; i < 512U; ++i) {
    check(first.value()[i] == static_cast<std::byte>(i & 0xffU) &&
          second.value()[i] == static_cast<std::byte>((i + 512U) & 0xffU),
          "Reads must return the retained bytes without physical I/O");
  }
  check(!reader->read(1024U, 1U) && !reader->read(0U, 0U) &&
      !reader->read(UINT64_MAX, 512U),
      "Out-of-range, empty and overflowed reads must fail");
}

void retained_image_expires_with_its_callback() {
  auto lease = std::make_shared<char>();
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U, std::byte{0x5a}), 512U,
      lease, GetCurrentThreadId(), active_epoch);
  check(made.has_value(), "The callback reader must open before expiry");
  auto reader = made.take_value();
  check(reader->read(0U, 512U).has_value(), "The active callback must read");
  lease.reset();
  const auto expired = reader->read(0U, 512U);
  check(!expired &&
      expired.error().code == ytec::clonecore::ErrorCode::access_denied,
      "A retained reader must not extend callback authority");
}

void retained_image_refuses_another_thread() {
  auto lease = std::make_shared<char>();
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, lease, GetCurrentThreadId(), active_epoch);
  check(made.has_value(), "The callback reader must open on its owner thread");
  auto reader = made.take_value();
  std::atomic_bool refused{false};
  std::thread other([&] {
    const auto result = reader->read(0U, 512U);
    refused.store(!result &&
        result.error().code == ytec::clonecore::ErrorCode::access_denied);
  });
  other.join();
  check(refused.load(), "A different thread must not read the retained image");
  check(reader->read(0U, 512U).has_value(),
      "A wrong-thread attempt must not revoke the owning callback");
}

void invalid_image_or_dead_lease_never_opens() {
  auto lease = std::make_shared<char>();
  check(!ytec::vssrequester::make_callback_esp_reader(
      {}, 512U, lease, GetCurrentThreadId(), active_epoch), "Empty image must fail");
  check(!ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(511U), 512U, lease, GetCurrentThreadId(), active_epoch),
      "A partial final sector must fail");
  check(!ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 0U, lease, GetCurrentThreadId(), active_epoch),
      "Zero sector size must fail");
  check(!ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, {}, GetCurrentThreadId(), active_epoch),
      "An absent callback lease must fail");
  check(!ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, lease, GetCurrentThreadId(), {}),
      "An absent VSS generation guard must fail");
}

void oversized_single_read_is_refused() {
  auto lease = std::make_shared<char>();
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>((16U << 20) + 512U), 512U,
      lease, GetCurrentThreadId(), active_epoch);
  check(made.has_value(), "A large retained ESP may still be owned");
  check(!made.value()->read(0U, (16U << 20) + 512U),
      "One reader result must stay within the 16 MiB copy budget");
}

void epoch_failure_after_a_read_revokes_the_reader() {
  auto lease = std::make_shared<char>();
  unsigned checks = 0;
  const auto epoch = [&]() -> ytec::clonecore::Status {
    ++checks;
    if (checks == 2U)
      return ytec::clonecore::Status::failure({
          .code = ytec::clonecore::ErrorCode::identity_mismatch,
          .native_code = ERROR_DEVICE_REINITIALIZATION_NEEDED});
    return ytec::clonecore::success_status();
  };
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, lease, GetCurrentThreadId(), epoch);
  check(made.has_value(), "The active epoch guard must open");
  auto reader = made.take_value();
  check(!reader->read(0U, 512U),
      "A generation change after copying bytes must prevent their release");
  check(!reader->read(0U, 512U) && checks == 2U,
      "A revoked reader must not recover when the guard later succeeds");
}

void throwing_epoch_guard_fails_closed() {
  auto lease = std::make_shared<char>();
  unsigned calls = 0;
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, lease, GetCurrentThreadId(),
      [&]() -> ytec::clonecore::Status {
        ++calls;
        throw std::runtime_error("Synthetic epoch exception");
      });
  check(made.has_value(), "A callback guard is admitted without invoking it");
  auto reader = made.take_value();
  check(!reader->read(0U, 512U) && !reader->read(0U, 512U) && calls == 1U,
      "An exception must revoke the reader before any retained bytes escape");
}

void allocating_epoch_guard_failure_also_revokes() {
  auto lease = std::make_shared<char>();
  unsigned calls = 0;
  auto made = ytec::vssrequester::make_callback_esp_reader(
      std::vector<std::byte>(512U), 512U, lease, GetCurrentThreadId(),
      [&]() -> ytec::clonecore::Status {
        if (++calls == 1U) throw std::bad_alloc();
        return ytec::clonecore::success_status();
      });
  check(made.has_value(), "The callback reader must retain the epoch guard");
  auto reader = made.take_value();
  check(!reader->read(0U, 512U) && !reader->read(0U, 512U) && calls == 1U,
      "An allocation exception in the epoch guard must revoke permanently");
}

void one_shot_delivery_binds_bcd_and_esp_to_the_callback() {
  auto lease = std::make_shared<char>();
  unsigned epoch_checks = 0;
  auto made = ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(1024U, std::byte{0x5a}),
      std::vector<std::byte>{std::byte{0x42}, std::byte{0x43}},
      512U, lease, GetCurrentThreadId(), [&] {
        ++epoch_checks;
        return active_epoch();
      });
  check(made.has_value(), "An owned ESP and BCD pair must make a callback delivery");
  auto factory = made.take_value();
  auto copied_factory = factory;
  auto first = factory();
  check(first.has_value(), "The active callback must receive the pair once");
  auto delivery = first.take_value();
  check(delivery.snapshot_set_id() == L"{11111111-2222-3333-4444-555555555555}" &&
      delivery.retained_bcd().size() == 2U &&
      delivery.retained_bcd()[0] == std::byte{0x42} &&
      delivery.esp_reader().read(0U, 512U).has_value(),
      "The delivered pair must share the pinned set and retained ESP bytes");
  check(!copied_factory() && !factory() && epoch_checks == 4U,
      "A copied or repeated factory must not deliver the same bytes twice");
  lease.reset();
  check(!delivery.esp_reader().read(0U, 512U),
      "The delivered reader must expire with the owning callback");
}

void delivery_postcheck_failure_never_releases_bcd_or_reader() {
  auto lease = std::make_shared<char>();
  unsigned checks = 0;
  auto made = ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(512U), std::vector<std::byte>{std::byte{0x42}},
      512U, lease, GetCurrentThreadId(), [&]() -> ytec::clonecore::Status {
        if (++checks == 2U)
          return ytec::clonecore::Status::failure({
              .code = ytec::clonecore::ErrorCode::identity_mismatch,
              .native_code = ERROR_DEVICE_REINITIALIZATION_NEEDED});
        return active_epoch();
      });
  check(made.has_value(), "The factory must admit an active epoch guard");
  auto factory = made.take_value();
  check(!factory() && !factory() && checks == 2U,
      "A changed epoch after assembling the pair must revoke it permanently");
}

void delivery_wrong_thread_and_invalid_admission_fail_closed() {
  auto lease = std::make_shared<char>();
  auto made = ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(512U), std::vector<std::byte>{std::byte{0x42}},
      512U, lease, GetCurrentThreadId(), active_epoch);
  check(made.has_value(), "The active callback factory must open");
  auto factory = made.take_value();
  std::atomic_bool refused{false};
  std::thread other([factory, &refused] {
    refused.store(!factory());
  });
  other.join();
  check(refused.load() && factory().has_value(),
      "A foreign thread must not consume the owning thread's one delivery");
  check(!ytec::vssrequester::make_callback_esp_delivery(
      L"", std::vector<std::byte>(512U),
      std::vector<std::byte>{std::byte{0x42}}, 512U,
      lease, GetCurrentThreadId(), active_epoch),
      "An unbound VSS set must be rejected");
  check(!ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(512U), {}, 512U,
      lease, GetCurrentThreadId(), active_epoch),
      "A missing retained BCD must be rejected");
  check(!ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(512U), std::vector<std::byte>{std::byte{0x42}},
      512U, lease, GetCurrentThreadId(), {}),
      "A missing epoch guard must be rejected");
}

void delivery_throwing_guard_is_one_way() {
  auto lease = std::make_shared<char>();
  unsigned calls = 0;
  auto made = ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-2222-3333-4444-555555555555}",
      std::vector<std::byte>(512U), std::vector<std::byte>{std::byte{0x42}},
      512U, lease, GetCurrentThreadId(), [&]() -> ytec::clonecore::Status {
        ++calls;
        throw std::runtime_error("Synthetic delivery epoch exception");
      });
  check(made.has_value(), "The throwing guard must be admitted without use");
  auto factory = made.take_value();
  check(!factory() && !factory() && calls == 1U,
      "A throwing guard must consume the factory without releasing a pair");
}

}  // namespace

int main() {
  retained_bytes_are_read_only_within_the_callback();
  retained_image_expires_with_its_callback();
  retained_image_refuses_another_thread();
  invalid_image_or_dead_lease_never_opens();
  oversized_single_read_is_refused();
  epoch_failure_after_a_read_revokes_the_reader();
  throwing_epoch_guard_fails_closed();
  allocating_epoch_guard_failure_also_revokes();
  one_shot_delivery_binds_bcd_and_esp_to_the_callback();
  delivery_postcheck_failure_never_releases_bcd_or_reader();
  delivery_wrong_thread_and_invalid_admission_fail_closed();
  delivery_throwing_guard_is_one_way();
}
