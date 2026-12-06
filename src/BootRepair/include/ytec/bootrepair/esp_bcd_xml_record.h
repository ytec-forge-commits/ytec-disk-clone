#pragma once

#include "ytec/bootrepair/bcd_store_set.h"

#include <span>
#include <vector>

namespace ytec::bootrepair {

// Canonical record sizes. CRC detects corruption but grants no ownership,
// durability or restart authority. FAT file IDs may change after a rename;
// the native transaction must prove every post-move object independently.
inline constexpr std::size_t kEspBcdXmlRecordBytes=1024U;
inline constexpr std::size_t kEspBcdDualXmlRecordBytes=kEspBcdXmlRecordBytes+160U;
using EspBcdXmlRecordBytes=std::vector<std::byte>;

enum class EspBcdXmlRecordState : std::uint8_t {
  prepared, committed, rolled_back,
};

struct EspBcdXmlRecord final {
  EspBcdXmlPreparation preparation;
  EspBcdXmlRecordState state{EspBcdXmlRecordState::prepared};
  bool durability_verified{};
};

[[nodiscard]] clonecore::Result<EspBcdXmlRecordBytes>
serialize_esp_bcd_xml_record(const EspBcdXmlRecord& record);

// Exact version/length/canonical bytes; durability_verified always false.
[[nodiscard]] clonecore::Result<EspBcdXmlRecord>
parse_esp_bcd_xml_record(std::span<const std::byte> bytes);

// Prepared head plus at most one exact-plan terminal record. A torn tail,
// changed plan or extra record fails closed. No file operation is performed.
[[nodiscard]] clonecore::Result<EspBcdXmlRecord>
parse_esp_bcd_xml_journal(std::span<const std::byte> bytes);

// The expected PREPARED head must be supplied by the operation independently
// of the journal being examined. Matching bytes alone grant no write authority.
[[nodiscard]] clonecore::Result<EspBcdXmlRecord> parse_bound_esp_bcd_xml_journal(
    std::span<const std::byte> journal, std::span<const std::byte> expected_prepared);

}  // namespace ytec::bootrepair
