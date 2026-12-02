#pragma once

#include "ytec/clonecore/result.h"
#include <Windows.h>
#include <vss.h>
#include <vswriter.h>
#include <string>
#include <vector>

namespace ytec::vssrequester {

inline constexpr GUID asr_writer_id{
    0xbe000cbe, 0x11fe, 0x4426, {0x9c, 0x58, 0x53, 0x1a, 0xa6, 0x35, 0x5f, 0xc4}};

struct AsrBcdFile final {
  std::wstring directory;
  std::wstring filespec;
  std::wstring alternate_location;
  bool recursive{};
  DWORD backup_type_mask{};
  bool operator==(const AsrBcdFile&) const = default;
};

struct AsrBcdComponent final {
  std::wstring logical_path;
  std::wstring name;
  VSS_COMPONENT_TYPE type{VSS_CT_UNDEFINED};
  bool selectable{};
  DWORD flags{};
  UINT database_count{};
  UINT log_count{};
  UINT dependency_count{};
  std::vector<AsrBcdFile> files;
  bool operator==(const AsrBcdComponent&) const = default;
};

struct AsrBcdMetadata final {
  GUID writer_id{};
  GUID instance_id{};
  VSS_USAGE_TYPE usage{VSS_UT_UNDEFINED};
  VSS_SOURCE_TYPE source{VSS_ST_UNDEFINED};
  UINT excluded_file_count{};
  // Only candidates whose logical path OR name is BCD are retained.
  // Duplicate or malformed candidates remain visible to the validator.
  std::vector<AsrBcdComponent> bcd_components;
  bool operator==(const AsrBcdMetadata&) const = default;
};

struct AsrWriterObservation final {
  GUID writer_id{};
  GUID instance_id{};
  VSS_WRITER_STATE state{VSS_WS_UNKNOWN};
  HRESULT failure{E_UNEXPECTED};
  bool operator==(const AsrWriterObservation&) const = default;
};

// Observations owned by one WindowsVssBackend, never loaded from a file or
// refreshed from another requester. These values alone grant no I/O authority.
struct AsrBcdSnapshotEvidence final {
  std::wstring snapshot_set_id;
  std::vector<AsrBcdMetadata> metadata;
  std::vector<AsrWriterObservation> after_prepare;
  std::vector<AsrWriterObservation> after_snapshot;
  bool operator==(const AsrBcdSnapshotEvidence&) const = default;
};

struct SnapshotCopyContext;
struct SnapshotMapping;

// Limited to the non-component, bootable VSS_BT_FULL NTFS/BIOS path.
// Requires the owning callback's live capability and an exact system mapping.
// Does not establish physical source identity or parse/authorize BCD contents.
[[nodiscard]] clonecore::Status validate_asr_ntfs_bcd_snapshot(
    const SnapshotCopyContext& context, const SnapshotMapping& system);

}  // namespace ytec::vssrequester
