#include "esp_captured_bcd.h"

#include <algorithm>
#include <array>

namespace ytec::vssrequester::detail {
namespace {
constexpr std::wstring_view boot_bcd_path = L"EFI/Microsoft/Boot/BCD";
constexpr std::array hive_signature{std::byte{'r'}, std::byte{'e'}, std::byte{'g'}, std::byte{'f'}};
constexpr std::size_t hive_header_size = 4096;
constexpr std::size_t hive_size_limit = 16U << 20;
constexpr std::size_t extent_limit = hive_size_limit / 512;
constexpr std::size_t copy_chunk = 64U << 10;

bool is_windows_bcd(std::wstring_view path) noexcept {
  return path.size() == boot_bcd_path.size() &&
      CompareStringOrdinal(path.data(), static_cast<int>(path.size()), boot_bcd_path.data(),
          static_cast<int>(boot_bcd_path.size()), TRUE) == CSTR_EQUAL;
}
}

EspCapturedBcd::EspCapturedBcd(std::pmr::memory_resource& memory) : bcd_(0, &memory) {}

bool EspCapturedBcd::observe(const clonecore::Fat32SnapshotNodeView& entry,
    std::span<const std::byte> held_esp, clonecore::Fat32SnapshotCheckpoint checkpoint,
    void* context) {
  if (!is_windows_bcd(entry.path)) return true;
  ready_ = false;
  if (seen_) return false;
  seen_ = true;
  const auto active = [&] { return !checkpoint || checkpoint(context); };
  if (!active() || entry.directory || entry.length < hive_header_size ||
      entry.length > hive_size_limit || entry.ranges.empty() || entry.ranges.size() > extent_limit) {
    return false;
  }

  std::uint64_t remaining = entry.length;
  for (const auto& range : entry.ranges) {
    if (!active() || range.offset > held_esp.size() || range.length == 0 ||
        range.length > held_esp.size() - range.offset || range.length > remaining) {
      return false;
    }
    remaining -= range.length;
  }
  if (remaining != 0) return false;

  // Check overlap in offset order, then reconstruct the file in FAT chain order.
  std::pmr::vector<clonecore::ByteRange> sorted(entry.ranges.begin(), entry.ranges.end(),
      bcd_.get_allocator().resource());
  std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
    return a.offset < b.offset;
  });
  for (std::size_t index = 1; index < sorted.size(); ++index) {
    const auto& prior = sorted[index - 1];
    if (prior.length > sorted[index].offset - prior.offset) return false;
  }

  bcd_.resize(static_cast<std::size_t>(entry.length));
  auto destination = std::span(bcd_);
  for (const auto& range : entry.ranges) {
    auto source = held_esp.subspan(static_cast<std::size_t>(range.offset),
        static_cast<std::size_t>(range.length));
    while (!source.empty()) {
      if (!active()) return false;
      const auto size = (std::min)(source.size(), copy_chunk);
      const auto chunk = source.first(size);
      std::copy(chunk.begin(), chunk.end(), destination.begin());
      source = source.subspan(size);
      destination = destination.subspan(size);
    }
  }
  ready_ = active() && std::equal(hive_signature.begin(), hive_signature.end(), bcd_.begin());
  return ready_;
}

std::span<const std::byte> EspCapturedBcd::bytes() const noexcept {
  return ready_ ? std::span<const std::byte>(bcd_) : std::span<const std::byte>{};
}
}
