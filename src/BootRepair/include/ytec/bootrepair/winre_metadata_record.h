#pragma once

#include "ytec/bootrepair/winre_metadata_transaction.h"
#include <span>

namespace ytec::bootrepair {

// Canonical v1 wire record: 384 bytes, little-endian fields, CRC-32 trailer.
// CRC detects corruption; it is NOT authentication or recovery authority.
// No path, password, key or runtime durability proof is serialized here.
inline constexpr std::size_t kWinReMetadataRecordBytes=384U;
using WinReMetadataRecordBytes=std::array<std::byte,kWinReMetadataRecordBytes>;

[[nodiscard]] clonecore::Result<WinReMetadataRecordBytes>
serialize_winre_metadata_record(const WinReMetadataRecord& record);

// Exact length/version/canonical fields only. The returned record ALWAYS has
// durability_verified=false. The owning platform must separately establish
// trusted operation ownership and actual persistence before authorizing moves.
[[nodiscard]] clonecore::Result<WinReMetadataRecord> parse_winre_metadata_record(
    std::span<const std::byte> bytes);

// An append-only journal contains one prepared record and, optionally, one
// committed/rolled-back record for the exact same immutable plan. A torn tail,
// extra record, changed plan or reversed ordering is never guessed around.
// Like the individual parser, this grants neither ownership nor durability.
[[nodiscard]] clonecore::Result<WinReMetadataRecord> parse_winre_metadata_journal(
    std::span<const std::byte> bytes);

}  // namespace ytec::bootrepair
