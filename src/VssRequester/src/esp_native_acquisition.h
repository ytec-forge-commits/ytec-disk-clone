#pragma once
#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error Diagnostic target only; not a product source capability
#endif
#include "ytec/vssrequester/callback_esp_reader.h"
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>
namespace ytec::vssrequester::detail { struct EspSourceObservation; struct EspNtfsSnapshotSet; }
namespace esp_native_acquisition {
enum class Phase {idle, opening, pending, terminal, finished, indeterminate};
enum class Code {none, unimplemented, busy, allocation, admission, open, read, cancelled, deadline, short_read, cleanup, indeterminate, changed, identity, invalid_fat, invalid_bcd, invalid_ledger, uncompared_log, invalid_ntfs};
enum class Api {none, allocate, create_file, create_event, read_file, wait, result, cancel, close, reset_event, device_control, registry_read, registry_close, file_observation, file_cleanup};
struct Record {Code code{};Phase stage{};Api api{};std::uint32_t native{},slot{};std::uint64_t generation{},ordinal{};};
struct Receipt {
 bool ok{},terminal{},was_pending{},cancel_sent{};
 std::uint32_t bytes{},close_calls{},outstanding{},cancel_error{};
 std::uint64_t allocations{};
 Record primary{},cleanup{};
};
namespace detail {class Frame;}
class Control final {
 friend class detail::Frame;
 std::atomic_bool cancelled_{false};
 std::atomic<Phase> phase_{Phase::idle};
 std::atomic_size_t completed_reads_{0};
public:
 void request_cancel()noexcept{cancelled_.store(true);}
 Phase phase()const noexcept{return phase_.load();}
 std::size_t completed_reads() const noexcept {return completed_reads_.load();}
};
// Synchronous diagnostic read. Control and destination must outlive this call.
// This primitive provides no SourceGuard/Requester authority.
Receipt read_exact(const wchar_t* path,std::uint64_t offset,std::span<std::byte> destination,
 Control& control,std::uint32_t timeout_ms=120000,std::size_t allocation_fault=0)noexcept;

struct ReadRange {
  std::uint64_t offset;
  std::size_t length;
};

struct AcquisitionReceipt {
  Receipt io;
  std::size_t completed_reads{};
  std::size_t fat_files{};
  std::size_t fat_directories{};
  std::size_t bcd_bytes{};
  std::size_t bcd_keys{};
  std::size_t bcd_values{};
  bool uncompared_log{};
  bool ntfs_inputs{};
  bool winre_registration{};
};
// Bounded value evidence from the same captured ESP and caller-owned VSS set.
// The three file slots are ReAgent.xml, Winre.wim and boot.sdi in that order.
// It contains no handle or independent authority to reopen a snapshot.
using EspNtfsEvidence = ytec::vssrequester::EspNtfsEvidence;
enum class CaptureMode {single_pass, compare_second_pass};

// A diagnostic capture into a packed buffer in range order. On failure,
// destination is untouched. The path and ranges remain valid and immutable,
// and destination stays exclusively borrowed through return.
// Only cancellation and progress observation are cross-thread.
AcquisitionReceipt read_acquisition(const wchar_t* path,
    std::span<const ReadRange> ranges, std::span<std::byte> destination,
    Control& control, std::uint32_t timeout_ms = 120000,
    std::size_t allocation_fault = 0, CaptureMode mode = CaptureMode::single_pass) noexcept;

// Recheck the exact opened handle before, between and after the two passes.
// Captured sectors never leave the owning frame.
AcquisitionReceipt read_bound_esp(
    const ytec::vssrequester::detail::EspSourceObservation& expected, Control& control,
    std::wstring_view source_alias = {},
    const ytec::vssrequester::detail::EspNtfsSnapshotSet* ntfs = nullptr) noexcept;

// Diagnostic export of a verified ESP capture. The destination must have the
// exact partition length and remains untouched on any acquisition failure.
// When requested, retained_bcd receives the verified BCD bytes from this same
// capture. When requested, ntfs_evidence contains the three same-set file
// lengths/hashes and checked GPT registration. All outputs remain untouched on
// failure. This does not grant product copy authority or retain NTFS handles.
AcquisitionReceipt read_bound_esp_into(
    const ytec::vssrequester::detail::EspSourceObservation& expected,
    std::span<std::byte> destination, Control& control,
    std::wstring_view source_alias = {},
    const ytec::vssrequester::detail::EspNtfsSnapshotSet* ntfs = nullptr,
    std::vector<std::byte>* retained_bcd = nullptr,
    EspNtfsEvidence* ntfs_evidence = nullptr) noexcept;
}
