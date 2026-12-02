#pragma once

#include "ytec/clonecore/result.h"
#include "ytec/bootrepair/winre_bcd.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <vector>

namespace ytec::bootrepair {

// Values reviewed by the caller, not a disk identity inferred from XML.
// location_guid is the literal WinreLocation GUID field. The caller must bind
// its meaning and the offset to the independently identified target layout.
struct WinReXmlBinding final {
  std::wstring recovery_bcd_guid;
  std::wstring location_path;
  std::uint32_t mbr_signature{};
  std::uint64_t partition_offset{};
  std::wstring location_guid;
};

// Reads the literal prior registration from a bounded in-memory XML snapshot
// with the same structural/DTD/namespace/field checks as rewriting. Does not
// open any path, infer physical identity, prove Enabled/bootability, or grant
// mutation/restart authority. The caller must retain and review the input and
// independently bind the replacement to its confirmed target layout.
[[nodiscard]] clonecore::Result<WinReXmlBinding> inspect_winre_xml_binding(
    std::span<const std::byte> input);

// Fixed fields returned from a borrowed immutable XML block. The shared input
// aliases the first byte and keeps that block and its allocator alive.
struct WinReXmlSnapshotFields final {
  std::array<wchar_t, 39> recovery_bcd_guid{};
  std::array<wchar_t, 32> location_path{};
  std::array<wchar_t, 39> location_guid{};
  std::uint32_t mbr_signature{};
  std::uint64_t partition_offset{};
};

// Reads the same literal fields and enforces the same bounds as the existing
// inspector. COM streams use control, transient XML allocations use scratch,
// and the normalized output is counted without retaining its bytes. The
// allocators must stay alive through return. Failure leaves fields untouched.
using WinReXmlCheckpoint = bool (*)(void*) noexcept;
[[nodiscard]] bool inspect_winre_xml_snapshot(std::shared_ptr<const std::byte> input,
    std::size_t length, std::pmr::memory_resource& control, std::pmr::memory_resource& scratch,
    WinReXmlSnapshotFields& fields, WinReXmlCheckpoint checkpoint = nullptr, void* context = nullptr);

struct WinReSourceRegistrationRequest final {
  BcdPartitionReference windows_partition;
  BcdPartitionReference recovery_partition;
  std::uint64_t recovery_partition_offset{};
  BcdBootFirmware firmware{BcdBootFirmware::bios};
  std::wstring recovery_directory{L"\\Recovery\\WindowsRE"};
};

// Pure coherence check on caller-retained XML/BCD snapshots. Selects the one
// Enabled BCD graph named by XML, requires one explicit InstallState=1, and
// verifies all XML location fields against
// independently reviewed full partition references and recovery extent offset.
// Does not establish a VSS epoch, physical identity, WIM/SDI validity or authority.
[[nodiscard]] clonecore::Result<WinReBcdBinding> inspect_enabled_source_winre_registration(
    std::span<const std::byte> xml_snapshot,std::span<const std::byte> bcd_snapshot,
    const WinReSourceRegistrationRequest& request);

// Derives literal XML fields from independently reviewed logical BCD references
// and a separately reviewed recovery extent offset. GPT XML uses the DISK GUID
// plus offset, whereas BCD uses both disk and partition GUIDs. MBR's full offset
// must also equal the offset in the BCD reference. Pure formatting/validation:
// this does not inspect or authorize a physical disk, XML file or publication.
[[nodiscard]] clonecore::Result<WinReXmlBinding> build_winre_xml_target_binding(
    const WinReBcdBinding& binding, std::uint64_t recovery_partition_offset);

// In-memory only. Parses at most 64 KiB with Windows XmlLite, DTDs prohibited,
// no resolver, document conformance, bounded nodes/depth/attributes. Requires
// exactly one direct WinreBCD and WinreLocation under WindowsRE version 2.0
// and an exact match to expected_before. Changes only their binding fields;
// other OEM elements, attributes and values are preserved semantically.
// Returns UTF-8 XML (at most 256 KiB); never opens a file or registers WinRE.
// Callers must retain the reviewed input identity, bind all resulting paths
// and device IDs to the target, and publish BCD/XML coherently.
[[nodiscard]] clonecore::Result<std::vector<std::byte>>
rewrite_winre_xml_for_target(
    std::span<const std::byte> input,
    const WinReXmlBinding& expected_before,
    const WinReXmlBinding& target);

}  // namespace ytec::bootrepair
