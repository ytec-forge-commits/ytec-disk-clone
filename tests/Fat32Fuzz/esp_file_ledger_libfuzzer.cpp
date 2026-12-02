#include "esp_file_ledger.h"

#include <algorithm>
#include <cstdlib>

using ytec::clonecore::ByteRange;
using namespace ytec::vssrequester::detail;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 7 || size > 256) return 0;
  const auto held = std::as_bytes(std::span(data, size));
  auto& memory = *std::pmr::new_delete_resource();
  EspFileLedger ledger(memory, held);
  constexpr std::wstring_view bcd = L"efi/microsoft/boot/bcd";
  constexpr std::wstring_view file = L"efi/boot/example.efi";
  const EspFileObservation bcd_observation{EspFileAccess::loaded_bcd, ERROR_SHARING_VIOLATION, 1,
      {{3, 5}, 1, 2, FILE_ATTRIBUTE_ARCHIVE}, {}};
  const std::array bcd_range{ByteRange{0, 1}};
  if (!ledger.record_first(bcd, bcd_observation)) std::abort();

  const std::array ranges{ByteRange{data[1], data[2]}, ByteRange{data[3], data[4]}};
  const auto length = ranges[0].length + ranges[1].length;
  EspFileObservation observation{EspFileAccess::readable, ERROR_SUCCESS, length,
      {{3, (data[0] & 1) == 0 ? 5U : 6U}, 1, 2, FILE_ATTRIBUTE_ARCHIVE}, {}};
  if (!ledger.record_first(file, observation) || !ledger.bind({bcd, false, 1, bcd_range})) {
    std::abort();
  }
  const bool bounded = std::all_of(ranges.begin(), ranges.end(), [&](const auto& extent) {
    return extent.offset > 0 && extent.offset < held.size() && extent.length > 0 &&
        extent.length <= held.size() - extent.offset;
  });
  const bool disjoint = ranges[0].offset + ranges[0].length <= ranges[1].offset ||
      ranges[1].offset + ranges[1].length <= ranges[0].offset;
  const bool bound = ledger.bind({file, false, length, ranges});
  if (bound != (bounded && disjoint)) std::abort();
  if (!bound) return 0;

  if (!ledger.begin_second(bcd, bcd_observation.access, bcd_observation.open_error,
      bcd_observation.length, bcd_observation.stamp) || !ledger.finish_second({}) ||
      !ledger.begin_second(file, observation.access, observation.open_error, length, observation.stamp)) {
    std::abort();
  }
  std::array<std::byte, 256> emitted{};
  std::size_t offset = 0;
  for (const auto& range : ranges) {
    const auto source = held.subspan(static_cast<std::size_t>(range.offset),
        static_cast<std::size_t>(range.length));
    std::copy(source.begin(), source.end(), emitted.begin() + static_cast<std::ptrdiff_t>(offset));
    offset += source.size();
  }
  const bool mutation = (data[0] & 2) != 0;
  if (mutation) emitted[data[5] % offset] ^= std::byte{1};
  const auto payload = std::span(emitted).first(offset);
  const auto cut = static_cast<std::size_t>(data[6]) % offset + 1;
  const bool matched = ledger.compare_bytes(payload.first(cut)) &&
      (cut == offset || ledger.compare_bytes(payload.subspan(cut))) &&
      ledger.finish_second(observation.digest) &&
      ledger.finish(true, false) == EspLedgerResult::verified;
  if (matched == mutation) std::abort();
  return 0;
}
