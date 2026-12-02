#pragma once

#include "ytec/bootrepair/winre_registration.h"

#include <array>
#include <optional>

namespace ytec::bootrepair {

enum class WinReMetadataRole : std::uint8_t { bcd, xml };
enum class WinReMetadataPosition : std::uint8_t { live, staged, backup };

struct WinReMetadataFile final {
  BcdStoreFileIdentity identity;
  WinReImageSha256 sha256{};
};

struct WinReMetadataReplacement final {
  std::optional<WinReMetadataFile> prior;
  WinReMetadataFile replacement;
};

struct WinReMetadataPlan final {
  std::array<std::byte, 16> transaction_id{};
  // Order: BCD, ReAgent.xml. A missing prior means live must remain absent
  // after rollback, not that a path may be overwritten or deleted blindly.
  std::array<WinReMetadataReplacement, 2> files;
};

// Pure bounded identity/range/uniqueness checks shared by transactions and
// record encoding. This does not establish target ownership or authority.
[[nodiscard]] clonecore::Status validate_winre_metadata_plan(const WinReMetadataPlan& plan);

using WinReMetadataSnapshot =
    std::array<std::array<std::optional<WinReMetadataFile>, 3>, 2>;

enum class WinReMetadataRecordState : std::uint8_t {
  prepared, committed, rolled_back,
};

struct WinReMetadataRecord final {
  WinReMetadataPlan plan;
  WinReMetadataRecordState state{WinReMetadataRecordState::prepared};
  bool durability_verified{};
};

// Platform boundary: owns the exact target parent and file handles for its
// entire lifetime, rejects reparse/hard-link/foreign objects, denies competing
// writes/deletion, and maps only the reviewed role/position paths. Observation
// hashes the held objects; move is no-replace using the verified source handle.
// A failed move may already have taken effect: callers must observe again.
// ChangeTime may change on an owned rename; the session must recheck the held
// object/content and its current identity rather than demand a pre-rename time.
// All I/O must be terminal before a method returns or throws.
// flush_owned must durably flush the held files and independently bound target
// filesystems, never the source. No path is accepted by this orchestration API.
class IWinReMetadataSession {
 public:
  virtual ~IWinReMetadataSession() = default;
  [[nodiscard]] virtual clonecore::Result<WinReMetadataSnapshot> observe() = 0;
  [[nodiscard]] virtual clonecore::Status move_no_replace(
      WinReMetadataRole role, WinReMetadataPosition from,
      WinReMetadataPosition to, const WinReMetadataFile& expected) = 0;
  [[nodiscard]] virtual clonecore::Status flush_owned() = 0;
};

// Must persist the exact immutable plan before any live-file move and hold
// exclusive ownership of its record. Successful writes require durable flush;
// read returns an independently verified record, nullopt only when absent.
// durability_verified requires persistence of this exact held record to have
// been established, including after an ambiguous write/flush failure. Cached
// visibility alone is not proof. The store must successfully reestablish and
// verify durability or return failure/a record with the proof flag false.
// Write failure is ambiguous until a subsequent read proves the state. The
// platform must bind recovery to the owning operation and reviewed target;
// an arbitrary record found on an untrusted cloned filesystem is not authority.
class IWinReMetadataRecordStore {
 public:
  virtual ~IWinReMetadataRecordStore() = default;
  [[nodiscard]] virtual clonecore::Status create_prepared(const WinReMetadataPlan& plan) = 0;
  [[nodiscard]] virtual clonecore::Result<std::optional<WinReMetadataRecord>> read() = 0;
  [[nodiscard]] virtual clonecore::Status set_terminal(
      const WinReMetadataPlan& plan, WinReMetadataRecordState state) = 0;
};

enum class WinReMetadataOutcome : std::uint8_t {
  committed, rolled_back, recovery_incomplete,
};

struct WinReMetadataReport final {
  WinReMetadataOutcome outcome{WinReMetadataOutcome::recovery_incomplete};
  bool prepared_record_verified{};
  bool replacement_pair_verified{};
  bool original_pair_verified{};
  bool terminal_record_verified{};
  std::uint32_t target_revalidations{};
  std::optional<clonecore::Error> primary_failure;
  std::optional<clonecore::Error> recovery_failure;
};

// Outcome and terminal_record_verified describe the proven final state.
// A status error may be retained even when independent readback proves that
// the terminal write succeeded; it must not authorize reversing a commit.
// Pair flags are cleared before another mutation or after identity loss.

// Validates the reviewed plan and all initial objects before creating a durable
// preparation record. Publishes BCD then XML. On failure it observes the actual
// state and restores XML then BCD. Backups and new stages are retained; cleanup
// is a later owner-controlled step. Pre-mutation validation returns Result
// failure; once preparation may exist, the report describes the proven state.
[[nodiscard]] clonecore::Result<WinReMetadataReport> publish_winre_metadata_pair(
    const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard);

// Reopens only a record bound to this exact plan. Prepared states roll back;
// committed/rolled-back states are verified rather than reversed. All role
// states are classified before the first recovery move. Unknown/foreign states
// fail closed, preserving objects for a later verified recovery.
[[nodiscard]] clonecore::Result<WinReMetadataReport> recover_winre_metadata_pair(
    const WinReMetadataPlan& plan, IWinReMetadataSession& session,
    IWinReMetadataRecordStore& records, IWinReRegistrationTargetGuard& guard);

}  // namespace ytec::bootrepair
