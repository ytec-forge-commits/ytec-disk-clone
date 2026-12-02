#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace bcd_fixture {
using Bytes = std::vector<std::byte>;

inline void put(Bytes& bytes, std::size_t offset, std::uint32_t value, unsigned count = 4) {
  for (unsigned i = 0; i < count; ++i) {
    bytes.at(offset + i) = static_cast<std::byte>((value >> (8 * i)) & 255U);
  }
}

struct Fixture {
  static constexpr std::uint32_t base = 4096;
  static constexpr std::uint32_t no_cell = 0xffffffffU;
  Bytes b = Bytes(2 * base);
  std::uint32_t next = 32;
  std::uint32_t root{};
  std::uint32_t child{};
  std::uint32_t value{};
  std::uint32_t list{};
  std::uint32_t index{};
  std::uint32_t data{};

  explicit Fixture(std::string_view index_kind = "li", bool external = false) {
    signature(0, "regf");
    signature(base, "hbin");
    put(b, 4, 1);
    put(b, 8, 1);
    put(b, 0x14, 1);
    put(b, 0x18, 3);
    put(b, 0x20, 1);
    put(b, 0x28, base);
    put(b, 0x2c, 1);
    put(b, base + 8, base);

    root = key("ROOT", true);
    child = key("Empty", false);
    put(b, base + child + 20, root);
    index = cell(index_kind[1] == 'i' ? 8 : 12);
    signature(base + index + 4, index_kind);
    put(b, base + index + 6, 1, 2);
    put(b, base + index + 8, child);
    if (index_kind == "ri") {
      const auto leaf = cell(8);
      signature(base + leaf + 4, "li");
      put(b, base + leaf + 6, 1, 2);
      put(b, base + leaf + 8, child);
      put(b, base + index + 8, leaf);
    }
    put(b, base + root + 24, 1);
    put(b, base + root + 32, index);

    value = cell(20);
    signature(base + value + 4, "vk");
    put(b, base + value + 16, 3);
    put(b, base + value + 20, 1, 2);
    if (external) {
      data = cell(6);
      for (unsigned i = 0; i < 6; ++i) b.at(base + data + 4 + i) = static_cast<std::byte>(i + 1);
      put(b, base + value + 8, 6);
      put(b, base + value + 12, data);
    } else {
      put(b, base + value + 8, 0x80000002U);
      put(b, base + value + 12, 0x1234);
    }
    list = cell(4);
    put(b, base + list + 4, value);
    put(b, base + root + 40, 1);
    put(b, base + root + 44, list);
    put(b, 0x24, root);
    put(b, base + next, base - next);
    checksum();
  }

  void checksum() {
    std::uint32_t sum = 0;
    for (std::size_t offset = 0; offset < 0x1fc; offset += 4) {
      for (unsigned i = 0; i < 4; ++i) {
        sum ^= std::to_integer<std::uint32_t>(b.at(offset + i)) << (8 * i);
      }
    }
    if (sum == 0) sum = 1;
    if (sum == no_cell) --sum;
    put(b, 0x1fc, sum);
  }

 private:
  void signature(std::size_t offset, std::string_view bytes) {
    for (const auto character : bytes) b.at(offset++) = static_cast<std::byte>(character);
  }

  std::uint32_t cell(std::size_t payload) {
    const auto offset = next;
    const auto size = static_cast<std::uint32_t>((payload + 11) & ~std::size_t{7});
    next += size;
    put(b, base + offset, 0U - size);
    return offset;
  }

  std::uint32_t key(std::string_view name, bool is_root) {
    const auto offset = cell(76 + name.size());
    const auto absolute = base + offset;
    signature(absolute + 4, "nk");
    put(b, absolute + 6, is_root ? 44 : 32, 2);
    for (const auto field : {20U, 32U, 36U, 44U, 48U, 52U}) put(b, absolute + field, no_cell);
    put(b, absolute + 76, static_cast<std::uint32_t>(name.size()), 2);
    signature(absolute + 80, name);
    return offset;
  }
};
}
