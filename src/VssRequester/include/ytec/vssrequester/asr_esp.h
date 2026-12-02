#pragma once

#include "ytec/vssrequester/asr_bcd.h"

namespace ytec::vssrequester {

// A bounded description, not an I/O capability. Callers still have to bind
// this alias to the physical source ESP and the owning VSS operation. It does
// not prove that a selectable component participated, or authorize live reads.
struct AsrEspFileSet final {
  std::wstring volume_device_path;  // Canonical local volume name, no final slash.
  std::wstring bcd_directory;
};

// The observed EFI FULL-backup profile: unique ASR BCD filegroup, recursive
// EFI\Microsoft\Boot\*.*, no alternate/excluded files, no snapshot-required
// flags. This pure function never queries a volume or expands a path.
[[nodiscard]] clonecore::Result<AsrEspFileSet> describe_asr_esp_file_set(
    const AsrBcdMetadata& metadata);

// Describes the live ESP only during its owning non-component FULL VSS
// callback. Requires the exact latched set, mappings, ASR instance and both
// observations; the EFI profile additionally requires the ASR writer to be
// waiting for BackupComplete after the snapshot. This is writer participation,
// not explicit BCD-component selection or an ESP snapshot. Physical identity,
// retained bytes and BCD/WinRE consistency still require separate validation.
[[nodiscard]] clonecore::Result<AsrEspFileSet> describe_asr_esp_for_owned_snapshot(
    const SnapshotCopyContext& context);

}  // namespace ytec::vssrequester
