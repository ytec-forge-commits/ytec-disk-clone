#pragma once

#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error ESP capture diagnostic only
#endif

#include "ytec/clonecore/fat32_snapshot.h"

#include <array>
#include <map>

namespace ytec::vssrequester::detail {

enum class EspFileAccess { directory, readable, loaded_bcd, locked_bcd_log };
enum class EspLedgerResult { refused, verified, diagnostic_uncompared_log };
enum class EspLedgerFirstIssue {
  none, phase_or_limit, path, zero_volume, zero_file, invalid_metadata, different_volume,
  repeated_path,
};
using EspFileDigest = std::array<std::byte, 32>;

struct EspFileIdentity final {
  std::uint64_t volume{};
  std::uint64_t file{};
  bool operator==(const EspFileIdentity&) const = default;
};

struct EspFileStamp final {
  EspFileIdentity identity;
  std::uint64_t created{};
  std::uint64_t last_write{};
  std::uint32_t attributes{};
  bool operator==(const EspFileStamp&) const = default;
};

struct EspFileObservation final {
  EspFileAccess access{};
  std::uint32_t open_error{};
  std::uint64_t length{};
  EspFileStamp stamp;
  EspFileDigest digest;
};

// One diagnostic session. Collect the initial native evidence, bind every
// retained FAT node, then accept one independently reopened native stream per
// path. A failed operation invalidates the session. No source or write authority.
class EspFileLedger final {
 public:
  explicit EspFileLedger(std::pmr::memory_resource& memory, std::span<const std::byte> retained_esp);
  EspFileLedger(const EspFileLedger&) = delete;
  EspFileLedger& operator=(const EspFileLedger&) = delete;

  [[nodiscard]] bool record_first(std::wstring_view path, const EspFileObservation& observation);
  [[nodiscard]] bool bind(const clonecore::Fat32SnapshotNodeView& node);
  [[nodiscard]] bool begin_second(std::wstring_view path, EspFileAccess access,
      std::uint32_t open_error, std::uint64_t length, const EspFileStamp& stamp) noexcept;
  [[nodiscard]] bool compare_bytes(std::span<const std::byte> observed) noexcept;
  [[nodiscard]] bool finish_second(const EspFileDigest& digest) noexcept;
  [[nodiscard]] EspLedgerResult finish(bool loaded_bcd_verified, bool allow_diagnostic_log) noexcept;
  [[nodiscard]] EspLedgerFirstIssue first_issue() const noexcept { return first_issue_; }

 private:
  struct Entry final {
    EspFileObservation first;
    std::pmr::vector<clonecore::ByteRange> ranges;
    bool bound{};
    bool second_complete{};
    Entry(const EspFileObservation& observation, std::pmr::memory_resource& memory);
  };

  enum class Phase { first, binding, second, finished, failed };
  bool refuse() noexcept;
  bool disjoint_ranges();

  std::pmr::memory_resource& memory_;
  std::span<const std::byte> retained_;
  std::pmr::map<std::pmr::wstring, Entry, std::less<>> entries_;
  std::uint64_t volume_{};
  std::uint64_t total_bytes_{};
  std::size_t total_ranges_{};
  std::size_t bound_count_{};
  std::size_t completed_count_{};
  Entry* current_{};
  std::size_t extent_{};
  std::size_t offset_in_extent_{};
  Phase phase_{Phase::first};
  EspLedgerFirstIssue first_issue_{};
  bool saw_bcd_{};
  bool saw_locked_log_{};
};
}
