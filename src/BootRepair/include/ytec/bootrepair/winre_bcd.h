#pragma once

#include "ytec/bootrepair/bcd_device.h"
#include "ytec/bootrepair/bcdboot.h"

namespace ytec::bootrepair {
// Independently reviewed logical expectations, never authority inferred from BCD.
struct WinReBcdBinding final {
  std::wstring windows_loader_guid;
  std::wstring recovery_loader_guid;
  std::wstring ramdisk_options_guid;
  BcdPartitionReference windows_partition;
  BcdPartitionReference recovery_partition;
  BcdBootFirmware firmware{BcdBootFirmware::bios};
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};

struct WinReBcdSourceRequest final {
  // Literal registration GUID from separately retained/validated source XML.
  // Partition references come from the independently reviewed source layout.
  std::wstring recovery_loader_guid;
  BcdPartitionReference windows_partition;
  BcdPartitionReference recovery_partition;
  BcdBootFirmware firmware{BcdBootFirmware::bios};
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};

// Selects one normal Windows loader in immutable BCD bytes and validates its
// Enabled recovery graph against the XML registration GUID and reviewed full
// partition references. Returned GUIDs identify logical objects only. No path
// Native recovery systemroot REG_SZ may have exactly one extra zero WCHAR;
// this source-only representation does not relax canonical target readback.
// is opened and no physical, VSS-epoch, publication or restart authority is
// inferred. Caller must retain the source files and bind XML/BCD to one epoch.
[[nodiscard]] clonecore::Result<WinReBcdBinding> inspect_enabled_source_winre_bcd(
    std::span<const std::byte> snapshot,const WinReBcdSourceRequest& request);

// Pure counterpart for bytes read through the caller's exact held file handle.
// The caller keeps this <=16 MiB snapshot immutable for the entire call. No
// pathname is reopened, no registry is loaded and no target authority is added.
[[nodiscard]] clonecore::Status validate_winre_bcd_bindings(
    std::span<const std::byte> snapshot,const WinReBcdBinding& expected);

// Reads one <=16 MiB standalone hive once, without loading it into the registry.
// Validates the explicit Windows/recovery/options binding subgraph against that
// same immutable byte snapshot: object roles, device/osdevice, recovery sequence,
// enable/WinPE flags, loader/systemroot paths and WIM/SDI references. Unknown
// profiles fail closed. Does not evaluate every inherited setting, boot manager,
// XML/WIM/SDI file contents, physical target or bootability; the caller must hold
// and reidentify the real target/files and publish the coherent staged result.
[[nodiscard]] clonecore::Status validate_winre_bcd_bindings_from_hive(
    const std::wstring& hive_path,const WinReBcdBinding& expected);

struct UefiWindowsRebindRequest final {
  // BCDBoot must have used the cloned target Windows directory. Its output
  // selects that Windows partition and the separate FAT32 work disk's system
  // partition; the final ESP belongs to the same reviewed target GPT disk.
  BcdGptPartitionReference scratch_esp;
  BcdGptPartitionReference target_windows;
  BcdGptPartitionReference target_esp;
  std::wstring target_windows_native_volume;
  std::wstring target_esp_native_volume;
};
struct UefiWindowsRebindPlan final {
  std::wstring windows_loader_guid;
  std::optional<std::wstring> resume_loader_guid;
  // Private /store executor must prepend its exact held BCD path on every call.
  std::vector<std::vector<std::wstring>> command_tails;
};

// Selects one normal target Windows loader in immutable BCDBoot scratch bytes,
// requires its Boot Manager on the reviewed scratch ESP, and emits only
// target Windows/ESP device replacements. Pure logical planning: it cannot own disks, run
// BCDEdit, replay BCD.LOG, publish an ESP name, or establish bootability.
[[nodiscard]] clonecore::Result<UefiWindowsRebindPlan>
build_uefi_windows_rebind_plan(std::span<const std::byte> snapshot,
    const UefiWindowsRebindRequest& request);

struct UefiTargetRecoveryScratchRequest final {
  // BCDBoot /s ran on a fresh directory of this target's Recovery NTFS
  // partition. All three roles must belong to one independently reviewed GPT.
  BcdGptPartitionReference target_recovery;
  BcdGptPartitionReference target_windows;
  BcdGptPartitionReference target_esp;
  std::wstring target_recovery_native_volume;
  std::wstring target_windows_native_volume;
  std::wstring target_esp_native_volume;
};
struct UefiTargetRecoveryScratchPlan final {
  std::wstring windows_loader_guid;
  std::optional<std::wstring> resume_loader_guid;
  std::vector<std::vector<std::wstring>> command_tails;
};
// Pure graph check for a BCDBoot-created BCD on the target Recovery partition.
// Windows/resume must already refer to the target Windows partition, while
// Boot Manager and Memory Tester must refer to the reviewed Recovery scratch.
// The bounded edits redirect only the two EFI applications to the target ESP.
// This grants no native volume ownership, LOG replay or publication authority.
[[nodiscard]] clonecore::Result<UefiTargetRecoveryScratchPlan>
build_uefi_target_recovery_scratch_plan(std::span<const std::byte> snapshot,
    const UefiTargetRecoveryScratchRequest& request);

// Read-only comparison of the fresh private-image BCD with its edited copy.
// Only the three reviewed Windows paths may change. The boot workspace is
// identified by its own GPT role; it need not be the eventual system partition.
// Neither LOG replay nor a running OS, target ownership or bootability is proved.
[[nodiscard]] clonecore::Status validate_uefi_private_boot_path_normalization(
    std::span<const std::byte> generated, std::span<const std::byte> normalized,
    const BcdGptPartitionReference& windows, const BcdGptPartitionReference& workspace);

struct UefiPrivateTemplateRequest final {
  BcdGptPartitionReference target_windows;
  BcdGptPartitionReference target_esp;
  std::wstring target_windows_native_volume;
  std::wstring target_esp_native_volume;
  // Explicit fresh GUID generated by the owner before editing a private copy.
  std::wstring new_windows_loader_guid;
};
struct UefiPrivateTemplatePlan final {
  std::wstring windows_loader_guid;
  // The private /store executor prepends its held BCD path to each command.
  std::vector<std::vector<std::wstring>> command_tails;
  // The final immutable BCD snapshot must contain none of these old objects.
  std::vector<std::wstring> template_object_ids_expected_absent;
};
// Pure, fail-closed plan for an unbound BCD-Template copied from the reviewed
// target Windows volume. It does not open files, run BCDEdit, own LOG roles,
// or grant publication. Old template loader/resume objects are removed only
// from the private working copy after a new target loader is installed.
[[nodiscard]] clonecore::Result<UefiPrivateTemplatePlan>
build_uefi_private_template_plan(std::span<const std::byte> snapshot,
    const UefiPrivateTemplateRequest& request);

struct UefiClonedSourceRebindRequest final {
  // Source XML registration and both source GPT roles must have been retained
  // from the same owned VSS set as these immutable source BCD bytes.
  WinReBcdSourceRequest source_winre;
  BcdGptPartitionReference source_esp;
  BcdGptPartitionReference target_windows;
  BcdGptPartitionReference target_esp;
  std::wstring target_windows_native_volume;
  std::wstring target_esp_native_volume;
};
struct UefiClonedSourceBootGraph final {
  std::wstring windows_loader_guid;
  std::optional<std::wstring> resume_loader_guid;
  bool normalize_bootmgr_path{};
};
// Checks the source ESP, Windows loader, Boot Manager, resume entry and
// XML-registered Enabled WinRE graph in one retained BCD snapshot. The caller
// owns the VSS epoch and retained BCD/LOG set; no target identity is invented.
[[nodiscard]] clonecore::Result<UefiClonedSourceBootGraph>
inspect_uefi_cloned_source_boot_graph(std::span<const std::byte> snapshot,
    const WinReBcdSourceRequest& source_winre,
    const BcdGptPartitionReference& source_esp);
// Source-clone counterpart: verifies the Enabled source WinRE graph and the
// source ESP/Windows boot graph in one immutable hive, then plans bounded
// target Windows/ESP edits. Caller still owns the VSS epoch, target volumes,
// private store, BCD.LOG set and publication transaction. No I/O occurs here.
[[nodiscard]] clonecore::Result<UefiWindowsRebindPlan>
build_uefi_cloned_source_rebind_plan(std::span<const std::byte> snapshot,
    const UefiClonedSourceRebindRequest& request);

struct WinReBcdStageRequest final {
  BcdPartitionReference windows_partition;
  BcdPartitionReference recovery_partition;
  // Required for UEFI: the independently reviewed target ESP, distinct from
  // Windows and recovery. The native name is resolved from its held volume.
  std::optional<BcdPartitionReference> system_partition;
  BcdBootFirmware firmware{BcdBootFirmware::bios};
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
  std::wstring new_recovery_guid;
  std::wstring new_options_guid;
  // Native volume names independently resolved from exact held target volumes,
  // e.g. \Device\HarddiskVolume42. These strings never establish authority.
  std::wstring windows_native_volume;
  std::wstring recovery_native_volume;
  std::wstring system_native_volume;
};
struct WinReBcdStagePlan final {
  WinReBcdBinding binding;
  std::optional<BcdPartitionReference> system_partition;
  std::optional<std::wstring> resume_loader_guid;
  // Fixed argument tails only. UEFI sets Boot Manager's device to the reviewed
  // ESP and its sole display entry/default to the reviewed Windows loader.
  // The owned-stage executor MUST prepend
  // /store and its exact held-stage path to EVERY command. No live store,
  // NVRAM, import/export, deletion or registry mutation is performed here.
  std::vector<std::vector<std::wstring>> command_tails;
};
// Selects exactly one normal Windows loader by both full partition references,
// loader/systemroot and non-WinPE profile in this same bounded snapshot. An
// associated resume entry must also bind the reviewed Windows partition and
// known resume/hiberfil paths. A missing resume filedevice is explicitly added
// on the owned stage from the reviewed Windows volume; a present foreign or
// malformed reference still fails. Prepared readback requires both references.
// Fresh IDs must not exist anywhere in the hive.
// Unknown/ambiguous profiles fail closed. Caller retains physical target,
// volume/file/ancestor holds and must seal and verify the actual prepared BCD.
[[nodiscard]] clonecore::Result<WinReBcdStagePlan> build_winre_bcd_stage_plan(
    std::span<const std::byte> snapshot,const WinReBcdStageRequest& request);
// Readback of the generated profile, including explicit main non-PE, introduced
// inherit/policy fields and the optional associated resume recovery pair. UEFI
// also requires Boot Manager's ESP device, path, sole display entry and default edge to
// select this Windows loader. This remains a bounded snapshot check, not complete inheritance or
// proof that firmware can boot the target.
[[nodiscard]] clonecore::Status validate_prepared_winre_bcd_stage(
    std::span<const std::byte> snapshot,const WinReBcdStagePlan& expected);
}  // namespace ytec::bootrepair
