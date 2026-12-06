#pragma once

#include "ytec/bootrepair/winre_metadata_transaction.h"
#include "ytec/bootrepair/standalone_repair.h"
#include "ytec/bootrepair/bcd_store_set.h"
#include "ytec/bootrepair/esp_bcd_xml_transaction.h"

#include <vector>

namespace ytec::bootrepair {

struct WinReMetadataDirectoryBinding final {
  // Exact Volume GUID root, not a drive letter or a mount-point alias.
  std::wstring volume_name;
  BootRepairVolumeLocation location;
  std::uint64_t volume_serial_number{};
  // Existing non-reparse directory, relative to that volume root.
  std::wstring relative_directory;
};

// Read-only observation at preparation time. A later writer must recheck before
// launching BCDBoot. This does not reserve any name or grant write authority.
[[nodiscard]] clonecore::Status verify_windows_recovery_boot_workspace(
    const clonecore::StableDiskIdentity& target, const EspBcdXmlTargetBinding& layout,
    const std::wstring& windows_volume, const std::wstring& recovery_volume,
    IWinReRegistrationTargetGuard& guard);

struct WindowsEspBcdStoreMembersRequest final {
  clonecore::StableDiskIdentity target;
  // Existing FAT32 ESP Volume GUID root and exact EFI\\Microsoft\\Boot parent.
  WinReMetadataDirectoryBinding directory;
};

// Read-only target evidence. Retains the exact volume, ancestor directories,
// and all present BCD/LOG file handles. Missing LOG roles are rechecked for
// absence; no write or delete sharing is granted. This proves neither one
// logical BCD generation nor permission to publish new boot metadata.
class IWindowsEspBcdStoreMembers {
 public:
  virtual ~IWindowsEspBcdStoreMembers() = default;
  [[nodiscard]] virtual const BcdStoreMemberSet& members() const noexcept = 0;
  // Bounded bytes from the retained BCD handle after all four roles and the
  // physical guard revalidate. The returned copy grants no edit authority.
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> bcd_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};

[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_esp_bcd_store_members(
    const WindowsEspBcdStoreMembersRequest& request,
    IWinReRegistrationTargetGuard& guard);

// Requires BCDBoot to address both reviewed volumes by stable identities.
// A drive-letter-only backend refuses before opening the workspace for writes.
// A successful call returns the four generated BCD members with their original handles held.
// Any partial output remains on that target; an occupied workspace cannot be adopted or retried.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
provision_windows_recovery_boot_workspace(
    const clonecore::StableDiskIdentity& target, const EspBcdXmlTargetBinding& layout,
    const std::wstring& windows_volume, const std::wstring& recovery_volume,
    const CloneSourceWinReSnapshotContent& source, IWinReRegistrationTargetGuard& guard);

// Read-only hold of the four BCDBoot outputs on a separately owned FAT32 GPT
// basic-data work disk. Only its FAT32 basic-data partition and an optional
// non-overlapping Microsoft reserved partition are accepted. This
// does not prove BCDBoot provenance, authorize copying to the target ESP, or
// grant publication authority. Call only after the signed BCDBoot and all
// private BCDEdit commands have finished; keep the guard and hold alive.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_fat32_bcd_scratch_members(
    const WindowsEspBcdStoreMembersRequest& request,
    IWinReRegistrationTargetGuard& guard);

// Read-only hold of BCDBoot's four BCD/LOG outputs on the cloned target's
// own NTFS Recovery partition. The reviewed ESP, Windows and Recovery extents
// must belong to that one target GPT. This does not grant an ESP edit or live
// publication; the owner and guard must remain alive through a later handoff.
struct WindowsTargetRecoveryBcdScratchRequest final {
  WindowsEspBcdStoreMembersRequest recovery;
  EspBcdXmlTargetBinding reviewed_target;
};
[[nodiscard]] clonecore::Status
validate_windows_target_recovery_bcd_scratch_request(
    const WindowsTargetRecoveryBcdScratchRequest& request);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdStoreMembers>>
open_windows_target_recovery_bcd_scratch_members(
    const WindowsTargetRecoveryBcdScratchRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

struct WindowsEspBcdWorkCopyRequest final {
  std::array<std::byte,16> transaction_id{};
  WindowsEspBcdStoreMembersRequest scratch;
  WindowsEspBcdStoreMembersRequest target;
};

struct WindowsTargetRecoveryBcdWorkCopyRequest final {
  std::array<std::byte,16> transaction_id{};
  WindowsTargetRecoveryBcdScratchRequest scratch;
  WindowsEspBcdStoreMembersRequest target;
};
[[nodiscard]] clonecore::Status
validate_windows_target_recovery_bcd_work_copy_request(
    const WindowsTargetRecoveryBcdWorkCopyRequest& request);

struct WindowsEspBcdTemplateSeedRequest final {
  std::array<std::byte,16> transaction_id{};
  WindowsEspBcdStoreMembersRequest target;
  // Existing NTFS target Windows volume root. The native owner opens the
  // fixed Windows\\System32\\Config\\BCD-Template below this root.
  WinReMetadataDirectoryBinding windows_root;
  EspBcdXmlTargetBinding reviewed_target;
};

// Pure admission for a target-only private BCD-Template seed. The real owner
// must still reidentify the disk and volumes, hold the template and prior live
// BCD, copy through exact handles, run signed BCDEdit and verify all four LOG
// roles before any five-role publication can be attempted.
[[nodiscard]] clonecore::Status validate_windows_esp_bcd_template_seed_request(
    const WindowsEspBcdTemplateSeedRequest& request);

class IWindowsEspBcdTemplateSeed {
 public:
  virtual ~IWindowsEspBcdTemplateSeed() = default;
  [[nodiscard]] virtual const WindowsEspBcdTemplateSeedRequest& reviewed_request() const noexcept = 0;
  [[nodiscard]] virtual const std::wstring& seed_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& prior_live_members() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> template_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};

// Copies held target Windows BCD-Template bytes to one fresh directory on the
// same target ESP. This creates only an immutable BCD seed; no LOG sidecars,
// BCDEdit, live rename, WinRE registration or publication is authorized.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateSeed>>
prepare_windows_esp_bcd_template_seed(
    const WindowsEspBcdTemplateSeedRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

// Copies the four held BCDBoot scratch outputs to fresh, private names in the
// target ESP. Retains both disks, the prior target live store, and copied files.
// No live name, BCD graph, EFI variable, or journal is modified. The returned
// copy is immutable evidence; a later separately reviewed step must own edits.
class IWindowsEspBcdWorkCopy {
 public:
  virtual ~IWindowsEspBcdWorkCopy() = default;
  // Immutable creation request, retained for an exact native edit handoff.
  [[nodiscard]] virtual const WindowsEspBcdWorkCopyRequest& reviewed_request() const noexcept = 0;
  [[nodiscard]] virtual const std::wstring& work_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& copied_members() const noexcept = 0;
  // Bounded bytes from the retained BCD handle, checked against the sealed
  // member digest and both disk guards. LOG logical generation is not inferred.
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> bcd_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};

[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>
prepare_windows_esp_bcd_work_copy(
    const WindowsEspBcdWorkCopyRequest& request,
    IWinReRegistrationTargetGuard& scratch_guard,
    IWinReRegistrationTargetGuard& target_guard);
// Same-target Recovery NTFS to ESP private copy. Retains the NTFS scratch,
// prior live ESP and copied FAT32 four-role set under one target guard. The
// separate-disk FAT32 factory above keeps its original refusal contract.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdWorkCopy>>
prepare_windows_target_recovery_bcd_work_copy(
    const WindowsTargetRecoveryBcdWorkCopyRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

// Begins a fresh, same-process private edit directory on the reviewed target
// ESP. Consumes the exact native four-role work copy, retains its scratch and
// target holds, and copies each role without replacing an existing name.
// This initial context is an immutable preimage hold. It runs no BCDEdit,
// changes no live name, and grants no publication or boot authority. The
// target guard must outlive the context. Failed partials remain for diagnosis.
struct WindowsEspBcdTargetRoles final {
  EspBcdXmlTargetBinding target;
  // Order: target ESP, Windows, recovery. Resolved only from held Volume GUIDs.
  std::array<std::wstring,3> native_volumes;
};
class IWindowsEspBcdPrivateEdit {
 public:
  virtual ~IWindowsEspBcdPrivateEdit() = default;
  [[nodiscard]] virtual const std::wstring& edit_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& original_members() const noexcept = 0;
  // Adds held NTFS Windows/recovery roots to the existing ESP hold and checks
  // one independently reidentified target GPT against the owning operation's
  // reviewed roles. Rebinding a different target or roots is refused. The
  // result is evidence for later planning, not permission to run BCDEdit.
  [[nodiscard]] virtual clonecore::Result<WindowsEspBcdTargetRoles>
  bind_target_roles(const std::array<WinReMetadataDirectoryBinding,2>& roots,
      const EspBcdXmlTargetBinding& reviewed) = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdPrivateEdit>>
begin_windows_esp_bcd_private_edit(
    std::unique_ptr<IWindowsEspBcdWorkCopy> work_copy,
    IWinReRegistrationTargetGuard& target_guard);

// Makes a fresh same-target FAT32 .run directory from the held immutable
// private edit. Retains the exact .edit/work/scratch/live holds and verified
// ESP/Windows/recovery roles. This is a sealed preimage for a later signed
// BCDEdit executor; no child, live rename, or WinRE registration runs here.
// A foreign .run name is refused without adoption or replacement. Failed
// partial copies remain for diagnosis, and the target guard must outlive it.
class IWindowsEspBcdRunCopy {
 public:
  virtual ~IWindowsEspBcdRunCopy() = default;
  [[nodiscard]] virtual const std::wstring& run_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& copied_members() const noexcept = 0;
  [[nodiscard]] virtual const WindowsEspBcdTargetRoles& target_roles() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> bcd_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdRunCopy>>
prepare_windows_esp_bcd_run_copy(
    std::unique_ptr<IWindowsEspBcdPrivateEdit> private_edit,
    IWinReRegistrationTargetGuard& target_guard);

struct WindowsEspBcdExecutionRequest final {
  // Must name the held scratch GPT basic partition and the already bound
  // target Windows/ESP roles. The native executor rederives all three.
  UefiWindowsRebindRequest rebind;
  // Fresh IDs for the private target WinRE graph; the bounded BCD parser
  // refuses either ID if it already appears in the held input.
  std::wstring new_recovery_guid;
  std::wstring new_options_guid;
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};
struct WindowsTargetRecoveryBcdExecutionRequest final {
  // The exact three same-target GPT roles, including native names obtained
  // from held volumes. This path never accepts a separate FAT32 scratch disk.
  UefiTargetRecoveryScratchRequest scratch;
  std::wstring new_recovery_guid;
  std::wstring new_options_guid;
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};
// Retains the immutable .run preimage and the same target roles while signed
// System32 BCDEdit edits a separate .exec four-role copy. Every child is
// bracketed by physical, file-ID and complete member-state checks. The final
// BCD/LOG set is flushed, sealed and parsed without BCDEdit /enum. No live
// name, XML, firmware entry, or WinRE registration is changed.
class IWindowsEspBcdEditedStore {
 public:
  virtual ~IWindowsEspBcdEditedStore() = default;
  [[nodiscard]] virtual const std::wstring& edit_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& members() const noexcept = 0;
  [[nodiscard]] virtual const WinReBcdStagePlan& winre_plan() const noexcept = 0;
  [[nodiscard]] virtual const WindowsEspBcdTargetRoles& target_roles() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> bcd_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsEspBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& terminal_runner);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsEspBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsTargetRecoveryBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& terminal_runner);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_edited_store(
    std::unique_ptr<IWindowsEspBcdRunCopy> run_copy,
    const WindowsTargetRecoveryBcdExecutionRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

// A separate mutable copy of the target-only BCD-Template seed. The source
// template and live BCD/LOG holds remain immutable. The owner runs only signed
// System32 BCDEdit against its private /store, then seals all four BCD/LOG
// roles and checks the new Windows loader against the reviewed target GPT.
// This is not a WinRE registration or a five-role publication authority.
class IWindowsEspBcdTemplateBoundStore {
 public:
  virtual ~IWindowsEspBcdTemplateBoundStore() = default;
  [[nodiscard]] virtual const std::wstring& edit_directory() const noexcept = 0;
  [[nodiscard]] virtual const BcdStoreMemberSet& members() const noexcept = 0;
  [[nodiscard]] virtual const UefiPrivateTemplatePlan& plan() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Result<std::vector<std::byte>> bcd_snapshot() = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateBoundStore>>
prepare_windows_esp_bcd_template_bound_store(
    std::unique_ptr<IWindowsEspBcdTemplateSeed> seed,
    const UefiPrivateTemplateRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& terminal_runner);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdTemplateBoundStore>>
prepare_windows_esp_bcd_template_bound_store(
    std::unique_ptr<IWindowsEspBcdTemplateSeed> seed,
    const UefiPrivateTemplateRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

struct WindowsEspBcdTemplateWinReRequest final {
  // Existing NTFS target recovery volume root. It must match the same GPT
  // recovery extent already reviewed by the private seed.
  WinReMetadataDirectoryBinding recovery_root;
  std::wstring new_recovery_guid;
  std::wstring new_options_guid;
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};
// Consumes a sealed target-only private BCD owner and adds an Enabled WinRE
// graph to that same private store with signed BCDEdit. No live BCD, XML,
// firmware state or five-role publication is changed.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_template_winre_store(
    std::unique_ptr<IWindowsEspBcdTemplateBoundStore> bound,
    const WindowsEspBcdTemplateWinReRequest& request,
    IWinReRegistrationTargetGuard& target_guard,
    IExecutableTrustVerifier& trust,IProcessRunner& terminal_runner);
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdEditedStore>>
prepare_windows_esp_bcd_template_winre_store(
    std::unique_ptr<IWindowsEspBcdTemplateBoundStore> bound,
    const WindowsEspBcdTemplateWinReRequest& request,
    IWinReRegistrationTargetGuard& target_guard);

// Fresh, same-process FAT32 ESP journal only. The caller must separately own
// all five staged/live files and the source operation. This factory does not
// adopt a journal after restart or authorize a live BCD/LOG/XML rename.
[[nodiscard]] clonecore::Result<std::unique_ptr<IEspBcdXmlRecordStore>>
open_windows_esp_bcd_xml_record_store(
    const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& directory,
    IWinReRegistrationTargetGuard& guard);

// Read the fixed journal after its owner has closed. Supply the original plan
// and FAT file ID from the owning operation, and freshly rebound target/ESP.
// The result describes the journal only. No writable handles, flush, repair
// session, VSS continuation or durability proof are returned.
[[nodiscard]] clonecore::Result<EspBcdXmlRecordState> inspect_windows_esp_bcd_xml_journal(
    const EspBcdXmlPreparation& expected,
    const std::array<std::byte,16>& recorded_journal_id,
    const clonecore::StableDiskIdentity& target,
    const WinReMetadataDirectoryBinding& directory,
    IWinReRegistrationTargetGuard& guard);

// Same-process held file session for an independently prepared five-role set.
// The ESP binding is FAT32 EFI\\Microsoft\\Boot; the XML binding is NTFS
// Recovery\\WindowsRE on the reviewed Windows or recovery partition. No file
// is created, deleted or renamed by opening this context. It grants no product
// publication permission without a separately owned operation and record.
[[nodiscard]] clonecore::Result<std::unique_ptr<IEspBcdXmlSession>>
open_windows_esp_bcd_xml_session(
    const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,2>& directories,
    IWinReRegistrationTargetGuard& guard);

// Same-process v2 session. Directory order is ESP, Windows, Recovery.
// Requires both NTFS XML pairs, each on its own reviewed partition.
[[nodiscard]] clonecore::Result<std::unique_ptr<IEspBcdXmlSession>>
open_windows_esp_bcd_xml_session(
    const EspBcdXmlPreparation& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding,3>& directories,
    IWinReRegistrationTargetGuard& guard);

struct WindowsWinReRecoveryInputsRequest final {
  clonecore::StableDiskIdentity target;
  // Existing XML parent and existing WIM/SDI parent, on the reviewed target.
  std::array<WinReMetadataDirectoryBinding, 2> directories;
  // Fixed leaf names/order: ReAgent.xml, Winre.wim, boot.sdi.
  std::array<WinReMetadataFile, 3> reviewed;
  // Only for an owned BCD/XML handoff. Each XML hold shares write/delete so
  // the exclusive publication session can open before this hold is released.
  // WIM/SDI remain read-only with read-only sharing.
  bool publication_handoff{};
};

// Retains the exact three read-only objects and all ancestor/volume handles.
// By default no write/delete sharing is granted. An explicit handoff request
// permits it for XML only; identity, namespace and content remain checked.
// Hashes are checked on acquisition;
// revalidate checks the retained identities, metadata, names and physical
// bindings without repeatedly hashing a potentially large WIM. The guard must
// outlive this context and independently revalidate the reviewed target layout.
// This is input ownership, not WIM validity, XML GUID interpretation, restart
// admission, WinRE registration or permission to publish metadata.
class IWindowsWinReRecoveryInputs {
 public:
  virtual ~IWindowsWinReRecoveryInputs() = default;
  [[nodiscard]] virtual std::span<const std::byte> xml_snapshot() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};

// Opens only existing NTFS files on a non-system, online, writable fixed target.
// Bounded lengths: XML 1..64KiB, WIM 1..32GiB, SDI 1..64MiB. Reparse points,
// hardlinks, changed reviewed objects and aliases between roles fail closed.
// Reads/hashes through the same handles it retains; never mounts, writes,
// launches a process, changes disk attributes, or reopens a released input.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsWinReRecoveryInputs>>
open_windows_winre_recovery_inputs(const WindowsWinReRecoveryInputsRequest& request,
    IWinReRegistrationTargetGuard& guard);

// Requires the native sealed FAT32 stage and native NTFS recovery holds from
// the same target guard, plus an independently owned active source VSS set.
// Also opens the dedicated target Recovery XML when the source has one, or
// verifies its absence. Compares XML/WIM/SDI and rewrites each XML in memory,
// and checks that XML against the sealed target BCD graph. Caller must keep
// both guards and all contexts alive; this creates no file or publication
// authority. The source guard must itself verify the active VSS generation.
[[nodiscard]] clonecore::Result<PreparedWinReXmlDocuments>
prepare_windows_esp_bcd_xml_documents(
    IWindowsEspBcdEditedStore& stage,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWindowsWinReRecoveryInputs& target_recovery,
    IWinReRegistrationTargetGuard& target_guard);

// Compatibility entry point for sources with a single registration document.
[[nodiscard]] clonecore::Result<std::vector<std::byte>>
prepare_windows_esp_bcd_xml_from_owned_snapshot(
    IWindowsEspBcdEditedStore& stage,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWindowsWinReRecoveryInputs& target_recovery,
    IWinReRegistrationTargetGuard& target_guard);

// Retains the sealed .exec stage, copied target recovery inputs and all fresh
// .new files under their real FAT32/NTFS parents. No live name is renamed and
// no transaction record is created. The source context and both guards must
// outlive the returned hold; this is preparation only, not publication.
class IWindowsEspBcdXmlStagedPair {
 public:
  virtual ~IWindowsEspBcdXmlStagedPair() = default;
  [[nodiscard]] virtual const EspBcdXmlPreparation& preparation() const noexcept = 0;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlStagedPair>>
prepare_windows_esp_bcd_xml_staged_pair(
    std::unique_ptr<IWindowsEspBcdEditedStore> stage,
    std::unique_ptr<IWindowsWinReRecoveryInputs> target_recovery,
    ICloneSourceWinReSnapshot& source,
    const CloneSourceWinReSnapshotContent& source_content,
    std::wstring_view active_snapshot_set_id,
    const CloneSourceSnapshotGuard& source_guard,
    IWinReRegistrationTargetGuard& target_guard);

// Transfers the native BCD/LOG and one or two XML stages to publication handles while
// the original live and staged handles are still retained and revalidated.
// The source context, source guard dependencies and target guard must outlive
// this object. Opening creates no journal and does not rename any live file.
// publish() is single-use and retains the active source set through every
// transaction guard callback, including rollback.
class IWindowsEspBcdXmlOwnedPublication {
 public:
  virtual ~IWindowsEspBcdXmlOwnedPublication() = default;
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
  [[nodiscard]] virtual clonecore::Result<EspBcdXmlReport> publish() = 0;
};
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>
open_windows_esp_bcd_xml_owned_publication(
    std::unique_ptr<IWindowsEspBcdXmlStagedPair> staged,
    IWinReRegistrationTargetGuard& target_guard);

// Product handoff for a BCD generated on the reviewed target's own Recovery
// partition and edited privately on its ESP. The VSS owner and target mounts come from
// the controller that holds the copy, independently of the staged object.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsEspBcdXmlOwnedPublication>>
open_windows_target_recovery_boot_publication(
    std::unique_ptr<IWindowsEspBcdXmlStagedPair> staged,
    ICloneSourceWinReSnapshot& source, std::wstring_view active_set,
    const EspBcdXmlTargetBinding& target,
    const std::array<std::wstring,3>& volume_names,
    IWinReRegistrationTargetGuard& target_guard);

// Caller supplies a trusted operation plan and independently reviewed target
// locations. The guard must outlive the session and reidentify the stable
// target and layout. Both bindings must belong to that same target disk.
// Native reidentification additionally binds each extent to target and rejects
// the current system disk and unknown/offline/read-only/removable target states.
// Renumbered targets require a new reviewed binding; an old number is not used.
// This opens only existing files/directories. It does not create, edit or
// delete file contents. Live names are BCD and ReAgent.xml; stage/backup names
// are .ytec-winre-<32 lowercase transaction hex>-<live>.new/.old.
// Keeps target volume, ancestor directories and exact files open throughout.
// No source, process, registry, mount or disk-attribute changes are performed.
[[nodiscard]] clonecore::Result<std::unique_ptr<IWinReMetadataSession>>
open_windows_winre_metadata_session(
    const WinReMetadataPlan& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding, 2>& directories,
    IWinReRegistrationTargetGuard& guard);

// A single-process publication context. Its record store may CREATE_NEW one
// fixed transaction-derived journal beside BCD, retain its exact handle, and
// append one terminal record. It never adopts a pre-existing journal, even if
// its bytes and plan match. Ownership comes from this context's creation, not
// from CRC or target content. The guard must outlive the whole context.
// This is NOT a persistent restart-recovery admission API; that requires an
// independently trusted owning-operation checkpoint and storage binding.
class IWindowsWinReMetadataTransaction : public IWinReMetadataSession {
 public:
  [[nodiscard]] virtual IWinReMetadataRecordStore& record_store() noexcept = 0;
};

[[nodiscard]] clonecore::Result<std::unique_ptr<IWindowsWinReMetadataTransaction>>
open_windows_winre_metadata_transaction(
    const WinReMetadataPlan& plan,
    const clonecore::StableDiskIdentity& target,
    const std::array<WinReMetadataDirectoryBinding, 2>& directories,
    IWinReRegistrationTargetGuard& guard);

}  // namespace ytec::bootrepair
