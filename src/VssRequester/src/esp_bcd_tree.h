#pragma once

#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error ESP capture diagnostic only
#endif

#include <cstdint>
#include <memory_resource>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ytec::vssrequester::detail {

using EspBcdCheckpoint = bool (*)(void*) noexcept;

class EspBcdTree final {
 public:
  struct ValueView final {
    std::uint32_t type{};
    std::span<const std::byte> data;
  };
  explicit EspBcdTree(std::pmr::memory_resource& memory);
  EspBcdTree(const EspBcdTree&) = delete;
  EspBcdTree& operator=(const EspBcdTree&) = delete;

  // Paths and names are canonical ASCII. The root path and default name are empty.
  [[nodiscard]] bool add_key(std::string_view path);
  [[nodiscard]] bool add_value(std::string_view path, std::string_view name,
      std::uint32_t type, std::span<const std::byte> data);
  [[nodiscard]] bool seal();
  [[nodiscard]] bool same_content(const EspBcdTree& other,
      EspBcdCheckpoint checkpoint = nullptr, void* context = nullptr) const noexcept;
  [[nodiscard]] std::size_t key_count() const noexcept;
  [[nodiscard]] std::size_t value_count() const noexcept;
  [[nodiscard]] std::pmr::memory_resource& memory() const noexcept;
  [[nodiscard]] bool sealed() const noexcept;
  [[nodiscard]] const std::pmr::set<std::pmr::string, std::less<>>& keys() const noexcept;
  [[nodiscard]] std::optional<ValueView> value(std::string_view path,
      std::string_view name) const noexcept;

 private:
  struct Value final {
    std::pmr::string path;
    std::pmr::string name;
    std::uint32_t type;
    std::pmr::vector<std::byte> data;
    Value(std::string_view path, std::string_view name, std::uint32_t type,
        std::span<const std::byte> data, std::pmr::memory_resource& memory);
    bool operator==(const Value&) const = default;
  };
  struct ValueLess final {
    bool operator()(const Value&, const Value&) const noexcept;
  };

  std::pmr::memory_resource& memory_;
  std::pmr::set<std::pmr::string, std::less<>> keys_;
  std::pmr::set<Value, ValueLess> values_;
  std::size_t name_bytes_{};
  std::size_t payload_bytes_{};
  bool sealed_{};
};

// Parses the supported clean registry hive profile from the retained BCD bytes.
// No OS I/O. A structural or checkpoint failure leaves the tree unsealed.
[[nodiscard]] bool parse_esp_bcd_hive(std::span<const std::byte> bytes,
    EspBcdTree& tree, EspBcdCheckpoint checkpoint, void* context);

}
