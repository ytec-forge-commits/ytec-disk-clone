#pragma once

#include "esp_bcd_tree.h"

#include <Windows.h>

#include <array>
#include <map>

namespace ytec::vssrequester::detail {

// The hivelist value must describe the exact expected volume and BCD path.
[[nodiscard]] bool esp_bcd_hivelist_matches(std::wstring_view nt_volume,
    DWORD value_type, std::span<const wchar_t> value) noexcept;
[[nodiscard]] std::wstring_view resolve_esp_nt_volume(
    std::wstring_view source_alias, std::span<wchar_t> buffer) noexcept;

struct EspBcdKeyStamp final {
  DWORD children{};
  DWORD child_name_limit{};
  DWORD values{};
  DWORD value_name_limit{};
  DWORD data_limit{};
  std::uint64_t last_write{};
  bool operator==(const EspBcdKeyStamp&) const = default;
};

struct EspLoadedBcdView final {
  explicit EspLoadedBcdView(std::pmr::memory_resource& memory) : tree(memory), stamps(&memory) {}
  EspBcdTree tree;
  std::pmr::map<std::pmr::string, EspBcdKeyStamp, std::less<>> stamps;
};

// Fixed capacity covers the hivelist, hive root and the bounded child depth.
// A failed close leaves its handle quarantined in the owning session.
class EspBcdRegistryHandles final {
 public:
  EspBcdRegistryHandles() = default;
  EspBcdRegistryHandles(const EspBcdRegistryHandles&) = delete;
  EspBcdRegistryHandles& operator=(const EspBcdRegistryHandles&) = delete;

  struct CleanupFailure final {
    DWORD error{};
    std::uint32_t slot{};
    std::uint32_t outstanding{};
  };

  class Key final {
   public:
    explicit Key(EspBcdRegistryHandles& owner) noexcept : owner_(owner) {}
    ~Key();
    Key(const Key&) = delete;
    Key& operator=(const Key&) = delete;
    [[nodiscard]] DWORD open(HKEY parent, const wchar_t* name, REGSAM rights) noexcept;
    [[nodiscard]] HKEY get() const noexcept;
    void close() noexcept;

   private:
    EspBcdRegistryHandles& owner_;
    std::size_t slot_ = capacity;
  };

  [[nodiscard]] CleanupFailure cleanup_failure() const noexcept { return failure_; }

 private:
  static constexpr std::size_t capacity = 12;
  std::array<HKEY, capacity> keys_{};
  CleanupFailure failure_{};
};

[[nodiscard]] DWORD read_loaded_esp_bcd(std::wstring_view source_alias,
    EspBcdRegistryHandles& handles, EspLoadedBcdView& view,
    EspBcdCheckpoint checkpoint, void* context);

[[nodiscard]] bool equal_esp_bcd_observations(const EspLoadedBcdView& before,
    const EspBcdTree& disk, const EspLoadedBcdView& after,
    EspBcdCheckpoint checkpoint, void* context) noexcept;

}
