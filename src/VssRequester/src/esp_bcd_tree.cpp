#include "esp_bcd_tree.h"

#include <algorithm>
#include <array>
#include <tuple>

namespace ytec::vssrequester::detail {
namespace {
constexpr std::size_t key_limit = 4096;
constexpr std::size_t value_limit = 4096;
constexpr std::size_t path_limit = 2048;
constexpr std::size_t name_limit = 255;
constexpr std::size_t value_size_limit = 512;
constexpr std::size_t names_budget = 8U << 20;
constexpr std::size_t payload_budget = 2U << 20;
constexpr std::size_t base_block = 4096;
constexpr std::size_t hive_size_limit = 16U << 20;
constexpr std::size_t allocated_cell_limit = 131072;
constexpr std::uint32_t missing_cell = 0xffffffffU;

bool is_canonical_character(char c) noexcept {
  return c >= ' ' && c < '\x7f' && (c < 'A' || c > 'Z');
}

bool is_canonical_path(std::string_view path) noexcept {
  return path.empty() || (path.size() <= path_limit && path.front() != '\\' &&
      path.back() != '\\' && path.find("\\\\") == std::string_view::npos &&
      std::all_of(path.begin(), path.end(), is_canonical_character));
}

bool is_canonical_name(std::string_view name) noexcept {
  return name.size() <= name_limit && name.find('\\') == std::string_view::npos &&
      std::all_of(name.begin(), name.end(), is_canonical_character);
}

bool is_value_type(std::uint32_t type) noexcept {
  return type <= 5 || type == 7 || type == 11;
}

struct InvalidHive {};
void require(bool condition) {
  if (!condition) throw InvalidHive{};
}

struct Cell {
  std::uint32_t offset;
  std::size_t size;
  bool claimed{};
};

// Clean, read-only subset exercised by the ESP diagnostic. References must
// identify allocated cell starts, and each reachable cell has one owner.
class HiveParser final {
 public:
  HiveParser(std::span<const std::byte> bytes, EspBcdTree& tree,
      EspBcdCheckpoint checkpoint, void* context)
      : bytes_(bytes), tree_(tree), checkpoint_(checkpoint), context_(context),
        cells_(0, &tree.memory()) {}

  bool parse() {
    check();
    verify_header();
    index_cells();
    parse_key(read(bytes_, 0x24), missing_cell, {}, 0);
    check();
    return tree_.seal();
  }

 private:
  void check() const { require(checkpoint_ && checkpoint_(context_)); }

  static std::uint32_t read(std::span<const std::byte> bytes, std::size_t offset,
      unsigned count = 4) {
    require(offset <= bytes.size() && count <= bytes.size() - offset);
    std::uint32_t value = 0;
    for (unsigned index = 0; index < count; ++index) {
      value |= std::to_integer<std::uint32_t>(bytes[offset + index]) << (8 * index);
    }
    return value;
  }

  static bool has_signature(std::span<const std::byte> bytes, std::size_t offset,
      std::string_view signature) {
    require(offset <= bytes.size() && signature.size() <= bytes.size() - offset);
    return std::equal(signature.begin(), signature.end(), bytes.subspan(offset).begin(),
        [](char character, std::byte byte) { return static_cast<std::byte>(character) == byte; });
  }

  void verify_header() const {
    require(bytes_.size() >= 2 * base_block && bytes_.size() <= hive_size_limit &&
        has_signature(bytes_, 0, "regf"));
    require(read(bytes_, 4) == read(bytes_, 8) && read(bytes_, 0x14) == 1 &&
        read(bytes_, 0x18) == 3 && read(bytes_, 0x1c) == 0 &&
        read(bytes_, 0x20) == 1 && read(bytes_, 0x2c) == 1);
    std::uint32_t checksum = 0;
    for (std::size_t offset = 0; offset < 0x1fc; offset += 4) checksum ^= read(bytes_, offset);
    if (checksum == 0) checksum = 1;
    if (checksum == missing_cell) --checksum;
    require(checksum == read(bytes_, 0x1fc));
    const auto allocated = read(bytes_, 0x28);
    require(allocated % base_block == 0 && allocated == bytes_.size() - base_block);
  }

  void index_cells() {
    for (std::size_t bin = base_block; bin < bytes_.size();) {
      check();
      require(bytes_.size() - bin >= 32 && has_signature(bytes_, bin, "hbin") &&
          read(bytes_, bin + 4) == bin - base_block);
      const auto length = read(bytes_, bin + 8);
      require(length >= base_block && length % base_block == 0 && length <= bytes_.size() - bin);
      const auto end = bin + length;
      for (std::size_t offset = bin + 32; offset < end;) {
        check();
        require(end - offset >= 4);
        const auto field = read(bytes_, offset);
        require(field != 0 && field != 0x80000000U);
        const bool allocated = (field & 0x80000000U) != 0;
        const auto size = allocated ? 0U - field : field;
        require(size >= 8 && size % 8 == 0 && size <= end - offset);
        if (allocated) {
          require(cells_.size() < allocated_cell_limit);
          cells_.push_back({static_cast<std::uint32_t>(offset - base_block), size});
        }
        offset += size;
      }
      bin = end;
    }
  }

  std::span<const std::byte> claim(std::uint32_t offset) {
    check();
    const auto cell = std::lower_bound(cells_.begin(), cells_.end(), offset,
        [](const Cell& entry, std::uint32_t target) { return entry.offset < target; });
    require(cell != cells_.end() && cell->offset == offset && !cell->claimed);
    cell->claimed = true;
    return bytes_.subspan(base_block + offset, cell->size);
  }

  static std::string_view decode_name(std::span<const std::byte> cell, std::size_t start,
      std::size_t byte_count, bool compressed, bool allow_empty, std::span<char> output) {
    const std::size_t stride = compressed ? 1 : 2;
    require(start <= cell.size() && byte_count <= cell.size() - start &&
        byte_count % stride == 0 && byte_count / stride <= output.size() &&
        (allow_empty || byte_count != 0));
    for (std::size_t index = 0; index < byte_count / stride; ++index) {
      auto code = read(cell, start + stride * index, static_cast<unsigned>(stride));
      require(code >= 32 && code < 127 && code != '\\');
      if (code >= 'A' && code <= 'Z') code += 'a' - 'A';
      output[index] = static_cast<char>(code);
    }
    return {output.data(), byte_count / stride};
  }

  void read_index(std::uint32_t offset, unsigned depth, std::size_t expected,
      std::pmr::vector<std::uint32_t>& children) {
    require(depth <= 8);
    const auto cell = claim(offset);
    require(cell.size() >= 8);
    const bool has_hash = has_signature(cell, 4, "lf") || has_signature(cell, 4, "lh");
    const bool nested = has_signature(cell, 4, "ri");
    require(has_hash || nested || has_signature(cell, 4, "li"));
    const auto count = read(cell, 6, 2);
    const std::size_t stride = has_hash ? 8 : 4;
    require(count > 0 && count <= expected && count <= (cell.size() - 8) / stride);
    for (std::size_t index = 0; index < count; ++index) {
      check();
      const auto child = read(cell, 8 + stride * index);
      if (nested) {
        read_index(child, depth + 1, expected, children);
      } else {
        require(children.size() < expected);
        children.push_back(child);
      }
    }
  }

  void parse_value(std::uint32_t offset, std::string_view path) {
    const auto cell = claim(offset);
    require(cell.size() >= 24 && has_signature(cell, 4, "vk"));
    const auto flags = read(cell, 20, 2);
    require(flags <= 1);
    std::array<char, name_limit> buffer{};
    const auto name = decode_name(cell, 24, read(cell, 6, 2), flags == 1, true, buffer);
    const auto field = read(cell, 8);
    const auto size = field & 0x7fffffffU;
    require(size <= value_size_limit);
    std::span<const std::byte> data;
    if ((field & 0x80000000U) != 0) {
      require(size <= 4);
      data = cell.subspan(12, size);
    } else if (size != 0) {
      const auto payload = claim(read(cell, 12));
      require(size <= payload.size() - 4);
      data = payload.subspan(4, size);
    }
    require(tree_.add_value(path, name, read(cell, 16), data));
  }

  void parse_key(std::uint32_t offset, std::uint32_t parent, std::string_view prefix,
      unsigned depth) {
    require(depth <= 8);
    const auto cell = claim(offset);
    require(cell.size() >= 80 && has_signature(cell, 4, "nk"));
    const auto flags = read(cell, 6, 2);
    require(depth == 0 ? (flags == 12 || flags == 44) : (flags == 0 || flags == 32));
    require(read(cell, 28) == 0 && read(cell, 36) == missing_cell &&
        read(cell, 78, 2) == 0 && read(cell, 52) == missing_cell);
    if (depth != 0) require(read(cell, 20) == parent);
    std::array<char, name_limit> buffer{};
    const auto name = decode_name(cell, 80, read(cell, 76, 2), (flags & 32) != 0, false, buffer);
    std::pmr::string path(prefix, &tree_.memory());
    if (depth != 0) {
      if (!path.empty()) path += '\\';
      path += name;
    }
    require(tree_.add_key(path));

    const auto value_count = read(cell, 40);
    const auto child_count = read(cell, 24);
    require(value_count <= 256 && child_count <= key_limit);
    const auto values_offset = read(cell, 44);
    const auto children_offset = read(cell, 32);
    if (value_count != 0) {
      const auto values = claim(values_offset);
      require(value_count <= (values.size() - 4) / 4);
      for (std::size_t index = 0; index < value_count; ++index) {
        parse_value(read(values, 4 + index * 4), path);
      }
    } else {
      require(values_offset == missing_cell);
    }
    if (child_count != 0) {
      std::pmr::vector<std::uint32_t> children(0, &tree_.memory());
      read_index(children_offset, 0, child_count, children);
      require(children.size() == child_count);
      for (const auto child : children) parse_key(child, offset, path, depth + 1);
    } else {
      require(children_offset == missing_cell);
    }
    check();
  }

  std::span<const std::byte> bytes_;
  EspBcdTree& tree_;
  EspBcdCheckpoint checkpoint_;
  void* context_;
  std::pmr::vector<Cell> cells_;
};
}

EspBcdTree::EspBcdTree(std::pmr::memory_resource& memory)
    : memory_(memory), keys_(&memory), values_(&memory) {}

EspBcdTree::Value::Value(std::string_view path, std::string_view name, std::uint32_t type,
    std::span<const std::byte> data, std::pmr::memory_resource& memory)
    : path(path, &memory), name(name, &memory), type(type),
      data(data.begin(), data.end(), &memory) {}

bool EspBcdTree::ValueLess::operator()(const Value& a, const Value& b) const noexcept {
  return std::tie(a.path, a.name) < std::tie(b.path, b.name);
}

bool EspBcdTree::add_key(std::string_view path) {
  if (sealed_ || !is_canonical_path(path) || keys_.size() >= key_limit ||
      path.size() > names_budget - name_bytes_ || !keys_.emplace(path).second) return false;
  name_bytes_ += path.size();
  return true;
}

bool EspBcdTree::add_value(std::string_view path, std::string_view name,
    std::uint32_t type, std::span<const std::byte> data) {
  if (sealed_ || !keys_.contains(path) || !is_canonical_name(name) || !is_value_type(type) ||
      values_.size() >= value_limit || path.size() + name.size() > names_budget - name_bytes_ ||
      data.size() > value_size_limit || data.size() > payload_budget - payload_bytes_ ||
      !values_.emplace(path, name, type, data, memory_).second) return false;
  name_bytes_ += path.size() + name.size();
  payload_bytes_ += data.size();
  return true;
}

bool EspBcdTree::seal() {
  if (sealed_ || !keys_.contains(std::string_view{})) return false;
  for (const auto& key : keys_) {
    const std::string_view path(key);
    if (path.empty()) continue;
    const auto separator = path.rfind('\\');
    const auto parent = separator == std::string_view::npos ? std::string_view{} :
        path.substr(0, separator);
    if (!keys_.contains(parent)) return false;
  }
  sealed_ = true;
  return true;
}

bool EspBcdTree::same_content(const EspBcdTree& other,
    EspBcdCheckpoint checkpoint, void* context) const noexcept {
  if (!sealed_ || !other.sealed_ || key_count() != other.key_count() ||
      value_count() != other.value_count()) return false;
  const auto equal = [&](const auto& a, const auto& b) {
    return (!checkpoint || checkpoint(context)) && a == b;
  };
  return std::equal(keys_.begin(), keys_.end(), other.keys_.begin(), equal) &&
      std::equal(values_.begin(), values_.end(), other.values_.begin(), equal);
}

std::size_t EspBcdTree::key_count() const noexcept { return keys_.size(); }
std::size_t EspBcdTree::value_count() const noexcept { return values_.size(); }
std::pmr::memory_resource& EspBcdTree::memory() const noexcept { return memory_; }
bool EspBcdTree::sealed() const noexcept { return sealed_; }
const std::pmr::set<std::pmr::string, std::less<>>& EspBcdTree::keys() const noexcept {
  return keys_;
}
std::optional<EspBcdTree::ValueView> EspBcdTree::value(
    std::string_view path, std::string_view name) const noexcept {
  if (!sealed_) return std::nullopt;
  for (const auto& entry : values_) {
    if (entry.path == path && entry.name == name)
      return ValueView{entry.type, entry.data};
  }
  return std::nullopt;
}

bool parse_esp_bcd_hive(std::span<const std::byte> bytes, EspBcdTree& tree,
    EspBcdCheckpoint checkpoint, void* context) {
  if (tree.key_count() != 0 || tree.value_count() != 0) return false;
  try {
    return HiveParser(bytes, tree, checkpoint, context).parse();
  } catch (const InvalidHive&) {
    return false;
  }
}
}
