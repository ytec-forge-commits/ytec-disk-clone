#include "esp_file_ledger.h"

#include <algorithm>
#include <tuple>

namespace ytec::vssrequester::detail {
namespace {
constexpr std::wstring_view boot_bcd = L"efi/microsoft/boot/bcd";
constexpr std::wstring_view boot_bcd_log = L"efi/microsoft/boot/bcd.log";
constexpr std::size_t inventory_limit = 4096;
constexpr std::size_t path_limit = 1024;
constexpr std::size_t range_limit = 262144;
constexpr std::uint64_t volume_limit = 100U << 20;
constexpr std::uint64_t file_limit = 16U << 20;
constexpr EspFileDigest no_digest{};

std::wstring_view canonical_path(std::wstring_view path,
    std::array<wchar_t, path_limit>& buffer) noexcept {
  if (path.empty() || path.size() > buffer.size()) return {};
  constexpr std::wstring_view forbidden = L"\\:*?\"<>|";
  std::size_t start = 0;
  for (std::size_t i = 0; i <= path.size(); ++i) {
    if (i == path.size() || path[i] == L'/') {
      const auto length = i - start;
      if (length == 0 || length > 255 || path[i - 1] == L'.' || path[i - 1] == L' ') return {};
      start = i + 1;
      if (i != path.size()) buffer[i] = L'/';
      continue;
    }
    auto c = path[i];
    if (c < 32 || c >= 127 || forbidden.find(c) != std::wstring_view::npos) return {};
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + L'a' - L'A');
    buffer[i] = c;
  }
  return {buffer.data(), path.size()};
}

bool valid_observation(std::wstring_view key, const EspFileObservation& value) noexcept {
  const auto& stamp = value.stamp;
  if ((stamp.attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0 ||
      value.length > file_limit) return false;
  const bool directory = (stamp.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (directory != (value.access == EspFileAccess::directory)) return false;
  switch (value.access) {
    case EspFileAccess::directory:
      return key != boot_bcd && key != boot_bcd_log && value.length == 0 &&
          value.open_error == ERROR_SUCCESS && value.digest == no_digest;
    case EspFileAccess::readable:
      return value.open_error == ERROR_SUCCESS;
    case EspFileAccess::loaded_bcd:
      return key == boot_bcd && value.length != 0 && value.digest == no_digest &&
          value.open_error == ERROR_SHARING_VIOLATION;
    case EspFileAccess::locked_bcd_log:
      return key == boot_bcd_log && value.length != 0 && value.digest == no_digest &&
          value.open_error == ERROR_SHARING_VIOLATION;
  }
  return false;
}
}

EspFileLedger::Entry::Entry(const EspFileObservation& observation,
    std::pmr::memory_resource& memory) : first(observation), ranges(0, &memory) {}

EspFileLedger::EspFileLedger(std::pmr::memory_resource& memory,
    std::span<const std::byte> retained_esp)
    : memory_(memory), retained_(retained_esp), entries_(&memory) {}

bool EspFileLedger::refuse() noexcept {
  phase_ = Phase::failed;
  current_ = nullptr;
  return false;
}

bool EspFileLedger::record_first(std::wstring_view path, const EspFileObservation& observation) try {
  std::array<wchar_t, path_limit> buffer{};
  const auto key = canonical_path(path, buffer);
  const auto reject = [&](EspLedgerFirstIssue issue) {
    if (first_issue_ == EspLedgerFirstIssue::none) first_issue_ = issue;
    return refuse();
  };
  if (phase_ != Phase::first || retained_.empty() || retained_.size() > volume_limit ||
      entries_.size() >= inventory_limit || observation.length > volume_limit - total_bytes_) {
    return reject(EspLedgerFirstIssue::phase_or_limit);
  }
  if (key.empty()) return reject(EspLedgerFirstIssue::path);
  if (observation.stamp.identity.volume == 0) return reject(EspLedgerFirstIssue::zero_volume);
  if (observation.stamp.identity.file == 0) return reject(EspLedgerFirstIssue::zero_file);
  if (!valid_observation(key, observation)) return reject(EspLedgerFirstIssue::invalid_metadata);
  if (volume_ != 0 && volume_ != observation.stamp.identity.volume) {
    return reject(EspLedgerFirstIssue::different_volume);
  }
  if (entries_.contains(key)) return reject(EspLedgerFirstIssue::repeated_path);
  // A FAT32 file number may be shared by different resolved paths. The native
  // collector independently verifies each exact final path; this ledger pairs
  // the per-path identity and stamp across observations.
  if (!entries_.emplace(std::piecewise_construct, std::forward_as_tuple(key),
      std::forward_as_tuple(observation, memory_)).second) return refuse();
  volume_ = observation.stamp.identity.volume;
  total_bytes_ += observation.length;
  saw_bcd_ |= key == boot_bcd;
  saw_locked_log_ |= observation.access == EspFileAccess::locked_bcd_log;
  return true;
} catch (...) {
  refuse();
  throw;
}

bool EspFileLedger::bind(const clonecore::Fat32SnapshotNodeView& node) try {
  if (phase_ != Phase::first && phase_ != Phase::binding) return refuse();
  phase_ = Phase::binding;
  std::array<wchar_t, path_limit> buffer{};
  const auto key = canonical_path(node.path, buffer);
  const auto found = entries_.find(key);
  if (found == entries_.end() || found->second.bound) return refuse();

  auto& entry = found->second;
  if (node.directory != (entry.first.access == EspFileAccess::directory) ||
      node.length != entry.first.length || node.ranges.size() > range_limit - total_ranges_) {
    return refuse();
  }
  auto remaining = node.length;
  for (const auto& range : node.ranges) {
    if (range.offset > retained_.size() || range.length == 0 ||
        range.length > retained_.size() - range.offset || range.length > remaining) return refuse();
    remaining -= range.length;
  }
  if (remaining != 0) return refuse();
  entry.ranges.assign(node.ranges.begin(), node.ranges.end());
  total_ranges_ += node.ranges.size();
  entry.bound = true;
  ++bound_count_;
  if (bound_count_ == entries_.size() && !disjoint_ranges()) return refuse();
  return true;
} catch (...) {
  refuse();
  throw;
}

bool EspFileLedger::disjoint_ranges() {
  std::pmr::vector<clonecore::ByteRange> sorted(0, &memory_);
  sorted.reserve(total_ranges_);
  for (const auto& [path, entry] : entries_) {
    sorted.insert(sorted.end(), entry.ranges.begin(), entry.ranges.end());
  }
  std::sort(sorted.begin(), sorted.end(),
      [](const auto& a, const auto& b) { return a.offset < b.offset; });
  for (std::size_t i = 1; i < sorted.size(); ++i) {
    const auto& previous = sorted[i - 1];
    if (previous.length > sorted[i].offset - previous.offset) return false;
  }
  return true;
}

bool EspFileLedger::begin_second(std::wstring_view path, EspFileAccess access,
    std::uint32_t open_error, std::uint64_t length, const EspFileStamp& stamp) noexcept {
  if ((phase_ != Phase::binding && phase_ != Phase::second) ||
      bound_count_ != entries_.size() || current_) return refuse();
  phase_ = Phase::second;
  std::array<wchar_t, path_limit> buffer{};
  const auto key = canonical_path(path, buffer);
  const auto found = entries_.find(key);
  if (found == entries_.end() || found->second.second_complete) return refuse();
  const auto& first = found->second.first;
  if (first.access != access || first.open_error != open_error ||
      first.length != length || first.stamp != stamp) return refuse();
  current_ = &found->second;
  extent_ = 0;
  offset_in_extent_ = 0;
  return true;
}

bool EspFileLedger::compare_bytes(std::span<const std::byte> observed) noexcept {
  if (phase_ != Phase::second || !current_ || current_->first.access != EspFileAccess::readable ||
      observed.empty()) return refuse();
  while (!observed.empty()) {
    if (extent_ >= current_->ranges.size()) return refuse();
    const auto& range = current_->ranges[extent_];
    const auto available = static_cast<std::size_t>(range.length) - offset_in_extent_;
    const auto length = (std::min)(available, observed.size());
    const auto expected = retained_.subspan(
        static_cast<std::size_t>(range.offset) + offset_in_extent_, length);
    if (!std::equal(expected.begin(), expected.end(), observed.begin())) return refuse();
    observed = observed.subspan(length);
    offset_in_extent_ += length;
    if (length == available) {
      ++extent_;
      offset_in_extent_ = 0;
    }
  }
  return true;
}

bool EspFileLedger::finish_second(const EspFileDigest& digest) noexcept {
  if (phase_ != Phase::second || !current_ || digest != current_->first.digest ||
      (current_->first.access == EspFileAccess::readable && extent_ != current_->ranges.size())) {
    return refuse();
  }
  current_->second_complete = true;
  current_ = nullptr;
  ++completed_count_;
  return true;
}

EspLedgerResult EspFileLedger::finish(bool loaded_bcd_verified, bool allow_diagnostic_log) noexcept {
  if (phase_ != Phase::second || current_ || completed_count_ != entries_.size() ||
      !saw_bcd_ || !loaded_bcd_verified || (saw_locked_log_ && !allow_diagnostic_log)) {
    refuse();
    return EspLedgerResult::refused;
  }
  phase_ = Phase::finished;
  return saw_locked_log_ ? EspLedgerResult::diagnostic_uncompared_log : EspLedgerResult::verified;
}
}
