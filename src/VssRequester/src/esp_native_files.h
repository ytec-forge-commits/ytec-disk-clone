#pragma once

#include "esp_file_ledger.h"

#include <optional>

namespace ytec::vssrequester::detail {

using EspFileCheckpoint = bool (*)(void*) noexcept;
// Reads exactly length bytes into the session's shared scratch. The EOF form
// requires a terminal zero-byte read at offset on the same opened handle.
using EspReadOpenedFile = bool (*)(void*, HANDLE, std::uint64_t, std::size_t, bool eof) noexcept;
enum class EspFileViewStage {
  unstarted, source, algorithm, directory_open, file_open, device_metadata,
  identity, final_path, listed_metadata, pairing, hashing, bytes, eof, enumeration,
  stable_stamp, close, fat_binding, completion,
};

// Lifetime belongs to the same bank which retains raw and registry handles.
// The hash object's backing allocation remains resident on a failed close.
class EspNativeFileResources final {
 public:
  enum class HandleKind { file, find, algorithm, hash };
  struct CleanupFailure final {
    DWORD error{};
    std::uint32_t slot{};
    std::uint32_t outstanding{};
  };

  class Handle final {
   public:
    Handle(EspNativeFileResources& resources, HandleKind kind) noexcept;
    ~Handle();
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    [[nodiscard]] bool ready() const noexcept;
    void attach(void* value) noexcept;
    [[nodiscard]] void* get() const noexcept;
    void close() noexcept;

   private:
    EspNativeFileResources& resources_;
    std::size_t slot_;
  };

  [[nodiscard]] CleanupFailure cleanup_failure() const noexcept { return cleanup_; }
  [[nodiscard]] std::span<unsigned char> hash_object(std::pmr::memory_resource& memory, DWORD size);
  void release_hash_object() noexcept;

 private:
  static constexpr std::size_t capacity = 114;
  struct Slot final { void* value{}; HandleKind kind{}; bool in_use{}; };
  std::array<Slot, capacity> handles_{};
  std::optional<std::pmr::vector<unsigned char>> hash_storage_;
  CleanupFailure cleanup_{};
};

// Runs one hash at a time. Its backing allocation belongs to the bank so a
// failed native close can quarantine both the hash and the memory it borrows.
class EspNativeSha256 final {
 public:
  explicit EspNativeSha256(EspNativeFileResources& resources) noexcept;
  ~EspNativeSha256();
  [[nodiscard]] DWORD open(std::pmr::memory_resource& memory);
  [[nodiscard]] DWORD begin();
  [[nodiscard]] DWORD append(std::span<const std::byte> bytes) noexcept;
  [[nodiscard]] DWORD finish(EspFileDigest& digest) noexcept;
  [[nodiscard]] DWORD close() noexcept;

 private:
  EspNativeFileResources& resources_;
  EspNativeFileResources::Handle algorithm_;
  std::optional<EspNativeFileResources::Handle> hash_;
  std::span<unsigned char> storage_;
};

[[nodiscard]] DWORD collect_esp_file_view(std::wstring_view source_alias, DWORD volume_serial,
    EspFileLedger& ledger, bool second, EspNativeFileResources& resources,
    std::pmr::memory_resource& memory, std::span<std::byte> scratch,
    EspReadOpenedFile read, EspFileCheckpoint checkpoint, void* context,
    EspFileViewStage& stage);

}
