#pragma once

#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/winre_metadata_transaction.h"
#include "ytec/bootrepair/winre_xml.h"

#include <functional>
#include <memory>

namespace ytec::bootrepair {

struct CloneWinReSnapshotVolume final {
  std::wstring original_volume_name;
  std::wstring snapshot_device_path;
  std::wstring snapshot_id;
  std::wstring provider_id;
  std::int64_t creation_timestamp{};
  std::uint64_t partition_offset{};
  std::uint64_t length{};
};

struct CloneSourceWinReSnapshotRequest final {
  CloneSourceWinReState source;
  diskmodel::DiskInfo reviewed_source;
  std::wstring snapshot_set_id;
  // Windows and registered recovery, from one verified active VSS callback.
  std::array<CloneWinReSnapshotVolume, 2> volumes;
  std::optional<CloneWinReFileContent> recovery_xml;
};

struct CloneSourceWinReSnapshotPlan final {
  // Fixed ReAgent.xml / Winre.wim / boot.sdi locations; never XML-supplied paths.
  std::array<std::wstring, 3> paths;
  // Only location fields are expectations. The BCD ID is not inferred here.
  WinReXmlBinding expected_location;
  std::optional<std::wstring> recovery_xml_path;
};

[[nodiscard]] clonecore::Result<CloneSourceWinReSnapshotPlan>
build_clone_source_winre_snapshot_plan(const CloneSourceWinReSnapshotRequest& request);

// Must reidentify the reviewed source/layout and the exact active snapshot
// set, original volumes, IDs, device paths, providers and creation timestamps.
// The owning VSS callback and this guard must outlive the retained context.
using CloneSourceSnapshotGuard = std::function<clonecore::Status()>;

struct CloneSourceRecoveryXml final {
  WinReMetadataFile file;
  std::vector<std::byte> bytes;
};

class ICloneSourceWinReSnapshot {
 public:
  virtual ~ICloneSourceWinReSnapshot() = default;
  [[nodiscard]] virtual const std::array<WinReMetadataFile, 3>& files() const noexcept = 0;
  [[nodiscard]] virtual std::span<const std::byte> xml_snapshot() const noexcept = 0;
  [[nodiscard]] virtual const CloneSourceRecoveryXml* recovery_xml() const noexcept {return nullptr;}
  [[nodiscard]] virtual clonecore::Status revalidate() = 0;
};

// Read-only acquisition from the caller's independently verified active VSS
// context. Retains exact files and non-reparse ancestors, validates source XML
// location, and hashes bounded XML/WIM/SDI through those retained handles.
// No live-source fallback, mount, write, target publication or restart authority.
// This does not prove source BCD/enablement at snapshot time or WIM bootability.
[[nodiscard]] clonecore::Result<std::unique_ptr<ICloneSourceWinReSnapshot>>
open_clone_source_winre_snapshot(const CloneSourceWinReSnapshotRequest& request,
    CloneSourceSnapshotGuard guard);

// Compare the full reviewed target inputs with the held source snapshot's
// lengths/hashes before preparing any metadata stages. No file I/O or authority.
[[nodiscard]] clonecore::Status validate_clone_source_winre_snapshot_content(
    const CloneSourceWinReSnapshotContent& source);
[[nodiscard]] clonecore::Status verify_clone_source_winre_snapshot_content(
    const CloneSourceWinReSnapshotContent& source,
    const std::array<WinReMetadataFile, 3>& reviewed_target,
    const WinReMetadataFile* recovery_xml=nullptr);

[[nodiscard]] clonecore::Status verify_held_clone_source_winre_snapshot_content(
    const CloneSourceWinReSnapshotContent& source,const ICloneSourceWinReSnapshot& held);

}  // namespace ytec::bootrepair
