#include "esp_file_ledger.h"

#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

#include <cstdlib>
#include <iostream>

using namespace ytec::vssrequester::detail;
using ytec::clonecore::ByteRange;

namespace {
constexpr std::wstring_view bcd = L"efi/microsoft/boot/bcd";
constexpr std::wstring_view log = L"efi/microsoft/boot/bcd.log";
constexpr std::wstring_view loader = L"efi/boot/app.efi";
constexpr std::array<std::byte, 8> retained{
    std::byte{0xb}, std::byte{0xc}, std::byte{0xd}, std::byte{0xf},
    std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
constexpr std::array bcd_range{ByteRange{0, 1}};
constexpr std::array log_range{ByteRange{1, 1}};
constexpr std::array fragmented{ByteRange{6, 2}, ByteRange{4, 2}};
constexpr std::array fragmented_content{
    std::byte{0x33}, std::byte{0x44}, std::byte{0x11}, std::byte{0x22}};

void check(bool accepted, const char* message) {
  if (accepted) return;
  std::cerr << message << '\n';
  std::exit(1);
}

EspFileObservation locked(EspFileAccess access, std::uint64_t file) {
  return {access, ERROR_SHARING_VIOLATION, 1, {{7, file}, 1, 2, FILE_ATTRIBUTE_ARCHIVE}, {}};
}

EspFileObservation readable() {
  EspFileObservation result{EspFileAccess::readable, 0, 4,
      {{7, 3}, 1, 2, FILE_ATTRIBUTE_ARCHIVE}, {}};
  result.digest[0] = std::byte{0x67};
  return result;
}

void first_and_raw(EspFileLedger& ledger, bool has_log = false) {
  check(ledger.record_first(L"EFI/MICROSOFT/Boot/BCD", locked(EspFileAccess::loaded_bcd, 1)) &&
      ledger.record_first(loader, readable()), "valid native evidence was refused");
  if (has_log) check(ledger.record_first(log, locked(EspFileAccess::locked_bcd_log, 2)),
      "fixed locked log cannot be recorded for comparison");
  check(ledger.bind({bcd, false, 1, bcd_range}) &&
      ledger.bind({L"EFI/Boot/App.EFI", false, 4, fragmented}),
      "native evidence cannot bind the equivalent retained paths");
  if (has_log) check(ledger.bind({log, false, 1, log_range}), "fixed locked log missing from raw inventory");
}

bool observe_locked(EspFileLedger& ledger, std::wstring_view path, EspFileAccess access,
    std::uint64_t file) {
  const auto observation = locked(access, file);
  return ledger.begin_second(path, access, observation.open_error, observation.length,
      observation.stamp) && ledger.finish_second({});
}

void complete(EspFileLedger& ledger, bool has_log) {
  check(observe_locked(ledger, bcd, EspFileAccess::loaded_bcd, 1), "stable BCD metadata was refused");
  const auto file = readable();
  check(ledger.begin_second(loader, file.access, file.open_error, file.length, file.stamp) &&
      ledger.compare_bytes(std::span(fragmented_content).first(3)) &&
      ledger.compare_bytes(std::span(fragmented_content).last(1)) &&
      ledger.finish_second(file.digest), "fragmented file comparison failed across extents");
  if (has_log) check(observe_locked(ledger, log, EspFileAccess::locked_bcd_log, 2),
      "stable fixed log metadata was refused");
}

void tests_policy_and_pairing() {
  auto& memory = *std::pmr::new_delete_resource();
  EspFileLedger all(memory, retained);
  first_and_raw(all);
  complete(all, false);
  check(all.finish(true, false) == EspLedgerResult::verified, "fully compared A1 view was refused");

  EspFileLedger a1(memory, retained);
  first_and_raw(a1, true);
  complete(a1, true);
  check(a1.finish(true, false) == EspLedgerResult::refused, "A1 accepted an uncompared locked log");

  EspFileLedger a2(memory, retained);
  first_and_raw(a2, true);
  complete(a2, true);
  check(a2.finish(true, true) == EspLedgerResult::diagnostic_uncompared_log,
      "fixed A2 exception was mistaken for complete verification");

  EspFileLedger missing_bcd(memory, retained);
  first_and_raw(missing_bcd);
  complete(missing_bcd, false);
  check(missing_bcd.finish(false, true) == EspLedgerResult::refused, "missing loaded BCD proof was accepted");
}

void refuses_changed_or_overbroad_evidence() {
  auto& memory = *std::pmr::new_delete_resource();
  EspFileLedger bytes(memory, retained);
  first_and_raw(bytes);
  const auto file = readable();
  check(bytes.begin_second(loader, file.access, 0, file.length, file.stamp), "expected digital stream");
  check(!bytes.compare_bytes(std::span(retained).subspan(4, 4)) &&
      !bytes.finish_second(file.digest) &&
      bytes.finish(true, true) == EspLedgerResult::refused,
      "matching digest cannot excuse different retained bytes");

  EspFileLedger stamp(memory, retained);
  first_and_raw(stamp);
  auto changed = file.stamp;
  changed.last_write++;
  check(!stamp.begin_second(loader, file.access, 0, file.length, changed),
      "file identity or write-time drift was accepted");

  EspFileLedger absent(memory, retained);
  first_and_raw(absent);
  check(observe_locked(absent, bcd, EspFileAccess::loaded_bcd, 1) &&
      absent.finish(true, true) == EspLedgerResult::refused, "a missing native second-pass node was accepted");

  EspFileLedger omitted(memory, retained);
  check(omitted.record_first(bcd, locked(EspFileAccess::loaded_bcd, 1)) &&
      omitted.record_first(loader, file) && omitted.bind({bcd, false, 1, bcd_range}) &&
      !observe_locked(omitted, bcd, EspFileAccess::loaded_bcd, 1),
      "a native node without a counterpart in FAT was accepted");

  for (auto path : {L"efi/microsoft/boot/bcd.log1", L"another/bcd.log", L"efi/../bcd.log"}) {
    EspFileLedger invalid(memory, retained);
    check(!invalid.record_first(path, locked(EspFileAccess::locked_bcd_log, 2)),
        "A2 exception was applied to a different path");
  }
  EspFileLedger denied(memory, retained);
  auto access = locked(EspFileAccess::locked_bcd_log, 2);
  access.open_error = ERROR_ACCESS_DENIED;
  check(!denied.record_first(log, access), "A2 exception was widened to access denied");
  EspFileLedger alias(memory, retained);
  check(alias.record_first(loader, file) && !alias.record_first(L"EFI/BOOT/APP.EFI", file),
      "a second spelling of the same native path was accepted");

  EspFileLedger overlap(memory, retained);
  const std::array overlapping_range{ByteRange{0, 4}};
  check(overlap.record_first(bcd, locked(EspFileAccess::loaded_bcd, 1)) &&
      overlap.record_first(loader, file) && overlap.bind({bcd, false, 1, bcd_range}) &&
      !overlap.bind({loader, false, 4, overlapping_range}),
      "two retained paths were allowed to share bytes");
}

void pairs_fat_file_numbers_with_observed_paths() {
  EspFileLedger ledger(*std::pmr::new_delete_resource(), retained);
  auto file = readable();
  // Windows FAT32 can return the same legacy number for two resolved paths.
  // The exact paths and the matching per-path observations remain mandatory.
  file.stamp.identity.file = 1;
  check(ledger.record_first(bcd, locked(EspFileAccess::loaded_bcd, 1)) &&
      ledger.record_first(loader, file), "distinct FAT32 paths with a repeated number were refused");
  check(ledger.bind({bcd, false, 1, bcd_range}) &&
      ledger.bind({loader, false, 4, fragmented}) &&
      observe_locked(ledger, bcd, EspFileAccess::loaded_bcd, 1) &&
      ledger.begin_second(loader, file.access, 0, file.length, file.stamp) &&
      ledger.compare_bytes(fragmented_content) && ledger.finish_second(file.digest) &&
      ledger.finish(true, false) == EspLedgerResult::verified,
      "per-path evidence could not distinguish two FAT entries with the same numeric ID");
}

class FailOnceMemory final : public std::pmr::memory_resource {
 public:
  bool fail_next{};
 private:
  void* do_allocate(std::size_t size, std::size_t alignment) override {
    if (fail_next) {
      fail_next = false;
      throw std::bad_alloc();
    }
    return std::pmr::new_delete_resource()->allocate(size, alignment);
  }
  void do_deallocate(void* pointer, std::size_t size, std::size_t alignment) override {
    std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
    return this == &other;
  }
};

void rejects_retry_after_allocation_failure() {
  FailOnceMemory memory;
  EspFileLedger ledger(memory, retained);
  const auto file = readable();
  memory.fail_next = true;
  bool refused = false;
  try {
    static_cast<void>(ledger.record_first(loader, file));
  } catch (const std::bad_alloc&) {
    refused = true;
  }
  check(refused && !ledger.record_first(loader, file), "an allocation failure allowed reuse of the ledger");
}
}

int main() {
#if defined(_MSC_VER) && defined(_DEBUG)
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _set_abort_behavior(0, _CALL_REPORTFAULT);
#endif
  tests_policy_and_pairing();
  refuses_changed_or_overbroad_evidence();
  pairs_fat_file_numbers_with_observed_paths();
  rejects_retry_after_allocation_failure();
  std::cout << "PASS ESP file identity, exact retained bytes, completeness and locked log policy\n";
}
