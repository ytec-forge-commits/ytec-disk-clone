#include "ytec/bootrepair/registry_hive.h"
#include "ytec/bootrepair/winre_bcd.h"
#include "ytec/bootrepair/bcd_store_set.h"

#include "ytec/clonecore/unique_handle.h"

#include <Windows.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ytec::bootrepair {
namespace {

constexpr std::size_t kBaseBlockBytes = 4096;
constexpr std::size_t kBaseChecksumOffset = 0x1FC;
constexpr std::size_t kHiveBinHeaderBytes = 32;
constexpr std::uint64_t kMaximumHiveBytes = 512ULL * 1024ULL * 1024ULL;
constexpr std::size_t kReadChunkBytes = 16U * 1024U * 1024U;
constexpr std::uint32_t kNoCell = 0xFFFFFFFFU;
constexpr std::size_t kMaximumSubkeys = 1U << 20U;
constexpr std::size_t kMaximumValues = 4096;
constexpr std::size_t kMaximumKeyNameBytes = 512;
constexpr std::size_t kMaximumValueNameBytes = 32768;
constexpr std::size_t kMaximumVersionValueBytes = 512;
constexpr std::size_t kMaximumIndexDepth = 8;
constexpr std::uint16_t kKeyCompressedName = 0x0020;
constexpr std::uint16_t kValueCompressedName = 0x0001;

clonecore::Error hive_error(
    const clonecore::ErrorCode code,
    const DWORD native_code,
    std::wstring operation,
    std::wstring message) {
  return clonecore::Error{
      .code = code,
      .native_code = native_code,
      .operation = std::move(operation),
      .message = std::move(message),
  };
}

template <typename T>
clonecore::Result<T> invalid_hive(std::wstring message) {
  return clonecore::Result<T>::failure(hive_error(
      clonecore::ErrorCode::invalid_data,
      ERROR_BADDB,
      L"オフラインWindows SOFTWARE hive解析",
      std::move(message)));
}

bool has_bytes(
    const std::span<const std::byte> bytes,
    const std::size_t offset,
    const std::size_t count) noexcept {
  return offset <= bytes.size() && count <= bytes.size() - offset;
}

bool is_hex_digit(const wchar_t c) noexcept {
  return (c >= L'0' && c <= L'9') ||
      (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

bool is_explicit_bcd_guid(const std::wstring_view guid) noexcept {
  if (guid.size() != 38U || guid.front() != L'{' || guid.back() != L'}') {
    return false;
  }
  bool nonzero = false;
  for (std::size_t index = 1U; index < 37U; ++index) {
    if (index == 9U || index == 14U || index == 19U || index == 24U) {
      if (guid[index] != L'-') {
        return false;
      }
    } else {
      if (!is_hex_digit(guid[index])) {
        return false;
      }
      nonzero = nonzero || guid[index] != L'0';
    }
  }
  return nonzero;
}

bool is_local_bcd_path(const std::wstring& path) {
  if (path.size() < 3U || path.size() > 32760U ||
      !((path[0] >= L'A' && path[0] <= L'Z') ||
        (path[0] >= L'a' && path[0] <= L'z')) ||
      path[1] != L':' || (path[2] != L'\\' && path[2] != L'/') ||
      path.find(L':', 2U) != std::wstring::npos ||
      path.find_first_of(L"\"*?<>|") != std::wstring::npos ||
      std::any_of(path.begin(), path.end(),
                  [](const wchar_t c) { return c < 0x20; })) {
    return false;
  }
  auto normalized = path;
  std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
  return normalized.find(L"\\..\\") == std::wstring::npos &&
      normalized.find(L"\\.\\") == std::wstring::npos &&
      !normalized.ends_with(L"\\..") && !normalized.ends_with(L"\\.");
}

clonecore::Result<std::uint16_t> read_u16(
    const std::span<const std::byte> bytes,
    const std::size_t offset) {
  if (!has_bytes(bytes, offset, sizeof(std::uint16_t))) {
    return invalid_hive<std::uint16_t>(L"16ビット値が範囲外です");
  }
  return clonecore::Result<std::uint16_t>::success(
      static_cast<std::uint16_t>(
          std::to_integer<std::uint8_t>(bytes[offset])) |
      static_cast<std::uint16_t>(
          std::to_integer<std::uint8_t>(bytes[offset + 1]))
          << 8U);
}

clonecore::Result<std::uint32_t> read_u32(
    const std::span<const std::byte> bytes,
    const std::size_t offset) {
  if (!has_bytes(bytes, offset, sizeof(std::uint32_t))) {
    return invalid_hive<std::uint32_t>(L"32ビット値が範囲外です");
  }
  std::uint32_t value{};
  for (std::size_t index = 0; index < sizeof(value); ++index) {
    value |= static_cast<std::uint32_t>(
                 std::to_integer<std::uint8_t>(bytes[offset + index]))
             << (index * 8U);
  }
  return clonecore::Result<std::uint32_t>::success(value);
}

clonecore::Result<std::int32_t> read_i32(
    const std::span<const std::byte> bytes,
    const std::size_t offset) {
  const auto value = read_u32(bytes, offset);
  if (!value) {
    return clonecore::Result<std::int32_t>::failure(value.error());
  }
  return clonecore::Result<std::int32_t>::success(
      static_cast<std::int32_t>(value.value()));
}

bool has_signature(
    const std::span<const std::byte> bytes,
    const std::size_t offset,
    const char first,
    const char second) noexcept {
  return has_bytes(bytes, offset, 2) &&
      std::to_integer<unsigned char>(bytes[offset]) ==
          static_cast<unsigned char>(first) &&
      std::to_integer<unsigned char>(bytes[offset + 1]) ==
          static_cast<unsigned char>(second);
}

clonecore::Result<std::vector<std::byte>> read_hive_file(
    const std::wstring& path,
    const std::uint64_t maximum_bytes = kMaximumHiveBytes) {
  clonecore::UniqueHandle file(CreateFileW(
      path.c_str(),
      GENERIC_READ,
      FILE_SHARE_READ,
      nullptr,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
          FILE_FLAG_SEQUENTIAL_SCAN,
      nullptr));
  if (!file) {
    return clonecore::Result<std::vector<std::byte>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::io_failed,
            L"オフラインWindows SOFTWARE hive読取り",
            GetLastError()));
  }

  FILE_ATTRIBUTE_TAG_INFO attributes{};
  if (!GetFileInformationByHandleEx(
          file.get(),
          FileAttributeTagInfo,
          &attributes,
          sizeof(attributes))) {
    return clonecore::Result<std::vector<std::byte>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::query_failed,
            L"オフラインWindows SOFTWARE hive属性取得",
            GetLastError()));
  }
  if ((attributes.FileAttributes &
       (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
    return clonecore::Result<std::vector<std::byte>>::failure(hive_error(
        clonecore::ErrorCode::unsupported_layout,
        ERROR_REPARSE_TAG_INVALID,
        L"オフラインWindows SOFTWARE hive検証",
        L"ディレクトリまたはreparse pointは使用できません"));
  }

  LARGE_INTEGER size{};
  if (!GetFileSizeEx(file.get(), &size)) {
    return clonecore::Result<std::vector<std::byte>>::failure(
        clonecore::make_win32_error(
            clonecore::ErrorCode::query_failed,
            L"オフラインWindows SOFTWARE hiveサイズ取得",
            GetLastError()));
  }
  if (size.QuadPart < static_cast<LONGLONG>(kBaseBlockBytes) ||
      static_cast<std::uint64_t>(size.QuadPart) > maximum_bytes) {
    return invalid_hive<std::vector<std::byte>>(
        L"hiveサイズが許可範囲外です");
  }

  std::vector<std::byte> bytes;
  try {
    bytes.resize(static_cast<std::size_t>(size.QuadPart));
  } catch (const std::bad_alloc&) {
    return clonecore::Result<std::vector<std::byte>>::failure(hive_error(
        clonecore::ErrorCode::internal_error,
        ERROR_NOT_ENOUGH_MEMORY,
        L"オフラインWindows SOFTWARE hive読取り",
        L"hiveを検証するための有界メモリを確保できません"));
  }

  std::size_t total{};
  while (total < bytes.size()) {
    const std::size_t remaining = bytes.size() - total;
    const DWORD request = static_cast<DWORD>(
        (std::min)(remaining, kReadChunkBytes));
    DWORD received{};
    if (!ReadFile(
            file.get(), bytes.data() + total, request, &received, nullptr)) {
      return clonecore::Result<std::vector<std::byte>>::failure(
          clonecore::make_win32_error(
              clonecore::ErrorCode::io_failed,
              L"オフラインWindows SOFTWARE hive読取り",
              GetLastError()));
    }
    if (received == 0 || received > request) {
      return clonecore::Result<std::vector<std::byte>>::failure(hive_error(
          clonecore::ErrorCode::io_failed,
          ERROR_HANDLE_EOF,
          L"オフラインWindows SOFTWARE hive読取り",
          L"hiveを最後まで読み取れません"));
    }
    total += received;
  }
  return clonecore::Result<std::vector<std::byte>>::success(
      std::move(bytes));
}

struct CellRecord final {
  std::uint32_t relative_offset{};
  std::size_t file_offset{};
  std::size_t size{};
};

struct KeyNode final {
  std::uint32_t subkey_count{};
  std::uint32_t subkey_list{kNoCell};
  std::uint32_t value_count{};
  std::uint32_t value_list{kNoCell};
  std::wstring name;
};

struct RegistryValue final {
  std::uint32_t type{};
  std::vector<std::byte> data;
};

class HiveParser final {
 public:
  explicit HiveParser(std::span<const std::byte> bytes) : bytes_(bytes) {}

  clonecore::Status validate() {
    if (!has_bytes(bytes_, 0, kBaseBlockBytes) ||
        !has_signature(bytes_, 0, 'r', 'e') ||
        !has_signature(bytes_, 2, 'g', 'f')) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"regfベースブロックがありません").error());
    }
    const auto primary_sequence = read_u32(bytes_, 4);
    const auto secondary_sequence = read_u32(bytes_, 8);
    const auto file_type = read_u32(bytes_, 0x1C);
    const auto file_format = read_u32(bytes_, 0x20);
    const auto root_cell = read_u32(bytes_, 0x24);
    const auto bins_bytes = read_u32(bytes_, 0x28);
    const auto stored_checksum = read_u32(bytes_, kBaseChecksumOffset);
    if (!primary_sequence || !secondary_sequence || !file_type ||
        !file_format || !root_cell || !bins_bytes || !stored_checksum) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"ベースブロックが不完全です").error());
    }
    if (primary_sequence.value() != secondary_sequence.value()) {
      return clonecore::Status::failure(invalid_hive<int>(
          L"未反映トランザクションのあるhiveは読み取りません").error());
    }
    if (file_type.value() != 0 || file_format.value() != 1) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"未対応のhive形式です").error());
    }

    std::uint32_t checksum{};
    for (std::size_t offset = 0; offset < kBaseChecksumOffset;
         offset += sizeof(std::uint32_t)) {
      const auto value = read_u32(bytes_, offset);
      if (!value) {
        return clonecore::Status::failure(value.error());
      }
      checksum ^= value.value();
    }
    if (checksum == 0xFFFFFFFFU) {
      checksum = 0xFFFFFFFEU;
    } else if (checksum == 0U) {
      checksum = 1U;
    }
    if (checksum != stored_checksum.value()) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"ベースブロックchecksumが一致しません").error());
    }

    if (bins_bytes.value() == 0 ||
        bins_bytes.value() % kBaseBlockBytes != 0 ||
        bins_bytes.value() > bytes_.size() - kBaseBlockBytes) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"hive bin領域長が不正です").error());
    }
    declared_end_ = kBaseBlockBytes + bins_bytes.value();
    root_cell_ = root_cell.value();

    std::size_t bin_offset = kBaseBlockBytes;
    while (bin_offset < declared_end_) {
      if (!has_bytes(bytes_, bin_offset, kHiveBinHeaderBytes) ||
          !has_signature(bytes_, bin_offset, 'h', 'b') ||
          !has_signature(bytes_, bin_offset + 2, 'i', 'n')) {
        return clonecore::Status::failure(
            invalid_hive<int>(L"hbinヘッダーが不正です").error());
      }
      const auto relative = read_u32(bytes_, bin_offset + 4);
      const auto bin_size = read_u32(bytes_, bin_offset + 8);
      if (!relative || !bin_size) {
        return clonecore::Status::failure(
            invalid_hive<int>(L"hbinヘッダーが不完全です").error());
      }
      if (relative.value() != bin_offset - kBaseBlockBytes ||
          bin_size.value() < kBaseBlockBytes ||
          bin_size.value() % kBaseBlockBytes != 0 ||
          bin_size.value() > declared_end_ - bin_offset) {
        return clonecore::Status::failure(
            invalid_hive<int>(L"hbin位置または長さが不正です").error());
      }

      const std::size_t bin_end = bin_offset + bin_size.value();
      std::size_t cell_offset = bin_offset + kHiveBinHeaderBytes;
      while (cell_offset < bin_end) {
        const auto signed_size = read_i32(bytes_, cell_offset);
        if (!signed_size || signed_size.value() == 0 ||
            signed_size.value() ==
                (std::numeric_limits<std::int32_t>::min)()) {
          return clonecore::Status::failure(
              invalid_hive<int>(L"hive cell長が不正です").error());
        }
        const std::size_t cell_size = static_cast<std::size_t>(
            signed_size.value() < 0
                ? -static_cast<std::int64_t>(signed_size.value())
                : signed_size.value());
        if (cell_size < 8 || cell_size % 8 != 0 ||
            cell_size > bin_end - cell_offset) {
          return clonecore::Status::failure(
              invalid_hive<int>(L"hive cellがbin範囲外です").error());
        }
        if (signed_size.value() < 0) {
          const std::size_t relative_cell = cell_offset - kBaseBlockBytes;
          if (relative_cell >
              (std::numeric_limits<std::uint32_t>::max)()) {
            return clonecore::Status::failure(invalid_hive<int>(
                L"hive cell offsetが32ビット範囲外です").error());
          }
          cells_.push_back(CellRecord{
              .relative_offset = static_cast<std::uint32_t>(relative_cell),
              .file_offset = cell_offset,
              .size = cell_size,
          });
        }
        cell_offset += cell_size;
      }
      if (cell_offset != bin_end) {
        return clonecore::Status::failure(
            invalid_hive<int>(L"hive cell列がbin終端と一致しません").error());
      }
      bin_offset = bin_end;
    }
    if (bin_offset != declared_end_ || cells_.empty()) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"hive bin列が不完全です").error());
    }
    const auto root = cell(root_cell_);
    if (!root) {
      return clonecore::Status::failure(root.error());
    }
    const auto root_node = parse_key(root_cell_);
    if (!root_node) {
      return clonecore::Status::failure(root_node.error());
    }
    return clonecore::success_status();
  }

  clonecore::Result<WindowsCurrentVersionValues> read_current_version() const {
    std::uint32_t current = root_cell_;
    for (const std::wstring_view segment :
         {L"Microsoft", L"Windows NT", L"CurrentVersion"}) {
      const auto child = find_subkey(current, segment);
      if (!child) {
        return clonecore::Result<WindowsCurrentVersionValues>::failure(
            child.error());
      }
      current = child.value();
    }

    const auto major_value = find_value(current, L"CurrentMajorVersionNumber");
    const auto build_value = find_value(current, L"CurrentBuildNumber");
    const auto type_value = find_value(current, L"InstallationType");
    if (!major_value) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          major_value.error());
    }
    if (!build_value) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          build_value.error());
    }
    if (!type_value) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          type_value.error());
    }
    const auto major = decode_dword(major_value.value());
    const auto build = decode_text(build_value.value());
    const auto installation_type = decode_text(type_value.value());
    if (!major) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          major.error());
    }
    if (!build) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          build.error());
    }
    if (!installation_type) {
      return clonecore::Result<WindowsCurrentVersionValues>::failure(
          installation_type.error());
    }
    return clonecore::Result<WindowsCurrentVersionValues>::success(
        WindowsCurrentVersionValues{
            .major = major.value(),
            .build = build.value(),
            .installation_type = installation_type.value(),
        });
  }

  clonecore::Result<std::vector<BcdHiveObject>> read_bcd_objects() const {
    using ObjectsResult = clonecore::Result<std::vector<BcdHiveObject>>;
    const auto objects = find_subkey(root_cell_, L"Objects");
    if (!objects) {
      return ObjectsResult::failure(objects.error());
    }
    const auto parent = parse_key(objects.value());
    if (!parent) {
      return ObjectsResult::failure(parent.error());
    }
    if (parent.value().subkey_count > 256U) {
      return invalid_hive<std::vector<BcdHiveObject>>(
          L"BCD object件数が256件を超えています");
    }
    std::vector<BcdHiveObject> result;
    if (parent.value().subkey_count == 0U) {
      return ObjectsResult::success(std::move(result));
    }
    std::vector<std::uint32_t> visited;
    std::vector<std::uint32_t> keys;
    const auto status = collect_subkeys(
        parent.value().subkey_list, 0U, visited, keys,
        parent.value().subkey_count);
    if (!status) {
      return ObjectsResult::failure(status.error());
    }
    if (keys.size() != parent.value().subkey_count) {
      return invalid_hive<std::vector<BcdHiveObject>>(
          L"BCD object件数がkey宣言と一致しません");
    }
    for (const auto offset : keys) {
      const auto object = parse_key(offset);
      if (!object) {
        return ObjectsResult::failure(object.error());
      }
      if (!is_explicit_bcd_guid(object.value().name)) {
        return invalid_hive<std::vector<BcdHiveObject>>(
            L"BCD objectは明示的な非zero GUIDである必要があります");
      }
      auto guid = object.value().name;
      std::transform(guid.begin(), guid.end(), guid.begin(), [](wchar_t c) {
        return c >= L'A' && c <= L'F' ? static_cast<wchar_t>(c + 32) : c;
      });
      if (std::any_of(result.begin(), result.end(), [&](const auto& prior) {
            return prior.guid == guid;
          })) {
        return invalid_hive<std::vector<BcdHiveObject>>(
            L"BCD object GUIDが重複しています");
      }
      const auto description = find_subkey(offset, L"Description");
      if (!description) {
        return ObjectsResult::failure(description.error());
      }
      const auto type = find_value(description.value(), L"Type");
      if (!type) {
        return ObjectsResult::failure(type.error());
      }
      if (type.value().type != REG_DWORD || type.value().data.size() != 4U) {
        return invalid_hive<std::vector<BcdHiveObject>>(
            L"BCD object Typeは4-byte REG_DWORDである必要があります");
      }
      const auto value = read_u32(type.value().data, 0U);
      if (!value) {
        return ObjectsResult::failure(value.error());
      }
      result.push_back(BcdHiveObject{.guid = std::move(guid), .type = value.value()});
    }
    return ObjectsResult::success(std::move(result));
  }

  using Elements = std::map<std::wstring,BcdHiveElement>;

  clonecore::Result<Elements> read_object_elements(std::wstring_view guid) const {
    using R=clonecore::Result<Elements>;
    const auto objects=find_subkey(root_cell_,L"Objects");
    if(!objects)return R::failure(objects.error());
    const auto object=find_subkey(objects.value(),guid);
    if(!object)return R::failure(object.error());
    const auto folder=find_subkey(object.value(),L"Elements",true);
    if(!folder)return R::failure(folder.error());
    Elements result;
    if(folder.value()==kNoCell)return R::success(std::move(result));
    const auto parent=parse_key(folder.value());
    if(!parent)return R::failure(parent.error());
    const auto count=parent.value().subkey_count;
    if(count>64U || parent.value().value_count!=0U)
      return invalid_hive<Elements>(L"BCD element directory exceeds the supported profile");
    std::vector<std::uint32_t> visited,keys;
    if(count){
      const auto listed=collect_subkeys(parent.value().subkey_list,0,visited,keys,count);
      if(!listed)return R::failure(listed.error());
    }
    if(keys.size()!=count)return invalid_hive<Elements>(L"BCD element count mismatch");
    for(const auto offset:keys){
      auto node=parse_key(offset);
      if(!node)return R::failure(node.error());
      auto& key=node.value().name;
      if(key.size()!=8U || node.value().subkey_count!=0U || node.value().value_count!=1U ||
          !std::all_of(key.begin(),key.end(),[](wchar_t c){
            return (c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')||(c>=L'A'&&c<=L'F');}))
        return invalid_hive<Elements>(L"Unexpected BCD element key");
      std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){
        return c>=L'A'&&c<=L'F'?static_cast<wchar_t>(c+32):c;});
      auto value=find_value(offset,L"Element");
      if(!value)return R::failure(value.error());
      if(!result.emplace(key,BcdHiveElement{value.value().type,std::move(value.value().data)}).second)
        return invalid_hive<Elements>(L"Duplicate BCD element");
    }
    return R::success(std::move(result));
  }

  clonecore::Result<BcdHiveElement> read_bcd_element(
      const std::wstring_view object_guid,
      const std::wstring_view element_id) const {
    std::uint32_t current = root_cell_;
    for (const std::wstring_view segment :
         {std::wstring_view(L"Objects"), object_guid,
          std::wstring_view(L"Elements"), element_id}) {
      const auto child = find_subkey(current, segment);
      if (!child) {
        return clonecore::Result<BcdHiveElement>::failure(child.error());
      }
      current = child.value();
    }
    auto value = find_value(current, L"Element");
    if (!value) {
      return clonecore::Result<BcdHiveElement>::failure(value.error());
    }
    return clonecore::Result<BcdHiveElement>::success(BcdHiveElement{
        .registry_type = value.value().type,
        .bytes = std::move(value.value().data),
    });
  }

  clonecore::Result<std::optional<BcdHiveElement>> read_optional_bcd_element(
      const std::wstring_view object_guid,const std::wstring_view element_id) const {
    using R=clonecore::Result<std::optional<BcdHiveElement>>;
    std::uint32_t current=root_cell_;
    for(const auto segment:{std::wstring_view(L"Objects"),object_guid,std::wstring_view(L"Elements")}){
      auto child=find_subkey(current,segment);if(!child)return R::failure(child.error());current=child.value();
    }
    auto selected=find_subkey(current,element_id,true);
    if(!selected)return R::failure(selected.error());
    if(selected.value()==kNoCell)return R::success(std::nullopt);
    auto value=find_value(selected.value(),L"Element");if(!value)return R::failure(value.error());
    return R::success(BcdHiveElement{value.value().type,std::move(value.value().data)});
  }

 private:
  clonecore::Result<std::span<const std::byte>> cell(
      const std::uint32_t relative_offset) const {
    const auto found = std::lower_bound(
        cells_.begin(),
        cells_.end(),
        relative_offset,
        [](const CellRecord& record, const std::uint32_t value) {
          return record.relative_offset < value;
        });
    if (found == cells_.end() ||
        found->relative_offset != relative_offset ||
        !has_bytes(bytes_, found->file_offset, found->size)) {
      return invalid_hive<std::span<const std::byte>>(
          L"参照先cellが割当済みcellではありません");
    }
    return clonecore::Result<std::span<const std::byte>>::success(
        bytes_.subspan(found->file_offset, found->size));
  }

  clonecore::Result<std::wstring> decode_name(
      const std::span<const std::byte> bytes,
      const std::size_t offset,
      const std::size_t length,
      const bool compressed,
      const std::size_t maximum) const {
    if (length > maximum || !has_bytes(bytes, offset, length)) {
      return invalid_hive<std::wstring>(L"レジストリ名が範囲外です");
    }
    if (!compressed && length % sizeof(wchar_t) != 0) {
      return invalid_hive<std::wstring>(
          L"Unicodeレジストリ名の長さが不正です");
    }
    std::wstring name;
    try {
      name.reserve(compressed ? length : length / sizeof(wchar_t));
    } catch (const std::bad_alloc&) {
      return clonecore::Result<std::wstring>::failure(hive_error(
          clonecore::ErrorCode::internal_error,
          ERROR_NOT_ENOUGH_MEMORY,
          L"オフラインWindows SOFTWARE hive解析",
          L"レジストリ名を検証するメモリを確保できません"));
    }
    if (compressed) {
      for (std::size_t index = 0; index < length; ++index) {
        name.push_back(static_cast<wchar_t>(
            std::to_integer<std::uint8_t>(bytes[offset + index])));
      }
    } else {
      for (std::size_t index = 0; index < length; index += 2) {
        const auto character = read_u16(bytes, offset + index);
        if (!character) {
          return clonecore::Result<std::wstring>::failure(character.error());
        }
        name.push_back(static_cast<wchar_t>(character.value()));
      }
    }
    if (name.find(L'\0') != std::wstring::npos) {
      return invalid_hive<std::wstring>(
          L"レジストリ名にNULが含まれています");
    }
    return clonecore::Result<std::wstring>::success(std::move(name));
  }

  clonecore::Result<KeyNode> parse_key(
      const std::uint32_t key_offset) const {
    const auto key_cell = cell(key_offset);
    if (!key_cell) {
      return clonecore::Result<KeyNode>::failure(key_cell.error());
    }
    const auto bytes = key_cell.value();
    if (bytes.size() < 80 || !has_signature(bytes, 4, 'n', 'k')) {
      return invalid_hive<KeyNode>(L"nk key cellが不正です");
    }
    const auto flags = read_u16(bytes, 6);
    const auto subkey_count = read_u32(bytes, 24);
    const auto subkey_list = read_u32(bytes, 32);
    const auto value_count = read_u32(bytes, 40);
    const auto value_list = read_u32(bytes, 44);
    const auto name_length = read_u16(bytes, 76);
    if (!flags || !subkey_count || !subkey_list || !value_count ||
        !value_list || !name_length) {
      return invalid_hive<KeyNode>(L"nk key cellが不完全です");
    }
    if (subkey_count.value() > kMaximumSubkeys ||
        value_count.value() > kMaximumValues) {
      return invalid_hive<KeyNode>(L"keyの要素数が安全上限を超えています");
    }
    const auto name = decode_name(
        bytes,
        80,
        name_length.value(),
        (flags.value() & kKeyCompressedName) != 0,
        kMaximumKeyNameBytes);
    if (!name) {
      return clonecore::Result<KeyNode>::failure(name.error());
    }
    return clonecore::Result<KeyNode>::success(KeyNode{
        .subkey_count = subkey_count.value(),
        .subkey_list = subkey_list.value(),
        .value_count = value_count.value(),
        .value_list = value_list.value(),
        .name = name.value(),
    });
  }

  clonecore::Status collect_subkeys(
      const std::uint32_t list_offset,
      const std::size_t depth,
      std::vector<std::uint32_t>& visited,
      std::vector<std::uint32_t>& keys,
      const std::size_t expected) const {
    if (depth > kMaximumIndexDepth || list_offset == kNoCell ||
        std::find(visited.begin(), visited.end(), list_offset) !=
            visited.end()) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"subkey indexが循環または深すぎます").error());
    }
    visited.push_back(list_offset);
    const auto list_cell = cell(list_offset);
    if (!list_cell) {
      return clonecore::Status::failure(list_cell.error());
    }
    const auto bytes = list_cell.value();
    if (bytes.size() < 8) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"subkey index cellが短すぎます").error());
    }
    const auto count = read_u16(bytes, 6);
    if (!count) {
      return clonecore::Status::failure(count.error());
    }
    const bool direct = has_signature(bytes, 4, 'l', 'i');
    const bool hashed = has_signature(bytes, 4, 'l', 'f') ||
        has_signature(bytes, 4, 'l', 'h');
    const bool indirect = has_signature(bytes, 4, 'r', 'i');
    if (!direct && !hashed && !indirect) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"未知のsubkey index形式です").error());
    }
    const std::size_t stride = hashed ? 8U : 4U;
    const std::size_t count_value = count.value();
    if (count_value > expected ||
        count_value > (bytes.size() - 8U) / stride) {
      return clonecore::Status::failure(
          invalid_hive<int>(L"subkey index件数がcell範囲外です").error());
    }
    for (std::size_t index = 0; index < count_value; ++index) {
      const auto entry = read_u32(bytes, 8U + index * stride);
      if (!entry) {
        return clonecore::Status::failure(entry.error());
      }
      if (indirect) {
        const auto status = collect_subkeys(
            entry.value(), depth + 1U, visited, keys, expected);
        if (!status) {
          return status;
        }
      } else {
        if (keys.size() >= expected ||
            std::find(keys.begin(), keys.end(), entry.value()) != keys.end()) {
          return clonecore::Status::failure(
              invalid_hive<int>(L"subkey indexに重複があります").error());
        }
        keys.push_back(entry.value());
      }
    }
    return clonecore::success_status();
  }

  clonecore::Result<std::uint32_t> find_subkey(
      const std::uint32_t parent_offset,
      const std::wstring_view expected_name,
      const bool allow_missing=false) const {
    const auto parent = parse_key(parent_offset);
    if (!parent) {
      return clonecore::Result<std::uint32_t>::failure(parent.error());
    }
    if (parent.value().subkey_count == 0 ||
        parent.value().subkey_list == kNoCell) {
      if(allow_missing && parent.value().subkey_count==0U && parent.value().subkey_list==kNoCell)
        return clonecore::Result<std::uint32_t>::success(kNoCell);
      return invalid_hive<std::uint32_t>(L"必須subkeyがありません");
    }
    std::vector<std::uint32_t> visited;
    std::vector<std::uint32_t> keys;
    try {
      keys.reserve(parent.value().subkey_count);
    } catch (const std::bad_alloc&) {
      return clonecore::Result<std::uint32_t>::failure(hive_error(
          clonecore::ErrorCode::internal_error,
          ERROR_NOT_ENOUGH_MEMORY,
          L"オフラインWindows SOFTWARE hive解析",
          L"subkey検証メモリを確保できません"));
    }
    const auto status = collect_subkeys(
        parent.value().subkey_list,
        0,
        visited,
        keys,
        parent.value().subkey_count);
    if (!status) {
      return clonecore::Result<std::uint32_t>::failure(status.error());
    }
    if (keys.size() != parent.value().subkey_count) {
      return invalid_hive<std::uint32_t>(
          L"subkey件数がnk宣言と一致しません");
    }
    std::uint32_t match{kNoCell};
    for (const auto key_offset : keys) {
      const auto key = parse_key(key_offset);
      if (!key) {
        return clonecore::Result<std::uint32_t>::failure(key.error());
      }
      if (_wcsicmp(
              key.value().name.c_str(),
              std::wstring(expected_name).c_str()) == 0) {
        if (match != kNoCell) {
          return invalid_hive<std::uint32_t>(
              L"必須subkeyが重複しています");
        }
        match = key_offset;
      }
    }
    if (match == kNoCell) {
      if(allow_missing)return clonecore::Result<std::uint32_t>::success(kNoCell);
      return invalid_hive<std::uint32_t>(L"必須subkeyが見つかりません");
    }
    return clonecore::Result<std::uint32_t>::success(match);
  }

  clonecore::Result<RegistryValue> parse_value(
      const std::uint32_t value_offset,
      const std::wstring_view expected_name,
      bool& matched) const {
    matched = false;
    const auto value_cell = cell(value_offset);
    if (!value_cell) {
      return clonecore::Result<RegistryValue>::failure(value_cell.error());
    }
    const auto bytes = value_cell.value();
    if (bytes.size() < 24 || !has_signature(bytes, 4, 'v', 'k')) {
      return invalid_hive<RegistryValue>(L"vk value cellが不正です");
    }
    const auto name_length = read_u16(bytes, 6);
    const auto data_length_field = read_u32(bytes, 8);
    const auto data_offset = read_u32(bytes, 12);
    const auto type = read_u32(bytes, 16);
    const auto flags = read_u16(bytes, 20);
    if (!name_length || !data_length_field || !data_offset || !type ||
        !flags) {
      return invalid_hive<RegistryValue>(L"vk value cellが不完全です");
    }
    const auto name = decode_name(
        bytes,
        24,
        name_length.value(),
        (flags.value() & kValueCompressedName) != 0,
        kMaximumValueNameBytes);
    if (!name) {
      return clonecore::Result<RegistryValue>::failure(name.error());
    }
    const std::wstring expected(expected_name);
    if (_wcsicmp(name.value().c_str(), expected.c_str()) != 0) {
      return clonecore::Result<RegistryValue>::success(RegistryValue{});
    }
    matched = true;

    const bool inline_data =
        (data_length_field.value() & 0x80000000U) != 0;
    const std::size_t data_length =
        data_length_field.value() & 0x7FFFFFFFU;
    if (data_length == 0 || data_length > kMaximumVersionValueBytes) {
      return invalid_hive<RegistryValue>(
          L"必須valueのデータ長が許可範囲外です");
    }
    RegistryValue value{.type = type.value()};
    try {
      value.data.resize(data_length);
    } catch (const std::bad_alloc&) {
      return clonecore::Result<RegistryValue>::failure(hive_error(
          clonecore::ErrorCode::internal_error,
          ERROR_NOT_ENOUGH_MEMORY,
          L"オフラインWindows SOFTWARE hive解析",
          L"value検証メモリを確保できません"));
    }
    if (inline_data) {
      if (data_length > sizeof(std::uint32_t) ||
          !has_bytes(bytes, 12, data_length)) {
        return invalid_hive<RegistryValue>(
            L"inline valueデータ長が不正です");
      }
      std::copy_n(bytes.begin() + 12, data_length, value.data.begin());
    } else {
      const auto data_cell = cell(data_offset.value());
      if (!data_cell || data_cell.value().size() < 4U + data_length) {
        return invalid_hive<RegistryValue>(
            L"valueデータcellが範囲外です");
      }
      std::copy_n(
          data_cell.value().begin() + 4,
          data_length,
          value.data.begin());
    }
    return clonecore::Result<RegistryValue>::success(std::move(value));
  }

  clonecore::Result<RegistryValue> find_value(
      const std::uint32_t key_offset,
      const std::wstring_view expected_name) const {
    const auto key = parse_key(key_offset);
    if (!key) {
      return clonecore::Result<RegistryValue>::failure(key.error());
    }
    if (key.value().value_count == 0 || key.value().value_list == kNoCell) {
      return invalid_hive<RegistryValue>(L"必須valueがありません");
    }
    const auto list = cell(key.value().value_list);
    if (!list) {
      return clonecore::Result<RegistryValue>::failure(list.error());
    }
    if (key.value().value_count > (list.value().size() - 4U) / 4U) {
      return invalid_hive<RegistryValue>(L"value listがcell範囲外です");
    }
    bool found{};
    RegistryValue result;
    for (std::size_t index = 0; index < key.value().value_count; ++index) {
      const auto offset = read_u32(list.value(), 4U + index * 4U);
      if (!offset) {
        return clonecore::Result<RegistryValue>::failure(offset.error());
      }
      bool matched{};
      const auto value = parse_value(offset.value(), expected_name, matched);
      if (!value) {
        return clonecore::Result<RegistryValue>::failure(value.error());
      }
      if (matched) {
        if (found) {
          return invalid_hive<RegistryValue>(L"必須valueが重複しています");
        }
        result = value.value();
        found = true;
      }
    }
    if (!found) {
      return invalid_hive<RegistryValue>(L"必須valueが見つかりません");
    }
    return clonecore::Result<RegistryValue>::success(std::move(result));
  }

  clonecore::Result<std::uint32_t> decode_dword(
      const RegistryValue& value) const {
    if (value.type != REG_DWORD || value.data.size() != 4) {
      return invalid_hive<std::uint32_t>(
          L"CurrentMajorVersionNumberの型または長さが不正です");
    }
    return read_u32(value.data, 0);
  }

  clonecore::Result<std::wstring> decode_text(
      const RegistryValue& value) const {
    if ((value.type != REG_SZ && value.type != REG_EXPAND_SZ) ||
        value.data.size() < sizeof(wchar_t) ||
        value.data.size() % sizeof(wchar_t) != 0) {
      return invalid_hive<std::wstring>(
          L"必須文字列valueの型または長さが不正です");
    }
    std::wstring text;
    try {
      text.reserve(value.data.size() / sizeof(wchar_t));
    } catch (const std::bad_alloc&) {
      return clonecore::Result<std::wstring>::failure(hive_error(
          clonecore::ErrorCode::internal_error,
          ERROR_NOT_ENOUGH_MEMORY,
          L"オフラインWindows SOFTWARE hive解析",
          L"文字列value検証メモリを確保できません"));
    }
    for (std::size_t offset = 0; offset < value.data.size(); offset += 2) {
      const auto character = read_u16(value.data, offset);
      if (!character) {
        return clonecore::Result<std::wstring>::failure(character.error());
      }
      text.push_back(static_cast<wchar_t>(character.value()));
    }
    while (!text.empty() && text.back() == L'\0') {
      text.pop_back();
    }
    if (text.empty() || text.find(L'\0') != std::wstring::npos) {
      return invalid_hive<std::wstring>(
          L"必須文字列valueが空または途中で終端されています");
    }
    return clonecore::Result<std::wstring>::success(std::move(text));
  }

  std::span<const std::byte> bytes_;
  std::vector<CellRecord> cells_;
  std::size_t declared_end_{};
  std::uint32_t root_cell_{kNoCell};
};

}  // namespace

namespace {
clonecore::Status validate_winre_bcd_bindings_impl(
    const std::wstring* hive_path,std::span<const std::byte> snapshot,
    const WinReBcdBinding& expected,bool source_recovery_root_padding=false) {
  const auto failure=[](bool argument=false){return clonecore::Status::failure(hive_error(
      argument?clonecore::ErrorCode::invalid_argument:clonecore::ErrorCode::verification_failed,
      argument?ERROR_INVALID_PARAMETER:ERROR_INVALID_DATA,
      L"BCD WinRE参照の整合確認 / BCD WinRE binding verification",
      L"確認したBCDの参照関係と対象が一致しません。 / The BCD bindings do not match the reviewed target."));};
  const auto equal=[](std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  const auto& w=expected.windows_loader_guid;const auto& r=expected.recovery_loader_guid;const auto& o=expected.ramdisk_options_guid;
  const BcdDeviceReference windows_shape{.partition=expected.windows_partition};
  const BcdDeviceReference recovery_shape{.partition=expected.recovery_partition};
  if((hive_path&&!is_local_bcd_path(*hive_path))||!is_explicit_bcd_guid(w)||!is_explicit_bcd_guid(r)||!is_explicit_bcd_guid(o)||
      equal(w,r)||equal(w,o)||equal(r,o)||
      !validate_bcd_partition_reference(windows_shape,expected.windows_partition)||
      !validate_bcd_partition_reference(recovery_shape,expected.recovery_partition)||
      expected.windows_partition.index()!=expected.recovery_partition.index()||
      (expected.firmware!=BcdBootFirmware::bios&&expected.firmware!=BcdBootFirmware::uefi)||
      (!equal(expected.recovery_directory,L"\\Recovery\\WindowsRE")&&!equal(expected.recovery_directory,L"\\Windows\\System32\\Recovery")))return failure(true);
  if(const auto* m=std::get_if<BcdMbrPartitionReference>(&expected.windows_partition)){
    if(m->signature!=std::get<BcdMbrPartitionReference>(expected.recovery_partition).signature)return failure(true);
  }else if(std::get<BcdGptPartitionReference>(expected.windows_partition).disk_guid!=std::get<BcdGptPartitionReference>(expected.recovery_partition).disk_guid)return failure(true);
  GUID options_guid{};
  if(FAILED(CLSIDFromString(o.c_str(),&options_guid)))return failure(true);
  BcdDeviceGuid options{};static_assert(sizeof(options_guid)==options.size());std::memcpy(options.data(),&options_guid,options.size());
  std::vector<std::byte> owned_snapshot;
  if(hive_path){
    auto bytes=read_hive_file(*hive_path,16ULL*1024ULL*1024ULL);
    if(!bytes)return clonecore::Status::failure(bytes.error());
    owned_snapshot=bytes.take_value();snapshot=owned_snapshot;
  }
  if(snapshot.size()<kBaseBlockBytes||snapshot.size()>16U*1024U*1024U)return failure();
  HiveParser parser(snapshot);const auto parsed=parser.validate();if(!parsed)return parsed;
  const auto objects=parser.read_bcd_objects();if(!objects)return clonecore::Status::failure(objects.error());
  for(const auto& role:{std::pair{std::wstring_view(w),0x10200003U},std::pair{std::wstring_view(r),0x10200003U},std::pair{std::wstring_view(o),0x30000000U}}){
    const auto found=std::find_if(objects.value().begin(),objects.value().end(),[&](const auto& obj){return equal(obj.guid,role.first);});
    if(found==objects.value().end()||found->type!=role.second)return failure();
  }
  const auto text_matches=[&](std::wstring_view object,std::wstring_view id,DWORD type,std::wstring_view text,std::size_t terminators=1U){
    const auto value=parser.read_bcd_element(object,id);
    if(!value||value.value().registry_type!=type)return false;
    const auto length=value.value().bytes.size();
    // Observed native source recovery systemroot is REG_SZ with two zero
    // WCHARs. Permit exactly that representation only for source inspection;
    // target/prepared verification retains its canonical one-terminator rule.
    const bool padded_source_root=source_recovery_root_padding&&type==REG_SZ&&
        equal(object,r)&&id==L"22000002"&&terminators==1U&&length==(text.size()+2U)*2U;
    if(length!=(text.size()+terminators)*2U&&!padded_source_root)return false;
    std::wstring actual;actual.reserve(text.size());
    for(std::size_t i=0;i<text.size();++i){const auto c=read_u16(value.value().bytes,i*2U);if(!c)return false;actual.push_back(static_cast<wchar_t>(c.value()));}
    if(!equal(actual,text))return false;
    return std::all_of(value.value().bytes.begin()+text.size()*2U,value.value().bytes.end(),[](auto b){return b==std::byte{};});
  };
  const auto true_flag=[&](std::wstring_view object,std::wstring_view id){const auto value=parser.read_bcd_element(object,id);
    return value&&value.value().registry_type==REG_BINARY&&value.value().bytes==std::vector<std::byte>{std::byte{1U}};};
  const auto device_matches=[&](std::wstring_view object,std::wstring_view id,const BcdPartitionReference& partition_expected,bool ramdisk){
    const auto raw=parser.read_bcd_element(object,id);if(!raw)return false;
    const auto d=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
    if(!d||!validate_bcd_partition_reference(d.value(),partition_expected))return false;
    if(ramdisk)return d.value().kind==BcdDeviceReferenceKind::ramdisk_file&&d.value().additional_options==options&&
      equal(d.value().relative_file_path,expected.recovery_directory+L"\\Winre.wim");
    return d.value().kind==BcdDeviceReferenceKind::partition&&d.value().additional_options==BcdDeviceGuid{}&&d.value().relative_file_path.empty();
  };
  const auto loader_path=expected.firmware==BcdBootFirmware::bios?L"\\Windows\\System32\\winload.exe":L"\\Windows\\System32\\winload.efi";
  for(const auto object:{std::wstring_view(w),std::wstring_view(r)})
    if(!text_matches(object,L"12000002",REG_SZ,loader_path)||!text_matches(object,L"22000002",REG_SZ,L"\\Windows"))return failure();
  if(!device_matches(w,L"11000001",expected.windows_partition,false)||!device_matches(w,L"21000001",expected.windows_partition,false)||
      !device_matches(r,L"11000001",expected.recovery_partition,true)||!device_matches(r,L"21000001",expected.recovery_partition,true)||
      !device_matches(o,L"31000003",expected.recovery_partition,false)||
      !text_matches(o,L"32000004",REG_SZ,expected.recovery_directory+L"\\boot.sdi")||
      !text_matches(w,L"14000008",REG_MULTI_SZ,r,2U)||!true_flag(w,L"16000009")||!true_flag(r,L"26000022"))return failure();
  const auto main_pe=parser.read_optional_bcd_element(w,L"26000022");
  if(!main_pe)return clonecore::Status::failure(main_pe.error());
  if(main_pe.value()&&(main_pe.value()->registry_type!=REG_BINARY||main_pe.value()->bytes!=std::vector<std::byte>{std::byte{}}))return failure();
  return clonecore::success_status();
}
}  // namespace

clonecore::Status validate_winre_bcd_bindings(
    const std::span<const std::byte> snapshot,const WinReBcdBinding& expected) {
  return validate_winre_bcd_bindings_impl(nullptr,snapshot,expected);
}

clonecore::Result<WinReBcdBinding> inspect_enabled_source_winre_bcd(
    std::span<const std::byte> snapshot,const WinReBcdSourceRequest& request) {
  using R=clonecore::Result<WinReBcdBinding>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"コピー元WinRE BCDの照合 / Source WinRE BCD verification",
      L"コピー元の有効な回復設定を一意に確認できません。 / Enabled source recovery settings could not be uniquely verified.");
  const auto equal=[](std::wstring_view a,std::wstring_view b){
    return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;
  };
  const auto& wpart=request.windows_partition;const auto& rpart=request.recovery_partition;
  if(snapshot.size()<kBaseBlockBytes||snapshot.size()>16U*1024U*1024U||
      !is_explicit_bcd_guid(request.recovery_loader_guid)||
      !validate_bcd_partition_reference(BcdDeviceReference{.partition=wpart},wpart)||
      !validate_bcd_partition_reference(BcdDeviceReference{.partition=rpart},rpart)||wpart.index()!=rpart.index()||
      (request.firmware!=BcdBootFirmware::bios&&request.firmware!=BcdBootFirmware::uefi)||
      (!equal(request.recovery_directory,L"\\Recovery\\WindowsRE")&&
       !equal(request.recovery_directory,L"\\Windows\\System32\\Recovery")))return R::failure(invalid);
  if(const auto* m=std::get_if<BcdMbrPartitionReference>(&wpart)) {
    if(m->signature!=std::get<BcdMbrPartitionReference>(rpart).signature)return R::failure(invalid);
  }else if(std::get<BcdGptPartitionReference>(wpart).disk_guid!=
      std::get<BcdGptPartitionReference>(rpart).disk_guid)return R::failure(invalid);
  HiveParser parser(snapshot);const auto valid=parser.validate();if(!valid)return R::failure(valid.error());
  const auto objects=parser.read_bcd_objects();if(!objects)return R::failure(objects.error());
  const auto raw=parser.read_bcd_element(request.recovery_loader_guid,L"11000001");
  if(!raw)return R::failure(raw.error());
  const auto recovery=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
  if(!recovery||recovery.value().kind!=BcdDeviceReferenceKind::ramdisk_file||
      !validate_bcd_partition_reference(recovery.value(),rpart))return R::failure(invalid);
  GUID options{};static_assert(sizeof(options)==sizeof(BcdDeviceGuid));
  std::memcpy(&options,recovery.value().additional_options.data(),sizeof(options));
  std::array<wchar_t,39> option_text{};
  if(IsEqualGUID(options,GUID_NULL)||StringFromGUID2(options,option_text.data(),
      static_cast<int>(option_text.size()))!=39)return R::failure(invalid);
  std::wstring options_id(option_text.data());
  std::transform(options_id.begin(),options_id.end(),options_id.begin(),[](wchar_t c){
    return c>=L'A'&&c<=L'F'?static_cast<wchar_t>(c+(L'a'-L'A')):c;
  });
  const auto plain_windows=[&](std::wstring_view object,std::wstring_view id)->clonecore::Result<bool>{
    using T=clonecore::Result<bool>;const auto value=parser.read_bcd_element(object,id);
    if(!value)return T::failure(value.error());
    const auto device=parse_bcd_device_reference(value.value().registry_type,value.value().bytes);
    if(!device)return T::failure(device.error());
    return T::success(device.value().kind==BcdDeviceReferenceKind::partition&&
        device.value().additional_options==BcdDeviceGuid{}&&device.value().relative_file_path.empty()&&
        validate_bcd_partition_reference(device.value(),wpart).has_value());
  };
  std::optional<WinReBcdBinding> selected;
  for(const auto& object:objects.value()) {
    if(object.type!=0x10200003U||equal(object.guid,request.recovery_loader_guid))continue;
    const auto device=plain_windows(object.guid,L"11000001"),osdevice=plain_windows(object.guid,L"21000001");
    if(!device||!osdevice)return R::failure(invalid);
    if(!device.value()&&!osdevice.value())continue;
    if(!device.value()||!osdevice.value()||selected)return R::failure(invalid);
    WinReBcdBinding binding{object.guid,request.recovery_loader_guid,options_id,wpart,rpart,
        request.firmware,request.recovery_directory};
    const auto graph=validate_winre_bcd_bindings_impl(nullptr,snapshot,binding,true);
    if(!graph)return R::failure(graph.error());
    selected=std::move(binding);
  }
  if(!selected)return R::failure(invalid);
  return R::success(std::move(*selected));
}

static clonecore::Result<UefiClonedSourceBootGraph> inspect_uefi_rebind_profile_impl(
    std::span<const std::byte> snapshot,const BcdGptPartitionReference& input_esp,
    const BcdGptPartitionReference& input_windows,bool input_esp_on_windows_disk) {
  using R=clonecore::Result<UefiClonedSourceBootGraph>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"UEFI Windows BCD再結合 / UEFI Windows BCD rebind",
      L"作業BCDのWindows/ESPと対象GPTを一意に結べません。 / Scratch BCD and target GPT roles could not be bound uniquely.");
  const auto valid_partition=[](const BcdGptPartitionReference& part){
    return validate_bcd_partition_reference(BcdDeviceReference{.partition=part},part).has_value();};
  if(snapshot.size()<kBaseBlockBytes||snapshot.size()>16U*1024U*1024U||
      !valid_partition(input_esp)||!valid_partition(input_windows)||
      (input_esp.disk_guid==input_windows.disk_guid)!=input_esp_on_windows_disk||
      (input_esp_on_windows_disk&&
          input_esp.partition_guid==input_windows.partition_guid))
    return R::failure(invalid);
  const auto equal=[](std::wstring_view a,std::wstring_view b){
    return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  HiveParser parser(snapshot);
  auto checked=parser.validate();if(!checked)return R::failure(checked.error());
  auto objects=parser.read_bcd_objects();if(!objects)return R::failure(objects.error());
  const auto type_of=[&](std::wstring_view id)->std::optional<std::uint32_t>{
    for(const auto& object:objects.value())if(equal(object.guid,id))return object.type;
    return std::nullopt;};
  const auto text=[&](const BcdHiveElement& element,bool allow_one_extra_zero=false)->std::optional<std::wstring>{
    if(element.registry_type!=REG_SZ||element.bytes.size()<4U||
        element.bytes.size()>512U||element.bytes.size()%2U!=0U)return std::nullopt;
    const bool padded=allow_one_extra_zero&&element.bytes.size()>=6U&&
        std::all_of(element.bytes.end()-4U,element.bytes.end(),
            [](std::byte byte){return byte==std::byte{};});
    const auto ending=padded?4U:2U;
    std::wstring value;value.reserve((element.bytes.size()-ending)/2U);
    for(std::size_t i=0;i<element.bytes.size()-ending;i+=2U){
      auto ch=read_u16(element.bytes,i);
      if(!ch||ch.value()==0U)return std::nullopt;
      value.push_back(static_cast<wchar_t>(ch.value()));
    }
    if(!std::all_of(element.bytes.end()-ending,element.bytes.end(),
        [](std::byte byte){return byte==std::byte{};}))return std::nullopt;
    return value;
  };
  const auto text_is=[&](std::wstring_view object,std::wstring_view element,
      std::wstring_view expected,bool allow_one_extra_zero=false){
    auto raw=parser.read_bcd_element(object,element);
    if(!raw)return false;
    auto value=text(raw.value(),allow_one_extra_zero);return value&&equal(*value,expected);};
  const auto plain_partition=[&](std::wstring_view object,std::wstring_view element,
      const BcdGptPartitionReference& expected)->clonecore::Result<bool>{
    using B=clonecore::Result<bool>;
    auto raw=parser.read_bcd_element(object,element);
    if(!raw)return B::failure(raw.error());
    auto device=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
    if(!device)return B::failure(device.error());
    return B::success(device.value().kind==BcdDeviceReferenceKind::partition&&
        device.value().additional_options==BcdDeviceGuid{}&&
        device.value().relative_file_path.empty()&&
        validate_bcd_partition_reference(device.value(),expected).has_value());
  };
  std::optional<std::wstring> loader;
  for(const auto& object:objects.value())if(object.type==0x10200003U){
    auto device=plain_partition(object.guid,L"11000001",input_windows);
    auto osdevice=plain_partition(object.guid,L"21000001",input_windows);
    if(!device||!osdevice)return R::failure(invalid);
    if(!device.value()&&!osdevice.value())continue;
    auto pe=parser.read_optional_bcd_element(object.guid,L"26000022");
    if(!pe)return R::failure(pe.error());
    if(!device.value()||!osdevice.value()||loader||
        !text_is(object.guid,L"12000002",L"\\Windows\\System32\\winload.efi")||
        !text_is(object.guid,L"22000002",L"\\Windows")||
        (pe.value()&&(pe.value()->registry_type!=REG_BINARY||
            pe.value()->bytes!=std::vector<std::byte>{std::byte{}})))
      return R::failure(invalid);
    loader=object.guid;
  }
  constexpr std::wstring_view bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  if(!loader||type_of(bootmgr)!=0x10100002U||
      !text_is(bootmgr,L"12000002",L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
          input_esp_on_windows_disk)||
      !text_is(bootmgr,L"23000003",*loader))return R::failure(invalid);
  const auto bootmgr_path=parser.read_bcd_element(bootmgr,L"12000002");
  if(!bootmgr_path)return R::failure(invalid);
  const bool normalize_bootmgr_path=input_esp_on_windows_disk&&
      bootmgr_path.value().bytes.size()==
          (std::wstring_view(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi").size()+2U)*2U;
  auto display=parser.read_bcd_element(bootmgr,L"24000001");
  if(!display||display.value().registry_type!=REG_MULTI_SZ||
      display.value().bytes.size()!=loader->size()*2U+4U)return R::failure(invalid);
  for(std::size_t i=0;i<loader->size();++i){
    auto ch=read_u16(display.value().bytes,i*2U);
    if(!ch||towupper(static_cast<wchar_t>(ch.value()))!=towupper((*loader)[i]))
      return R::failure(invalid);
  }
  if(!std::all_of(display.value().bytes.end()-4U,display.value().bytes.end(),
      [](std::byte value){return value==std::byte{};}))return R::failure(invalid);
  auto scratch_device=plain_partition(bootmgr,L"11000001",input_esp);
  if(!scratch_device||!scratch_device.value())return R::failure(invalid);
  UefiClonedSourceBootGraph profile;profile.windows_loader_guid=*loader;
  profile.normalize_bootmgr_path=normalize_bootmgr_path;
  auto resume=parser.read_optional_bcd_element(*loader,L"23000003");
  if(!resume)return R::failure(resume.error());
  if(resume.value()){
    auto id=text(*resume.value());
    if(!id||!is_explicit_bcd_guid(*id)||type_of(*id)!=0x10200004U)
      return R::failure(invalid);
    auto resume_device=plain_partition(*id,L"11000001",input_windows);
    auto filedevice=parser.read_optional_bcd_element(*id,L"21000001");
    if(!resume_device||!resume_device.value()||!filedevice||
        !text_is(*id,L"12000002",L"\\Windows\\System32\\winresume.efi")||
        !text_is(*id,L"22000002",L"\\hiberfil.sys"))return R::failure(invalid);
    if(filedevice.value()){
      auto present=plain_partition(*id,L"21000001",input_windows);
      if(!present||!present.value())return R::failure(invalid);
    }
    profile.resume_loader_guid=*id;
  }
  return R::success(std::move(profile));
}

static clonecore::Result<UefiWindowsRebindPlan> build_uefi_rebind_plan_impl(
    std::span<const std::byte> snapshot,const UefiWindowsRebindRequest& request,
    const BcdGptPartitionReference& input_windows,bool input_esp_on_windows_disk) {
  using R=clonecore::Result<UefiWindowsRebindPlan>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"UEFI Windows BCD再結合 / UEFI Windows BCD rebind",
      L"作業BCDのWindows/ESPと対象GPTを一意に結べません。 / Scratch BCD and target GPT roles could not be bound uniquely.");
  const auto valid_partition=[](const BcdGptPartitionReference& part){
    return validate_bcd_partition_reference(BcdDeviceReference{.partition=part},part).has_value();};
  const auto native_volume=[](std::wstring_view name){
    constexpr std::wstring_view prefix=L"\\Device\\HarddiskVolume";
    if(!name.starts_with(prefix)||name.size()<=prefix.size()||
        name.size()>prefix.size()+10U||name[prefix.size()]==L'0')return false;
    std::uint64_t number{};
    for(auto ch:name.substr(prefix.size())){
      if(ch<L'0'||ch>L'9')return false;
      number=number*10U+static_cast<unsigned>(ch-L'0');
    }
    return number<=MAXDWORD;
  };
  if(!valid_partition(request.target_windows)||!valid_partition(request.target_esp)||
      (input_esp_on_windows_disk&&request.target_windows.disk_guid==input_windows.disk_guid)||
      request.target_windows.disk_guid!=request.target_esp.disk_guid||
      request.target_windows.partition_guid==request.target_esp.partition_guid||
      !native_volume(request.target_windows_native_volume)||
      !native_volume(request.target_esp_native_volume)||
      request.target_windows_native_volume==request.target_esp_native_volume)
    return R::failure(invalid);
  auto profile=inspect_uefi_rebind_profile_impl(snapshot,request.scratch_esp,
      input_windows,input_esp_on_windows_disk);
  if(!profile)return R::failure(profile.error());
  UefiWindowsRebindPlan plan;plan.windows_loader_guid=profile.value().windows_loader_guid;
  plan.resume_loader_guid=profile.value().resume_loader_guid;
  plan.command_tails={
      {L"/set",plan.windows_loader_guid,L"device",L"partition="+request.target_windows_native_volume},
      {L"/set",plan.windows_loader_guid,L"osdevice",L"partition="+request.target_windows_native_volume}};
  if(profile.value().normalize_bootmgr_path)plan.command_tails.push_back(
      {L"/set",L"{bootmgr}",L"path",L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"});
  if(plan.resume_loader_guid){
    plan.command_tails.push_back({L"/set",*plan.resume_loader_guid,L"device",
        L"partition="+request.target_windows_native_volume});
    plan.command_tails.push_back({L"/set",*plan.resume_loader_guid,L"filedevice",
        L"partition="+request.target_windows_native_volume});
  }
  plan.command_tails.push_back({L"/set",L"{bootmgr}",L"device",
      L"partition="+request.target_esp_native_volume});
  plan.command_tails.push_back({L"/displayorder",plan.windows_loader_guid});
  plan.command_tails.push_back({L"/default",plan.windows_loader_guid});
  return R::success(std::move(plan));
}

clonecore::Result<UefiWindowsRebindPlan> build_uefi_windows_rebind_plan(
    std::span<const std::byte> snapshot,const UefiWindowsRebindRequest& request) {
  return build_uefi_rebind_plan_impl(snapshot,request,request.target_windows,false);
}

static clonecore::Result<UefiClonedSourceBootGraph> inspect_recovery_workspace_graph(
    std::span<const std::byte> snapshot,const BcdGptPartitionReference& recovery,
    const BcdGptPartitionReference& windows) {
  using R=clonecore::Result<UefiClonedSourceBootGraph>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"UEFI Recovery workspace",L"回復区画の起動ファイルを照合できません。 / Invalid Recovery workspace boot graph.");
  const auto profile=inspect_uefi_rebind_profile_impl(snapshot,recovery,windows,true);
  if(!profile)return R::failure(profile.error());
  HiveParser parser(snapshot);
  const auto checked=parser.validate();if(!checked)return R::failure(checked.error());
  const auto objects=parser.read_bcd_objects();if(!objects)return R::failure(objects.error());
  constexpr std::wstring_view memdiag=L"{b2721d73-1db4-4c62-bf78-c548a880142d}";
  bool found=false;
  for(const auto& object:objects.value()){
    if(object.guid.size()==memdiag.size()&&
        _wcsnicmp(object.guid.c_str(),memdiag.data(),memdiag.size())==0){
      if(found||object.type!=0x10200005U)return R::failure(invalid);
      found=true;
    }
  }
  if(!found)return R::failure(invalid);
  const auto device_raw=parser.read_bcd_element(memdiag,L"11000001");
  const auto path_raw=parser.read_bcd_element(memdiag,L"12000002");
  if(!device_raw||!path_raw)return R::failure(invalid);
  const auto device=parse_bcd_device_reference(device_raw.value().registry_type,
      device_raw.value().bytes);
  if(!device||device.value().kind!=BcdDeviceReferenceKind::partition||
      device.value().additional_options!=BcdDeviceGuid{}||
      !device.value().relative_file_path.empty()||
      !validate_bcd_partition_reference(device.value(),recovery))
    return R::failure(invalid);
  constexpr std::wstring_view path=L"\\EFI\\Microsoft\\Boot\\memtest.efi";
  const auto& raw=path_raw.value();
  if(raw.registry_type!=REG_SZ||
      (raw.bytes.size()!=(path.size()+1U)*2U&&
       raw.bytes.size()!=(path.size()+2U)*2U))
    return R::failure(invalid);
  for(std::size_t i=0;i<raw.bytes.size()/2U;++i){
    const auto ch=read_u16(raw.bytes,i*2U);
    if(!ch||ch.value()!=(i<path.size()?static_cast<std::uint16_t>(path[i]):0U))
      return R::failure(invalid);
  }
  return profile;
}

clonecore::Result<UefiTargetRecoveryScratchPlan>
build_uefi_target_recovery_scratch_plan(std::span<const std::byte> snapshot,
    const UefiTargetRecoveryScratchRequest& request) {
  using R=clonecore::Result<UefiTargetRecoveryScratchPlan>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,
      ERROR_INVALID_DATA,L"UEFI target Recovery scratch BCD",
      L"対象Recoveryの作業BCDを三つのGPT区画へ一意に結べません。 / Target Recovery scratch BCD could not be bound to the three reviewed GPT roles.");
  const auto valid_partition=[](const BcdGptPartitionReference& part){
    return validate_bcd_partition_reference(BcdDeviceReference{.partition=part},part)
        .has_value();};
  const auto native_volume=[](std::wstring_view name){
    constexpr std::wstring_view prefix=L"\\Device\\HarddiskVolume";
    if(!name.starts_with(prefix)||name.size()<=prefix.size()||
        name.size()>prefix.size()+10U||name[prefix.size()]==L'0')return false;
    std::uint64_t number{};
    for(auto ch:name.substr(prefix.size())){
      if(ch<L'0'||ch>L'9')return false;
      number=number*10U+static_cast<unsigned>(ch-L'0');
    }
    return number<=MAXDWORD;
  };
  const auto& recovery=request.target_recovery;
  const auto& windows=request.target_windows;
  const auto& esp=request.target_esp;
  if(!valid_partition(recovery)||!valid_partition(windows)||!valid_partition(esp)||
      recovery.disk_guid!=windows.disk_guid||windows.disk_guid!=esp.disk_guid||
      recovery.partition_guid==windows.partition_guid||
      recovery.partition_guid==esp.partition_guid||
      windows.partition_guid==esp.partition_guid||
      !native_volume(request.target_recovery_native_volume)||
      !native_volume(request.target_windows_native_volume)||
      !native_volume(request.target_esp_native_volume)||
      request.target_recovery_native_volume==request.target_windows_native_volume||
      request.target_recovery_native_volume==request.target_esp_native_volume||
      request.target_windows_native_volume==request.target_esp_native_volume)
    return R::failure(invalid);
  const auto profile=inspect_recovery_workspace_graph(snapshot,recovery,windows);
  if(!profile)return R::failure(profile.error());
  UefiTargetRecoveryScratchPlan plan;
  plan.windows_loader_guid=profile.value().windows_loader_guid;
  plan.resume_loader_guid=profile.value().resume_loader_guid;
  if(profile.value().normalize_bootmgr_path)
    plan.command_tails.push_back({L"/set",L"{bootmgr}",L"path",
        L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"});
  plan.command_tails.push_back({L"/set",L"{bootmgr}",L"device",
      L"partition="+request.target_esp_native_volume});
  plan.command_tails.push_back({L"/set",L"{memdiag}",L"device",
      L"partition="+request.target_esp_native_volume});
  plan.command_tails.push_back({L"/displayorder",plan.windows_loader_guid});
  plan.command_tails.push_back({L"/default",plan.windows_loader_guid});
  return R::success(std::move(plan));
}

namespace {
bool matches_boot_strings(const BcdHiveElement& element,DWORD type,
    std::initializer_list<std::wstring_view> expected) {
  if(element.registry_type!=type)return false;
  std::size_t at=0;
  for(const auto value:expected){
    for(const auto c:value){
      const auto ch=read_u16(element.bytes,at);
      if(!ch || towupper(static_cast<wchar_t>(ch.value()))!=towupper(c))return false;
      at+=2U;
    }
    const auto end=read_u16(element.bytes,at);
    if(!end || end.value()!=0U)return false;
    at+=2U;
  }
  if(type==REG_MULTI_SZ){
    const auto end=read_u16(element.bytes,at);
    if(!end || end.value()!=0U)return false;
    at+=2U;
  }
  return at==element.bytes.size();
}

constexpr std::wstring_view manager_id=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
constexpr std::wstring_view tester_id=L"{b2721d73-1db4-4c62-bf78-c548a880142d}";
constexpr std::wstring_view global_id=L"{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}";
constexpr std::wstring_view loader_settings_id=L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";
constexpr std::wstring_view resume_settings=L"{1afa9c49-16ab-4a5c-901b-212802da9460}";
constexpr std::wstring_view bad_memory=L"{5189b25c-5558-4bf2-bca4-289b11bd29e2}";
constexpr std::wstring_view debugger=L"{4636856e-540f-4170-a130-a84776f4c654}";
constexpr std::wstring_view ems=L"{0ce4991b-e6b3-4b16-b23c-5e0d9250e5d9}";
constexpr std::wstring_view hypervisor=L"{7ff607e0-4395-11db-b0de-0800200c9a66}";

struct PrivateBootObject {
  std::wstring_view guid;
  std::uint32_t type;
  // Eight-digit element names observed for this fresh Windows UEFI profile.
  std::wstring_view elements;
};

bool known_element_encoding(std::wstring_view id,const BcdHiveElement& element) {
  const auto type=element.registry_type;
  const auto& bytes=element.bytes;
  switch(id[1]){
    case L'1': return type==REG_BINARY; // Parsed as a partition by the graph checks.
    case L'2':
    case L'3': {
      if(type!=REG_SZ || bytes.size()<4U || bytes.size()%2U!=0U)return false;
      const auto count=bytes.size()/2U;
      for(std::size_t i=0;i<count;++i){
        const auto code=read_u16(bytes,i*2U);
        if(!code)return false;
        if(code.value()==0U){
          if(i+1U==count)return true;
          // BCDBoot can add a second terminator to an EFI application path.
          return id==L"12000002" && i+2U==count &&
              bytes[bytes.size()-2U]==std::byte{} && bytes.back()==std::byte{};
        }
      }
      return false;
    }
    case L'4': return type==REG_MULTI_SZ; // The expected GUID list is checked separately.
    case L'5': return type==REG_BINARY && bytes.size()==8U;
    case L'6': return type==REG_BINARY && bytes.size()==1U &&
        (bytes.front()==std::byte{} || bytes.front()==std::byte{1});
    case L'7': return type==REG_BINARY && !bytes.empty() && bytes.size()%8U==0U;
    default: return false;
  }
}

bool known_inheritance(const BcdHiveElement& value,std::wstring_view object,
    const UefiClonedSourceBootGraph& graph,const std::vector<BcdHiveObject>& objects) {
  const auto links=[&](std::initializer_list<std::wstring_view> expected){
    return matches_boot_strings(value,REG_MULTI_SZ,expected) &&
        std::all_of(expected.begin(),expected.end(),[&](auto id){
          return std::any_of(objects.begin(),objects.end(),[&](const auto& item){return item.guid==id;});
        });
  };
  if(object==graph.windows_loader_guid)return links({loader_settings_id});
  if(object==*graph.resume_loader_guid)return links({resume_settings});
  if(object==global_id)return links({debugger,ems,bad_memory});
  if(object==loader_settings_id)return links({global_id,hypervisor});
  return links({global_id});
}
}  // namespace

clonecore::Status validate_uefi_private_boot_path_normalization(
    std::span<const std::byte> generated,std::span<const std::byte> normalized,
    const BcdGptPartitionReference& windows,const BcdGptPartitionReference& workspace) {
  using clonecore::Status;
  const auto reject=[] {return Status::failure(hive_error(clonecore::ErrorCode::verification_failed,
      ERROR_INVALID_DATA,L"UEFI private Windows path verification",
      L"起動設定のパスまたは参照先が一致しません。 / Unexpected boot path or object reference."));};
  if(generated.size()>16U*1024U*1024U)return reject();
  const auto graph=inspect_recovery_workspace_graph(normalized,workspace,windows);
  if(!graph)return Status::failure(graph.error());
  if(!graph.value().resume_loader_guid)return reject();
  const auto& loader=graph.value().windows_loader_guid;
  const auto& resume=*graph.value().resume_loader_guid;
  const std::array<PrivateBootObject,11> shapes{{
      {manager_id,0x10100002,L"11000001 12000002 12000004 12000005 14000006 23000003 23000006 24000001 24000010 25000004"},
      {tester_id,0x10200005,L"11000001 12000002 12000004 12000005 14000006 1600000b"},
      {loader,0x10200003,L"11000001 12000002 12000004 12000005 14000006 16000060 17000077 21000001 22000002 23000003 25000020 250000c2"},
      {resume,0x10200004,L"11000001 12000002 12000004 12000005 14000006 16000060 17000077 21000001 22000002 25000008"},
      {global_id,0x20100000,L"14000006"}, {loader_settings_id,0x20200003,L"14000006"},
      {resume_settings,0x20200004,L"14000006"}, {bad_memory,0x20100000,L""},
      {debugger,0x20100000,L"15000011"}, {ems,0x20100000,L"16000020"},
      {hypervisor,0x20200003,L"250000f3 250000f4 250000f5"}
  }};
  HiveParser original(generated),edited(normalized);
  auto status=original.validate();if(!status)return status;
  status=edited.validate();if(!status)return status;
  const auto before=original.read_bcd_objects(),after=edited.read_bcd_objects();
  if(!before||!after||before.value().size()!=after.value().size()||
      before.value().size()>shapes.size())return reject();
  // Dynamic application IDs cannot borrow a well-known settings or tool GUID.
  for(const auto id:{std::wstring_view(loader),std::wstring_view(resume)}){
    if(std::count_if(shapes.begin(),shapes.end(),[&](const auto& entry){return entry.guid==id;})!=1)
      return reject();
  }
  for(const auto& object:after.value()){
    const auto shape=std::find_if(shapes.begin(),shapes.end(),[&](const auto& item){
      return item.guid==object.guid;});
    if(shape==shapes.end()||shape->type!=object.type||
        std::none_of(before.value().begin(),before.value().end(),[&](const auto& prior){
          return prior.guid==object.guid&&prior.type==object.type;}))return reject();
    const auto old=original.read_object_elements(object.guid),now=edited.read_object_elements(object.guid);
    if(!old||!now||old.value().size()!=now.value().size())return reject();
    if(object.guid==manager_id && (!now.value().contains(L"23000006")||
        !now.value().contains(L"24000010")))return reject();
    for(const auto& [id,value]:now.value()){
      const auto prior=old.value().find(id);
      if(prior==old.value().end() || shape->elements.find(id)==std::wstring_view::npos ||
          !known_element_encoding(id,value))return reject();
      // The normalized paths and their GPT devices were checked by the workspace graph reader.
      std::wstring_view original_path;
      if(object.guid==loader && id==L"12000002")original_path=L"\\.ytec-image\\Windows\\System32\\winload.efi";
      if(object.guid==loader && id==L"22000002")original_path=L"\\.ytec-image\\Windows";
      if(object.guid==resume && id==L"12000002")original_path=L"\\.ytec-image\\Windows\\System32\\winresume.efi";
      if(!original_path.empty()){
        if(!matches_boot_strings(prior->second,REG_SZ,{original_path}))return reject();
        continue;
      }
      if(prior->second.registry_type!=value.registry_type||prior->second.bytes!=value.bytes)return reject();
      if(object.guid==manager_id && id==L"23000006" && !matches_boot_strings(value,REG_SZ,{resume}))return reject();
      if(object.guid==manager_id && id==L"24000010" && !matches_boot_strings(value,REG_MULTI_SZ,{tester_id}))return reject();
      if(id==L"14000006" && !known_inheritance(value,object.guid,graph.value(),after.value()))return reject();
    }
  }
  return clonecore::success_status();
}

clonecore::Result<UefiPrivateTemplatePlan> build_uefi_private_template_plan(
    std::span<const std::byte> snapshot,
    const UefiPrivateTemplateRequest& request) {
  using R=clonecore::Result<UefiPrivateTemplatePlan>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,
      ERROR_INVALID_DATA,L"UEFI private BCD-Template plan",
      L"未結合のテンプレートと対象GPT役割を一意に確認できません。 / Unbound template and reviewed target roles did not agree.");
  const auto native_volume=[](std::wstring_view name){
    constexpr std::wstring_view prefix=L"\\Device\\HarddiskVolume";
    if(!name.starts_with(prefix)||name.size()<=prefix.size()||
        name.size()>prefix.size()+10U||name[prefix.size()]==L'0')return false;
    std::uint64_t number{};
    for(auto ch:name.substr(prefix.size())){
      if(ch<L'0'||ch>L'9')return false;
      number=number*10U+static_cast<unsigned>(ch-L'0');
    }
    return number<=MAXDWORD;
  };
  if(snapshot.size()<kBaseBlockBytes||snapshot.size()>16U*1024U*1024U||
      !is_explicit_bcd_guid(request.new_windows_loader_guid)||
      !validate_bcd_partition_reference(BcdDeviceReference{
          .partition=request.target_windows},request.target_windows)||
      !validate_bcd_partition_reference(BcdDeviceReference{
          .partition=request.target_esp},request.target_esp)||
      request.target_windows.disk_guid!=request.target_esp.disk_guid||
      request.target_windows.partition_guid==request.target_esp.partition_guid||
      !native_volume(request.target_windows_native_volume)||
      !native_volume(request.target_esp_native_volume)||
      request.target_windows_native_volume==request.target_esp_native_volume)
    return R::failure(invalid);
  HiveParser parser(snapshot);
  auto checked=parser.validate();if(!checked)return R::failure(checked.error());
  auto objects=parser.read_bcd_objects();if(!objects)return R::failure(objects.error());
  const auto equal=[](std::wstring_view a,std::wstring_view b){
    return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  constexpr std::wstring_view bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  constexpr std::wstring_view settings=L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";
  bool bootmgr_found=false,settings_found=false;
  std::vector<std::wstring> old_loaders,old_resume;
  for(const auto& object:objects.value()){
    if(equal(object.guid,request.new_windows_loader_guid))return R::failure(invalid);
    if(equal(object.guid,bootmgr)){
      if(bootmgr_found||object.type!=0x10100002U)return R::failure(invalid);
      bootmgr_found=true;
    }else if(equal(object.guid,settings)){
      if(settings_found||object.type!=0x20200003U)return R::failure(invalid);
      settings_found=true;
    }
    if(object.type!=0x10200003U&&object.type!=0x10200004U)continue;
    const auto device=parser.read_optional_bcd_element(object.guid,L"11000001");
    const auto osdevice=parser.read_optional_bcd_element(object.guid,L"21000001");
    if(!device||!osdevice||device.value()||osdevice.value())
      return R::failure(invalid);
    auto& destination=object.type==0x10200003U?old_loaders:old_resume;
    destination.push_back(object.guid);
    if(old_loaders.size()+old_resume.size()>16U)return R::failure(invalid);
  }
  if(!bootmgr_found||!settings_found||old_loaders.empty())
    return R::failure(invalid);
  const auto path=parser.read_bcd_element(bootmgr,L"12000002");
  if(!path||path.value().registry_type!=REG_SZ||
      path.value().bytes.size()<4U||path.value().bytes.size()>256U||
      path.value().bytes.size()%2U!=0U)return R::failure(invalid);
  const std::wstring_view expected=L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
  const auto count=path.value().bytes.size()/2U;
  if(count!=expected.size()+1U&&count!=expected.size()+2U)
    return R::failure(invalid);
  for(std::size_t i=0;i<expected.size();++i){
    const auto character=read_u16(path.value().bytes,i*2U);
    if(!character||towupper(static_cast<wchar_t>(character.value()))!=
        towupper(expected[i]))return R::failure(invalid);
  }
  for(std::size_t i=expected.size();i<count;++i){
    const auto terminator=read_u16(path.value().bytes,i*2U);
    if(!terminator||terminator.value()!=0U)return R::failure(invalid);
  }
  std::sort(old_loaders.begin(),old_loaders.end());
  std::sort(old_resume.begin(),old_resume.end());
  UefiPrivateTemplatePlan plan;
  plan.windows_loader_guid=request.new_windows_loader_guid;
  const auto& id=plan.windows_loader_guid;
  const auto& windows=request.target_windows_native_volume;
  const auto& esp=request.target_esp_native_volume;
  plan.command_tails={
      {L"/create",id,L"/d",L"Microsoft Windows",L"/application",L"osloader"},
      {L"/set",id,L"device",L"partition="+windows},
      {L"/set",id,L"osdevice",L"partition="+windows},
      {L"/set",id,L"path",L"\\Windows\\System32\\winload.efi"},
      {L"/set",id,L"systemroot",L"\\Windows"},
      {L"/set",id,L"inherit",L"{bootloadersettings}"},
      {L"/set",L"{bootmgr}",L"path",L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"},
      {L"/set",L"{bootmgr}",L"device",L"partition="+esp},
      {L"/displayorder",id},
      {L"/default",id}};
  for(const auto& old:old_loaders)
    plan.command_tails.push_back({L"/delete",old,L"/f"});
  plan.template_object_ids_expected_absent=old_loaders;
  plan.template_object_ids_expected_absent.insert(
      plan.template_object_ids_expected_absent.end(),old_resume.begin(),old_resume.end());
  return R::success(std::move(plan));
}

clonecore::Status validate_uefi_private_template_bound_stage(
    std::span<const std::byte> template_snapshot,
    std::span<const std::byte> bound_snapshot,
    const UefiPrivateTemplateRequest& request,
    const UefiPrivateTemplatePlan& plan,
    const EspBcdXmlTargetBinding& target) {
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,
      ERROR_INVALID_DATA,L"UEFI private BCD-Template handoff",
      L"私有BCDのローダーと対象GPTを照合できません。 / Private BCD loader and reviewed target GPT did not agree.");
  const auto reject=[&]{return clonecore::Status::failure(invalid);};
  const auto expected=build_uefi_private_template_plan(template_snapshot,request);
  if(!expected || plan.windows_loader_guid!=expected.value().windows_loader_guid ||
      plan.command_tails!=expected.value().command_tails ||
      plan.template_object_ids_expected_absent!=
          expected.value().template_object_ids_expected_absent ||
      target.disk_size_bytes==0U ||
      target.disk_guid!=request.target_windows.disk_guid ||
      target.disk_guid!=request.target_esp.disk_guid ||
      target.partitions[0].partition_guid!=request.target_esp.partition_guid ||
      target.partitions[1].partition_guid!=request.target_windows.partition_guid)
    return reject();
  for(const auto& partition:target.partitions){
    if(partition.offset_bytes==0U || partition.length_bytes==0U ||
        partition.offset_bytes%512U!=0U || partition.length_bytes%512U!=0U ||
        partition.offset_bytes>target.disk_size_bytes ||
        partition.length_bytes>target.disk_size_bytes-partition.offset_bytes)
      return reject();
  }
  for(std::size_t i=0;i<target.partitions.size();++i){
    for(std::size_t j=0;j<i;++j){
      const auto& a=target.partitions[i];const auto& b=target.partitions[j];
      const bool same=a.partition_guid==b.partition_guid &&
          a.offset_bytes==b.offset_bytes && a.length_bytes==b.length_bytes;
      if(i==2U && j==1U && same)continue;
      if(a.partition_guid==b.partition_guid ||
          (a.offset_bytes<b.offset_bytes+b.length_bytes &&
           b.offset_bytes<a.offset_bytes+a.length_bytes))return reject();
    }
  }
  const auto profile=inspect_uefi_rebind_profile_impl(bound_snapshot,
      request.target_esp,request.target_windows,true);
  if(!profile || profile.value().windows_loader_guid!=plan.windows_loader_guid ||
      profile.value().resume_loader_guid)return reject();
  HiveParser parser(bound_snapshot);
  auto checked=parser.validate();if(!checked)return checked;
  auto objects=parser.read_bcd_objects();
  if(!objects)return clonecore::Status::failure(objects.error());
  std::size_t os_loaders{};
  for(const auto& object:objects.value()){
    if(object.type==0x10200003U)++os_loaders;
    if(object.type==0x10200004U)return reject();
    for(const auto& old:plan.template_object_ids_expected_absent){
      if(object.guid.size()==old.size() &&
          _wcsnicmp(object.guid.c_str(),old.c_str(),old.size())==0)
        return reject();
    }
  }
  if(os_loaders!=1U)return reject();
  return clonecore::success_status();
}

clonecore::Result<UefiClonedSourceBootGraph> inspect_uefi_cloned_source_boot_graph(
    std::span<const std::byte> snapshot,const WinReBcdSourceRequest& source_winre,
    const BcdGptPartitionReference& source_esp) {
  using R=clonecore::Result<UefiClonedSourceBootGraph>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"コピー元UEFI BCD再結合 / Cloned source UEFI BCD rebind",
      L"同一BCDのWinRE登録とGPT区画を照合できません。 / Source WinRE graph and GPT roles do not agree.");
  const auto* windows=std::get_if<BcdGptPartitionReference>(&source_winre.windows_partition);
  const auto* recovery=std::get_if<BcdGptPartitionReference>(&source_winre.recovery_partition);
  if(source_winre.firmware!=BcdBootFirmware::uefi||!windows||!recovery||
      windows->disk_guid!=recovery->disk_guid||
      windows->disk_guid!=source_esp.disk_guid||
      source_esp.partition_guid==recovery->partition_guid||
      source_esp.partition_guid==windows->partition_guid)
    return R::failure(invalid);
  auto source_graph=inspect_enabled_source_winre_bcd(snapshot,source_winre);
  if(!source_graph)return R::failure(source_graph.error());
  auto profile=inspect_uefi_rebind_profile_impl(snapshot,source_esp,*windows,true);
  if(!profile)return profile;
  if(profile.value().windows_loader_guid!=source_graph.value().windows_loader_guid)
    return R::failure(invalid);
  return profile;
}

clonecore::Result<UefiWindowsRebindPlan> build_uefi_cloned_source_rebind_plan(
    std::span<const std::byte> snapshot,const UefiClonedSourceRebindRequest& request) {
  using R=clonecore::Result<UefiWindowsRebindPlan>;
  auto source=inspect_uefi_cloned_source_boot_graph(snapshot,request.source_winre,
      request.source_esp);
  if(!source)return R::failure(source.error());
  const auto* windows=std::get_if<BcdGptPartitionReference>(&request.source_winre.windows_partition);
  const UefiWindowsRebindRequest roles{request.source_esp,request.target_windows,
      request.target_esp,request.target_windows_native_volume,
      request.target_esp_native_volume};
  auto plan=build_uefi_rebind_plan_impl(snapshot,roles,*windows,true);
  if(!plan)return plan;
  if(plan.value().windows_loader_guid!=source.value().windows_loader_guid)
    return R::failure(hive_error(clonecore::ErrorCode::verification_failed,
        ERROR_INVALID_DATA,L"Cloned source BCD graph",L"Source graph changed."));
  return plan;
}

clonecore::Result<WinReBcdStagePlan> build_winre_bcd_stage_plan(
    const std::span<const std::byte> snapshot,const WinReBcdStageRequest& request) {
  using R=clonecore::Result<WinReBcdStagePlan>;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
      L"WinRE BCD準備 / WinRE BCD preparation",
      L"対象Windowsと回復設定を一意に確認できません。 / The target Windows and recovery settings could not be uniquely verified.");
  const auto equal=[](std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  const auto native_volume=[](std::wstring_view s){
    constexpr std::wstring_view prefix=L"\\Device\\HarddiskVolume";
    if(!s.starts_with(prefix)||s.size()<=prefix.size()||s.size()>prefix.size()+10U||s[prefix.size()]==L'0')return false;
    std::uint64_t n{};for(auto c:s.substr(prefix.size())){if(c<L'0'||c>L'9')return false;n=n*10U+static_cast<unsigned>(c-L'0');}
    return n<=MAXDWORD;
  };
  const auto& wpart=request.windows_partition;const auto& rpart=request.recovery_partition;
  if(snapshot.size()<kBaseBlockBytes||snapshot.size()>16U*1024U*1024U||
      !is_explicit_bcd_guid(request.new_recovery_guid)||!is_explicit_bcd_guid(request.new_options_guid)||
      equal(request.new_recovery_guid,request.new_options_guid)||
      !native_volume(request.windows_native_volume)||!native_volume(request.recovery_native_volume)||
      !validate_bcd_partition_reference(BcdDeviceReference{.partition=wpart},wpart)||
      !validate_bcd_partition_reference(BcdDeviceReference{.partition=rpart},rpart)||wpart.index()!=rpart.index()||
      (request.firmware!=BcdBootFirmware::bios&&request.firmware!=BcdBootFirmware::uefi)||
      (!equal(request.recovery_directory,L"\\Recovery\\WindowsRE")&&!equal(request.recovery_directory,L"\\Windows\\System32\\Recovery")))return R::failure(invalid);
  if(const auto* m=std::get_if<BcdMbrPartitionReference>(&wpart)){
    if(m->signature!=std::get<BcdMbrPartitionReference>(rpart).signature)return R::failure(invalid);
  }else if(std::get<BcdGptPartitionReference>(wpart).disk_guid!=std::get<BcdGptPartitionReference>(rpart).disk_guid)return R::failure(invalid);
  if(request.firmware==BcdBootFirmware::uefi){
    const auto* system=request.system_partition?
        std::get_if<BcdGptPartitionReference>(&*request.system_partition):nullptr;
    const auto* windows=std::get_if<BcdGptPartitionReference>(&wpart);
    const auto* recovery=std::get_if<BcdGptPartitionReference>(&rpart);
    if(!system||!windows||!recovery||!native_volume(request.system_native_volume)||
        !validate_bcd_partition_reference(BcdDeviceReference{.partition=*system},*system)||
        system->disk_guid!=windows->disk_guid||
        system->partition_guid==windows->partition_guid||
        system->partition_guid==recovery->partition_guid||
        equal(request.system_native_volume,request.windows_native_volume)||
        equal(request.system_native_volume,request.recovery_native_volume))return R::failure(invalid);
  }else if(request.system_partition||!request.system_native_volume.empty())return R::failure(invalid);
  if((wpart==rpart)!=equal(request.windows_native_volume,request.recovery_native_volume))return R::failure(invalid);
  HiveParser parser(snapshot);const auto valid=parser.validate();if(!valid)return R::failure(valid.error());
  const auto objects=parser.read_bcd_objects();if(!objects)return R::failure(objects.error());
  const auto object_type=[&](std::wstring_view id)->std::optional<std::uint32_t>{
    for(const auto& o:objects.value())if(equal(o.guid,id))return o.type;return std::nullopt;
  };
  if(object_type(request.new_recovery_guid)||object_type(request.new_options_guid))return R::failure(invalid);
  const std::wstring loader_settings=L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";
  if(object_type(loader_settings)!=0x20200003U)return R::failure(invalid);
  const auto text=[&](const BcdHiveElement& value)->clonecore::Result<std::wstring>{
    using T=clonecore::Result<std::wstring>;
    if(value.registry_type!=REG_SZ||value.bytes.size()<4U||value.bytes.size()%2U!=0U||
        value.bytes[value.bytes.size()-1U]!=std::byte{}||value.bytes[value.bytes.size()-2U]!=std::byte{})return T::failure(invalid);
    std::wstring s;for(std::size_t i=0;i+2U<value.bytes.size();i+=2U){auto c=read_u16(value.bytes,i);if(!c||c.value()==0U)return T::failure(invalid);s.push_back(static_cast<wchar_t>(c.value()));}
    return T::success(std::move(s));
  };
  const auto text_is=[&](std::wstring_view object,std::wstring_view id,std::wstring_view expected){
    const auto raw=parser.read_bcd_element(object,id);if(!raw)return false;const auto decoded=text(raw.value());return decoded&&equal(decoded.value(),expected);
  };
  const auto plain_windows=[&](std::wstring_view object,std::wstring_view id)->clonecore::Result<bool>{
    using T=clonecore::Result<bool>;const auto raw=parser.read_bcd_element(object,id);if(!raw)return T::failure(raw.error());
    const auto device=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);if(!device)return T::failure(device.error());
    return T::success(device.value().kind==BcdDeviceReferenceKind::partition&&device.value().additional_options==BcdDeviceGuid{}&&
      device.value().relative_file_path.empty()&&validate_bcd_partition_reference(device.value(),wpart).has_value());
  };
  const auto loader_path=request.firmware==BcdBootFirmware::bios?L"\\Windows\\System32\\winload.exe":L"\\Windows\\System32\\winload.efi";
  std::optional<std::wstring> selected;
  for(const auto& o:objects.value())if(o.type==0x10200003U){
    const auto device=plain_windows(o.guid,L"11000001"),osdevice=plain_windows(o.guid,L"21000001");
    if(!device||!osdevice)return R::failure(invalid);
    if(!device.value()||!osdevice.value())continue;
    if(!text_is(o.guid,L"12000002",loader_path)||!text_is(o.guid,L"22000002",L"\\Windows"))return R::failure(invalid);
    const auto pe=parser.read_optional_bcd_element(o.guid,L"26000022");
    if(!pe)return R::failure(pe.error());
    if(pe.value()&&(pe.value()->registry_type!=REG_BINARY||pe.value()->bytes!=std::vector<std::byte>{std::byte{}}))return R::failure(invalid);
    if(selected)return R::failure(invalid);selected=o.guid;
  }
  if(!selected)return R::failure(invalid);
  if(request.firmware==BcdBootFirmware::uefi){
    constexpr std::wstring_view bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
    const auto raw=parser.read_bcd_element(bootmgr,L"11000001");
    if(!raw||object_type(bootmgr)!=0x10100002U||
        !text_is(bootmgr,L"12000002",L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi")||
        !text_is(bootmgr,L"23000003",*selected))return R::failure(invalid);
    const auto device=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
    if(!device||device.value().kind!=BcdDeviceReferenceKind::partition||
        device.value().additional_options!=BcdDeviceGuid{}||
        !device.value().relative_file_path.empty()||
        !validate_bcd_partition_reference(device.value(),*request.system_partition))
      return R::failure(invalid);
    const auto display=parser.read_bcd_element(bootmgr,L"24000001");
    if(!display||display.value().registry_type!=REG_MULTI_SZ||
        display.value().bytes.size()!=selected->size()*2U+4U)return R::failure(invalid);
    for(std::size_t i=0;i<selected->size();++i){
      const auto ch=read_u16(display.value().bytes,i*2U);
      if(!ch||towupper(static_cast<wchar_t>(ch.value()))!=towupper((*selected)[i]))
        return R::failure(invalid);
    }
    if(!std::all_of(display.value().bytes.end()-4U,display.value().bytes.end(),
        [](std::byte value){return value==std::byte{};}))return R::failure(invalid);
  }
  WinReBcdStagePlan plan;
  plan.binding={*selected,request.new_recovery_guid,request.new_options_guid,wpart,rpart,request.firmware,request.recovery_directory};
  plan.system_partition=request.system_partition;
  bool supply_resume_filedevice=false;
  const auto resume=parser.read_optional_bcd_element(*selected,L"23000003");if(!resume)return R::failure(resume.error());
  if(resume.value()){
    const auto id=text(*resume.value());if(!id||!is_explicit_bcd_guid(id.value())||object_type(id.value())!=0x10200004U)return R::failure(invalid);
    const auto device=plain_windows(id.value(),L"11000001");
    const auto filedevice=parser.read_optional_bcd_element(id.value(),L"21000001");
    if(!filedevice)return R::failure(filedevice.error());
    if(filedevice.value()){
      const auto bound=plain_windows(id.value(),L"21000001");
      if(!bound||!bound.value())return R::failure(invalid);
    }else{
      // Fresh BCDBoot stores can omit this field. Normalize only this absence
      // on the private stage, from the independently reviewed Windows volume.
      // The prepared-stage verifier still requires both explicit references.
      supply_resume_filedevice=true;
    }
    const auto resume_path=request.firmware==BcdBootFirmware::bios?L"\\Windows\\System32\\winresume.exe":L"\\Windows\\System32\\winresume.efi";
    if(!device||!device.value()||!text_is(id.value(),L"12000002",resume_path)||!text_is(id.value(),L"22000002",L"\\hiberfil.sys"))return R::failure(invalid);
    plan.resume_loader_guid=id.value();
  }
  const auto& main=*selected;const auto& rec=request.new_recovery_guid;const auto& opt=request.new_options_guid;
  const auto ramdisk=L"ramdisk=["+request.recovery_native_volume+L"]"+request.recovery_directory+L"\\Winre.wim,"+opt;
  plan.command_tails={
    {L"/create",opt,L"/d",L"Y-TEC WinRE ramdisk",L"/device"},
    {L"/set",opt,L"ramdisksdidevice",L"partition="+request.recovery_native_volume},
    {L"/set",opt,L"ramdisksdipath",request.recovery_directory+L"\\boot.sdi"},
    {L"/create",rec,L"/d",L"Windows Recovery Environment",L"/application",L"osloader"},
    {L"/set",rec,L"device",ramdisk},{L"/set",rec,L"osdevice",ramdisk},
    {L"/set",rec,L"path",loader_path},{L"/set",rec,L"systemroot",L"\\Windows"},
    {L"/set",rec,L"inherit",loader_settings},{L"/set",rec,L"winpe",L"yes"},
    {L"/set",rec,L"nx",L"OptIn"},{L"/set",rec,L"displaymessage",L"Recovery"},
    {L"/set",rec,L"custom:46000010",L"yes"},{L"/set",main,L"winpe",L"no"},
    {L"/set",main,L"recoverysequence",rec},{L"/set",main,L"recoveryenabled",L"yes"}};
  if(plan.resume_loader_guid){
    if(supply_resume_filedevice)plan.command_tails.push_back({L"/set",*plan.resume_loader_guid,L"filedevice",L"partition="+request.windows_native_volume});
    plan.command_tails.push_back({L"/set",*plan.resume_loader_guid,L"recoverysequence",rec});plan.command_tails.push_back({L"/set",*plan.resume_loader_guid,L"recoveryenabled",L"yes"});}
  if(request.firmware==BcdBootFirmware::uefi){
    plan.command_tails.push_back({L"/set",L"{bootmgr}",L"device",L"partition="+request.system_native_volume});
    plan.command_tails.push_back({L"/displayorder",main});
    plan.command_tails.push_back({L"/default",main});
  }
  return R::success(std::move(plan));
}

clonecore::Status validate_prepared_winre_bcd_stage(
    const std::span<const std::byte> snapshot,const WinReBcdStagePlan& expected) {
  auto basic=validate_winre_bcd_bindings(snapshot,expected.binding);if(!basic)return basic;
  const auto invalid=hive_error(clonecore::ErrorCode::verification_failed,ERROR_INVALID_DATA,
    L"WinRE BCD準備結果の照合 / Prepared WinRE BCD readback",
    L"生成したBCD設定が確認した内容と一致しません。 / The generated BCD settings do not match the reviewed profile.");
  const auto equal=[](std::wstring_view a,std::wstring_view b){return a.size()==b.size()&&_wcsnicmp(a.data(),b.data(),a.size())==0;};
  HiveParser parser(snapshot);auto valid=parser.validate();if(!valid)return valid;
  const auto objects=parser.read_bcd_objects();if(!objects)return clonecore::Status::failure(objects.error());
  const auto type_is=[&](std::wstring_view id,std::uint32_t type){return std::any_of(objects.value().begin(),objects.value().end(),[&](const auto& o){return equal(o.guid,id)&&o.type==type;});};
  const auto text_is=[&](std::wstring_view object,std::wstring_view id,DWORD type,std::wstring_view value,std::size_t zeros=1U){
    const auto raw=parser.read_bcd_element(object,id);
    if(!raw||raw.value().registry_type!=type||raw.value().bytes.size()!=(value.size()+zeros)*2U)return false;
    for(std::size_t i=0;i<value.size();++i){const auto c=read_u16(raw.value().bytes,i*2U);
      if(!c||towupper(static_cast<wchar_t>(c.value()))!=towupper(value[i]))return false;}
    return std::all_of(raw.value().bytes.begin()+value.size()*2U,raw.value().bytes.end(),[](auto b){return b==std::byte{};});
  };
  const auto binary_is=[&](std::wstring_view object,std::wstring_view id,unsigned first,std::size_t length){
    const auto raw=parser.read_bcd_element(object,id);return raw&&raw.value().registry_type==REG_BINARY&&raw.value().bytes.size()==length&&
      raw.value().bytes.front()==static_cast<std::byte>(first)&&std::all_of(raw.value().bytes.begin()+1,raw.value().bytes.end(),[](auto b){return b==std::byte{};});
  };
  const auto& b=expected.binding;const std::wstring_view settings=L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";
  if(b.firmware==BcdBootFirmware::uefi){
    constexpr std::wstring_view bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
    const auto* system=expected.system_partition?
        std::get_if<BcdGptPartitionReference>(&*expected.system_partition):nullptr;
    const auto* windows=std::get_if<BcdGptPartitionReference>(&b.windows_partition);
    const auto* recovery=std::get_if<BcdGptPartitionReference>(&b.recovery_partition);
    if(!system||!windows||!recovery||
        !validate_bcd_partition_reference(BcdDeviceReference{.partition=*system},*system)||
        system->disk_guid!=windows->disk_guid||
        recovery->disk_guid!=windows->disk_guid||
        system->partition_guid==windows->partition_guid||
        system->partition_guid==recovery->partition_guid)
      return clonecore::Status::failure(invalid);
    const auto raw=parser.read_bcd_element(bootmgr,L"11000001");
    if(!raw)return clonecore::Status::failure(invalid);
    const auto device=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
    if(!device||device.value().kind!=BcdDeviceReferenceKind::partition||
        device.value().additional_options!=BcdDeviceGuid{}||
        !device.value().relative_file_path.empty()||
        !validate_bcd_partition_reference(device.value(),*expected.system_partition)||
        !type_is(bootmgr,0x10100002U)||
        !text_is(bootmgr,L"12000002",REG_SZ,L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi")||
        !text_is(bootmgr,L"24000001",REG_MULTI_SZ,b.windows_loader_guid,2U)||
        !text_is(bootmgr,L"23000003",REG_SZ,b.windows_loader_guid))
      return clonecore::Status::failure(invalid);
  }
  if(!type_is(settings,0x20200003U)||!text_is(b.recovery_loader_guid,L"14000006",REG_MULTI_SZ,settings,2U)||
      !binary_is(b.windows_loader_guid,L"26000022",0U,1U)||!binary_is(b.recovery_loader_guid,L"25000020",0U,8U)||
      !binary_is(b.recovery_loader_guid,L"15000065",3U,8U)||!binary_is(b.recovery_loader_guid,L"46000010",1U,1U))
    return clonecore::Status::failure(invalid);
  const auto associated=parser.read_optional_bcd_element(b.windows_loader_guid,L"23000003");
  if(!associated)return clonecore::Status::failure(associated.error());
  if(!expected.resume_loader_guid){if(associated.value())return clonecore::Status::failure(invalid);return clonecore::success_status();}
  const auto& resume=*expected.resume_loader_guid;
  if(!is_explicit_bcd_guid(resume)||!type_is(resume,0x10200004U)||!text_is(b.windows_loader_guid,L"23000003",REG_SZ,resume))return clonecore::Status::failure(invalid);
  const auto plain_windows=[&](std::wstring_view id){const auto raw=parser.read_bcd_element(resume,id);if(!raw)return false;
    const auto device=parse_bcd_device_reference(raw.value().registry_type,raw.value().bytes);
    return device&&device.value().kind==BcdDeviceReferenceKind::partition&&device.value().additional_options==BcdDeviceGuid{}&&
      device.value().relative_file_path.empty()&&validate_bcd_partition_reference(device.value(),b.windows_partition).has_value();};
  const auto path=b.firmware==BcdBootFirmware::bios?L"\\Windows\\System32\\winresume.exe":L"\\Windows\\System32\\winresume.efi";
  if(!plain_windows(L"11000001")||!plain_windows(L"21000001")||!text_is(resume,L"12000002",REG_SZ,path)||
      !text_is(resume,L"22000002",REG_SZ,L"\\hiberfil.sys")||!text_is(resume,L"14000008",REG_MULTI_SZ,b.recovery_loader_guid,2U)||
      !binary_is(resume,L"16000009",1U,1U))return clonecore::Status::failure(invalid);
  return clonecore::success_status();
}

clonecore::Status validate_winre_bcd_bindings_from_hive(
    const std::wstring& hive_path,const WinReBcdBinding& expected) {
  return validate_winre_bcd_bindings_impl(&hive_path,{},expected);
}

clonecore::Result<WindowsCurrentVersionValues>
read_windows_current_version_from_hive(const std::wstring& hive_path) {
  if (hive_path.empty()) {
    return clonecore::Result<WindowsCurrentVersionValues>::failure(hive_error(
        clonecore::ErrorCode::invalid_argument,
        ERROR_INVALID_PARAMETER,
        L"オフラインWindows SOFTWARE hive解析",
        L"SOFTWARE hiveの絶対パスが必要です"));
  }
  const auto bytes = read_hive_file(hive_path);
  if (!bytes) {
    return clonecore::Result<WindowsCurrentVersionValues>::failure(
        bytes.error());
  }
  HiveParser parser(bytes.value());
  const auto status = parser.validate();
  if (!status) {
    return clonecore::Result<WindowsCurrentVersionValues>::failure(
        status.error());
  }
  return parser.read_current_version();
}

clonecore::Result<std::vector<BcdHiveObject>> read_bcd_objects_from_hive(
    const std::wstring& hive_path) {
  using ObjectsResult = clonecore::Result<std::vector<BcdHiveObject>>;
  if (!is_local_bcd_path(hive_path)) {
    return ObjectsResult::failure(hive_error(
        clonecore::ErrorCode::invalid_argument, ERROR_INVALID_PARAMETER,
        L"オフラインBCD object読取り / Offline BCD object observation",
        L"ローカル絶対パスが必要です / A local absolute path is required"));
  }
  const auto bytes = read_hive_file(hive_path, 16ULL * 1024ULL * 1024ULL);
  if (!bytes) {
    return ObjectsResult::failure(bytes.error());
  }
  HiveParser parser(bytes.value());
  const auto status = parser.validate();
  if (!status) {
    return ObjectsResult::failure(status.error());
  }
  return parser.read_bcd_objects();
}

clonecore::Result<BcdHiveElement> read_bcd_element_from_hive(
    const std::wstring& hive_path,
    const std::wstring_view object_guid,
    const std::wstring_view element_id) {
  if (!is_local_bcd_path(hive_path) || !is_explicit_bcd_guid(object_guid) ||
      element_id.size() != 8U ||
      !std::all_of(element_id.begin(), element_id.end(), is_hex_digit)) {
    return clonecore::Result<BcdHiveElement>::failure(hive_error(
        clonecore::ErrorCode::invalid_argument, ERROR_INVALID_PARAMETER,
        L"オフラインBCD element読取り",
        L"ローカル絶対パス、明示的な非zero GUID、8桁のelement識別子が必要です"));
  }
  // BCD is much smaller than SOFTWARE; retain a separate preallocation bound.
  const auto bytes = read_hive_file(hive_path, 16ULL * 1024ULL * 1024ULL);
  if (!bytes) {
    return clonecore::Result<BcdHiveElement>::failure(bytes.error());
  }
  HiveParser parser(bytes.value());
  const auto status = parser.validate();
  if (!status) {
    return clonecore::Result<BcdHiveElement>::failure(status.error());
  }
  return parser.read_bcd_element(object_guid, element_id);
}

}  // namespace ytec::bootrepair
