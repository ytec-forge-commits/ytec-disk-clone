#include "esp_captured_bcd.h"

#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>

using ytec::clonecore::ByteRange;
using ytec::clonecore::Fat32SnapshotNodeView;
using ytec::vssrequester::detail::EspCapturedBcd;

namespace {
void check(bool result, const char* message) {
  if (result) return;
  std::cerr << message << '\n';
  std::exit(1);
}

constexpr std::wstring_view boot_bcd = L"EFI/Microsoft/Boot/BCD";

void extracts_in_chain_order() {
  std::array<std::byte, 8192> esp{};
  const std::array signature{std::byte{'r'}, std::byte{'e'}, std::byte{'g'}, std::byte{'f'}};
  std::copy(signature.begin(), signature.end(), esp.begin() + 4096);
  esp[0] = std::byte{0x42};
  const std::array extents{ByteRange{4096, 2048}, ByteRange{0, 2048}};
  EspCapturedBcd capture(*std::pmr::new_delete_resource());
  check(capture.observe({L"EFI/Microsoft/Boot/BCD.LOG", false, 4096, extents}, esp, {}, {}) &&
      capture.bytes().empty(), "a log is not the Windows BCD file");
  check(capture.observe({L"efi/MICROSOFT/boot/bcd", false, 4096, extents}, esp, {}, {}),
      "valid fragmented BCD file refused");
  const auto bytes = capture.bytes();
  check(bytes.size() == 4096 && bytes[0] == std::byte{'r'} && bytes[2048] == std::byte{0x42},
      "BCD extents must be copied in chain order, not by physical offset");
  check(!capture.observe({boot_bcd, false, 4096, extents}, esp, {}, {}) && capture.bytes().empty(),
      "a second Windows BCD entry must invalidate the captured result");
}

void refuses_invalid_inventory() {
  std::array<std::byte, 8192> esp{};
  esp[0] = std::byte{'r'};
  esp[1] = std::byte{'e'};
  esp[2] = std::byte{'g'};
  esp[3] = std::byte{'f'};
  const auto refuse = [&](const Fat32SnapshotNodeView& node, const char* reason) {
    EspCapturedBcd capture(*std::pmr::new_delete_resource());
    check(!capture.observe(node, esp, {}, {}) && capture.bytes().empty(), reason);
  };
  const std::array overlap{ByteRange{0, 2048}, ByteRange{1024, 2048}};
  const std::array overrun{ByteRange{0, 2048}, ByteRange{7500, 2048}};
  const std::array undersized{ByteRange{0, 4095}};
  const std::array regular{ByteRange{0, 4096}};
  const std::array non_hive{ByteRange{4096, 4096}};
  refuse({boot_bcd, false, 4096, overlap}, "overlapping BCD extents accepted");
  refuse({boot_bcd, false, 4096, overrun}, "extent outside the held ESP accepted");
  refuse({boot_bcd, false, 4096, undersized}, "short BCD extent list accepted");
  refuse({boot_bcd, false, (16U << 20) + 1, regular}, "oversized BCD accepted");
  refuse({boot_bcd, true, 4096, regular}, "directory accepted as a BCD file");
  refuse({boot_bcd, false, 4096, non_hive}, "file without a registry hive signature accepted");

  unsigned calls = 0;
  const auto checkpoint = [](void* context) noexcept {
    return ++*static_cast<unsigned*>(context) < 3;
  };
  EspCapturedBcd cancelled(*std::pmr::new_delete_resource());
  check(!cancelled.observe({boot_bcd, false, 4096, regular}, esp, checkpoint, &calls) &&
      calls == 3 && cancelled.bytes().empty(), "cancelled extraction yielded BCD bytes");
}

class AllocationAudit final : public std::pmr::memory_resource {
 public:
  std::size_t calls{};
  std::size_t fail_at{};
  std::size_t live{};

 private:
  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (++calls == fail_at) throw std::bad_alloc();
    auto* result = std::pmr::new_delete_resource()->allocate(bytes, alignment);
    live += bytes;
    return result;
  }
  void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override {
    live -= bytes;
    std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
    return this == &other;
  }
};

void unwinds_allocator_refusal() {
  std::array<std::byte, 4096> esp{std::byte{'r'},std::byte{'e'},std::byte{'g'},std::byte{'f'}};
  const std::array extents{ByteRange{0, 4096}};
  const Fat32SnapshotNodeView entry{boot_bcd, false, 4096, extents};
  AllocationAudit arena;
  {
    EspCapturedBcd capture(arena);
    check(capture.observe(entry, esp, {}, {}), "allocation audit fixture was refused");
  }
  check(arena.calls >= 2 && arena.live == 0, "BCD bytes and overlap scratch must use the same arena");
  for (std::size_t ordinal = 1; ordinal <= arena.calls; ++ordinal) {
    AllocationAudit limited;
    limited.fail_at = ordinal;
    bool threw = false;
    try {
      EspCapturedBcd capture(limited);
      static_cast<void>(capture.observe(entry, esp, {}, {}));
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    check(threw && limited.live == 0, "a refused BCD allocation must unwind without leaking");
  }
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
  extracts_in_chain_order();
  refuses_invalid_inventory();
  unwinds_allocator_refusal();
  std::cout << "PASS held ESP BCD location, ranges, cancellation and allocation refusal\n";
}
