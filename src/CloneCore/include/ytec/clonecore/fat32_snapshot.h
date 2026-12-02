#pragma once
#include "ytec/clonecore/block_device.h"
#include <memory_resource>
#include <string>
#include <string_view>

namespace ytec::clonecore {
struct Fat32SnapshotNode final {
  std::wstring path;
  bool directory{};
  std::uint64_t length{};
  std::vector<ByteRange> ranges;
};
// Pure inspection of caller-held immutable bytes. No disk/file I/O, VSS,
// acquisition, BCD semantics, write or restart authority. Unknown FAT profiles
// fail closed. Limits are parser resource bounds, not product capacity claims.
[[nodiscard]] Result<std::vector<Fat32SnapshotNode>> inspect_fat32_snapshot(
    std::span<const std::byte> bytes, std::uint32_t expected_sector_size);

struct Fat32SnapshotNodeView final {
  std::wstring_view path;
  bool directory{};
  std::uint64_t length{};
  std::span<const ByteRange> ranges;
};

using Fat32SnapshotVisitor = bool (*)(void*, const Fat32SnapshotNodeView&);
using Fat32SnapshotCheckpoint = bool (*)(void*) noexcept;

// Uses the supplied resource for the complete inventory and parsing scratch.
// Visits only after validation succeeds. A view is valid through that visitor
// call. Allocation failure, malformed input, checkpoint or visitor refusal returns false.
[[nodiscard]] bool visit_fat32_snapshot(std::span<const std::byte> bytes,
    std::uint32_t expected_sector_size, std::pmr::memory_resource& memory,
    Fat32SnapshotVisitor visit, void* context,
    Fat32SnapshotCheckpoint checkpoint = nullptr) noexcept;
}  // namespace ytec::clonecore
