#pragma once

#include "ytec/bootrepair/winre_bcd.h"
#include "ytec/bootrepair/winre_metadata_windows.h"
#include "ytec/bootrepair/winre_xml.h"
#include "ytec/bootrepair/clone_source_winre.h"

namespace ytec::bootrepair {
struct WindowsWinReBcdStageRequest final {
  std::array<std::byte,16> transaction_id{};
  clonecore::StableDiskIdentity target;
  // Order: existing BCD parent, Windows volume root, Recovery volume root.
  // The two root bindings must have an empty relative_directory. All three
  // volumes must belong to the same independently reviewed non-system target.
  std::array<WinReMetadataDirectoryBinding,3> directories;
  WinReMetadataFile reviewed_bcd;
  // Logical identifiers come from the reviewed layout, never from the hive.
  // Native volume strings are derived again from the held volume GUID roots.
  WinReBcdStageRequest logical;
};
class IWindowsWinReBcdStage {
 public:
  virtual ~IWindowsWinReBcdStage() = default;
  [[nodiscard]] virtual const WinReBcdStagePlan& plan() const noexcept = 0;
  [[nodiscard]] virtual const WinReMetadataFile& prior() const noexcept = 0;
  [[nodiscard]] virtual const WinReMetadataFile& replacement() const noexcept = 0;
  [[nodiscard]] virtual const std::wstring& stage_path() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
// Creates a fresh protected .ytec-winre-<tx>-BCD.work directory and its BCD
// using CREATE_NEW, from the exact held reviewed BCD. After sealing, transfers
// only that same object to .ytec-winre-<tx>-BCD.new without replacement. Holds
// target volumes/ancestors and keeps live BCD unchanged. Work directories and
// failed partials are preserved; foreign sidecar logs are never adopted.
// Uses only the current System32 Microsoft-signed BCDEdit with /store on every
// fixed command, revalidates the physical/logical bindings around each child,
// then seals, flushes and hashes the same object. Failures retain owned partial
// stages; no live rename, deletion, journal adoption, XML/WIM/SDI preparation or
// WinRE enable/boot is performed. Retain this context until explicit ownership
// transfer below; the guard must outlive the resulting publication context.
// This initial native backend requires NTFS staging;
// FAT32 destination publication remains a separate required integration step.
// Injected process runners must retain their child until terminal completion.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsWinReBcdStage>>
prepare_windows_winre_bcd_stage(const WindowsWinReBcdStageRequest& request,
    IWinReRegistrationTargetGuard& guard,IExecutableTrustVerifier& trust,
    IProcessRunner& terminal_runner);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsWinReBcdStage>>
prepare_windows_winre_bcd_stage(const WindowsWinReBcdStageRequest& request,
    IWinReRegistrationTargetGuard& guard);

// Consumes the native prepared context on every path, preserving all files on
// failure. On success moves its exact BCD handles into the publication session
// without closing/reopening them, retains its physical/ancestor bindings, and
// acquires only the independently prepared XML role. The same guard, target,
// transaction, BCD parent and full reviewed BCD identities must agree. Only a
// native context returned by prepare_windows_winre_bcd_stage is accepted.
// XML content preparation/WIM/SDI and restart admission remain caller duties.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>
handoff_windows_winre_bcd_stage(std::unique_ptr<IWindowsWinReBcdStage> stage,
    const WinReMetadataPlan& plan,const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard);

struct WindowsWinRePreparedMetadata final {
  WinReMetadataPlan plan;
  std::unique_ptr<IWindowsWinReMetadataTransaction> transaction;
};

struct WindowsClonedWinRePreparationRequest final {
  std::array<std::byte,16> transaction_id{};
  clonecore::StableDiskIdentity target;
  // Existing BCD parent, Windows volume root, recovery volume root. Exact
  // independent target bindings; no caller-supplied file hashes or paths.
  std::array<WinReMetadataDirectoryBinding,3> directories;
  WinReBcdStageRequest logical;
  // Source policy and optional held-snapshot content summary. Product finalizers
  // require that summary while the owning source context remains alive. Legacy
  // preparation-only diagnostics may omit it; neither form grants authority.
  CloneSourceWinReState source;
};

// Enabled-source exact-layout clone preparation. Reviews only fixed BCD/XML/
// WIM/SDI leaves through physically bound, read-only handles, then reacquires
// exact identities/hashes using the existing retaining contexts. Derives the
// literal old XML from that held snapshot, prepares BCD/XML without live-name
// moves, and keeps payload/physical/ancestor holds in the returned transaction.
// Unknown/Disabled source is rejected before I/O. This is NTFS-only preparation,
// not publication, Enabled/boot proof or restart admission. Supplied source
// content must match all three physically held target inputs before staging.
// Caller must own the confirmed clone operation and outlive it with the guard.
[[nodiscard]] clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_cloned_winre_metadata(const WindowsClonedWinRePreparationRequest& request,
    IWinReRegistrationTargetGuard& guard);
// Consumes both native contexts on every path. Binds XML to the held Windows
// volume's Windows\System32\Recovery and WIM/SDI to the held recovery volume
// and BCD directory. Derives target XML fields from the physically verified BCD
// plan, creates a fresh protected transaction .new XML, flushes and reads it
// back, then transfers the same BCD/stage handles into a publication context.
// The original XML is upgraded for rename/flush using a continuous identity
// hold and exact identity/hash revalidation before use; it is never edited.
// WIM/SDI and all physical/ancestor holds survive throughout publication and
// rollback. Existing stages/backups are never adopted or replaced. Failure
// retains owned partial stages. Does not move live names, create a journal,
// register WinRE, establish restart authority, or prove WIM/SDI bootability.
// The same guard must outlive the returned transaction. NTFS backend only.
[[nodiscard]] clonecore::Result<WindowsWinRePreparedMetadata>
prepare_windows_winre_metadata_pair(std::unique_ptr<IWindowsWinReBcdStage> stage,
    std::unique_ptr<IWindowsWinReRecoveryInputs> inputs,
    const WinReXmlBinding& expected_before,IWinReRegistrationTargetGuard& guard);
}  // namespace ytec::bootrepair
