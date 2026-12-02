#include "esp_winre_registration.h"

#include "ytec/bootrepair/bcd_device.h"

#include <Objbase.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <string_view>

namespace ytec::vssrequester::detail {
namespace {

using bootrepair::BcdDeviceGuid;
using bootrepair::BcdDeviceReferenceFields;
using bootrepair::BcdDeviceReferenceKind;
using bootrepair::BcdGptPartitionReference;

constexpr std::string_view object_prefix = "objects\\";
constexpr std::string_view description_suffix = "\\description";

bool valid_guid(GUID value) noexcept { return value != GUID{}; }

bool equal_text(std::wstring_view left, std::wstring_view right) noexcept {
  return left.size() == right.size() &&
      CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
          right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::optional<EspBcdTree::ValueView> element(const EspBcdTree& tree,
    std::string_view object, std::string_view id) noexcept {
  std::array<char, 96> path{};
  constexpr std::string_view middle = "\\elements\\";
  const auto size = object_prefix.size() + object.size() + middle.size() + id.size();
  if (size > path.size()) return std::nullopt;
  auto* cursor = path.data();
  cursor = std::copy(object_prefix.begin(), object_prefix.end(), cursor);
  cursor = std::copy(object.begin(), object.end(), cursor);
  cursor = std::copy(middle.begin(), middle.end(), cursor);
  std::copy(id.begin(), id.end(), cursor);
  return tree.value({path.data(), size}, "element");
}

std::optional<std::uint32_t> object_type(
    const EspBcdTree& tree, std::string_view object) noexcept {
  std::array<char, 96> path{};
  const auto size = object_prefix.size() + object.size() + description_suffix.size();
  if (size > path.size()) return std::nullopt;
  auto* cursor = path.data();
  cursor = std::copy(object_prefix.begin(), object_prefix.end(), cursor);
  cursor = std::copy(object.begin(), object.end(), cursor);
  std::copy(description_suffix.begin(), description_suffix.end(), cursor);
  const auto value = tree.value({path.data(), size}, "type");
  if (!value || value->type != REG_DWORD || value->data.size() != 4) return std::nullopt;
  std::uint32_t type{};
  for (unsigned i = 0; i != 4; ++i)
    type |= std::to_integer<std::uint32_t>(value->data[i]) << (8U * i);
  return type;
}

bool equal_guid(std::string_view encoded, std::wstring_view expected) noexcept {
  if (encoded.size() != expected.size() || encoded.size() != 38) return false;
  for (std::size_t i = 0; i < encoded.size(); ++i) {
    const auto left = static_cast<unsigned char>(encoded[i]);
    const auto right = static_cast<unsigned>(expected[i]);
    if (left != right &&
        !(left >= 'a' && left <= 'f' &&
          static_cast<unsigned>(left - 'a' + 'A') == right) &&
        !(left >= 'A' && left <= 'F' &&
          static_cast<unsigned>(left - 'A' + 'a') == right)) return false;
  }
  return true;
}

bool is_gpt_partition(const BcdDeviceReferenceFields& device,
    GUID disk, GUID partition, BcdDeviceReferenceKind kind) noexcept {
  if (device.kind != kind || !std::holds_alternative<BcdGptPartitionReference>(device.partition))
    return false;
  const auto& observed = std::get<BcdGptPartitionReference>(device.partition);
  return observed.disk_guid == std::bit_cast<BcdDeviceGuid>(disk) &&
      observed.partition_guid == std::bit_cast<BcdDeviceGuid>(partition);
}

std::optional<BcdDeviceReferenceFields> device(const EspBcdTree& tree,
    std::string_view object, std::string_view id) noexcept {
  const auto raw = element(tree, object, id);
  if (!raw) return std::nullopt;
  return bootrepair::decode_bcd_device_reference(raw->type, raw->data);
}

bool plain(const EspBcdTree& tree, std::string_view object,
    std::string_view id, GUID disk, GUID partition) noexcept {
  const auto observed = device(tree, object, id);
  return observed &&
      is_gpt_partition(*observed, disk, partition, BcdDeviceReferenceKind::partition) &&
      observed->additional_options == BcdDeviceGuid{} &&
      observed->relative_file_path().empty();
}

bool text(const EspBcdTree& tree, std::string_view object, std::string_view id,
    DWORD type, std::wstring_view expected, std::size_t terminators = 1) noexcept {
  const auto raw = element(tree, object, id);
  if (!raw || raw->type != type ||
      raw->data.size() != (expected.size() + terminators) * sizeof(wchar_t)) return false;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    const auto actual = static_cast<wchar_t>(
        std::to_integer<unsigned>(raw->data[i * 2]) |
        (std::to_integer<unsigned>(raw->data[i * 2 + 1]) << 8));
    if (!equal_text(std::wstring_view(&actual, 1), expected.substr(i, 1))) return false;
  }
  return std::all_of(raw->data.begin() + expected.size() * 2, raw->data.end(),
      [](std::byte value) { return value == std::byte{}; });
}

bool true_flag(const EspBcdTree& tree,
    std::string_view object, std::string_view id) noexcept {
  const auto raw = element(tree, object, id);
  return raw && raw->type == REG_BINARY && raw->data.size() == 1 &&
      raw->data.front() == std::byte{1};
}

bool valid_main_optional(const EspBcdTree& tree, std::string_view object) noexcept {
  std::array<char, 96> path{};
  constexpr std::string_view suffix = "\\elements\\26000022";
  const auto size = object_prefix.size() + object.size() + suffix.size();
  if (size > path.size()) return false;
  std::copy(object_prefix.begin(), object_prefix.end(), path.data());
  std::copy(object.begin(), object.end(), path.data() + object_prefix.size());
  std::copy(suffix.begin(), suffix.end(), path.data() + object_prefix.size() + object.size());
  if (!tree.keys().contains(std::string_view(path.data(), size))) return true;
  const auto raw = element(tree, object, "26000022");
  return raw && raw->type == REG_BINARY && raw->data.size() == 1 &&
      raw->data.front() == std::byte{};
}

bool loader_profile(const EspBcdTree& tree,
    std::string_view object, bool recovery) noexcept {
  return text(tree, object, "12000002", REG_SZ, LR"(\Windows\System32\winload.efi)") &&
      text(tree, object, "22000002", REG_SZ, LR"(\Windows)", recovery ? 2 : 1);
}

}  // namespace

bool verify_esp_winre_registration(const EspBcdTree& tree,
    const EspWinReRegistration& expected, EspBcdCheckpoint checkpoint,
    void* context) noexcept {
  if (!tree.sealed() || !checkpoint || !checkpoint(context) || !valid_guid(expected.disk) ||
      !valid_guid(expected.windows_partition) || !valid_guid(expected.recovery_partition) ||
      expected.recovery_loader.size() != 38 ||
      (!equal_text(expected.recovery_directory, LR"(\Recovery\WindowsRE)") &&
       !equal_text(expected.recovery_directory, LR"(\Windows\System32\Recovery)")))
    return false;
  std::array<char, 38> recovery_id{};
  for (std::size_t i = 0; i < recovery_id.size(); ++i) {
    if (expected.recovery_loader[i] > 127) return false;
    const auto ch = expected.recovery_loader[i];
    recovery_id[i] = static_cast<char>(ch >= L'A' && ch <= L'F' ? ch + 32 : ch);
  }
  std::string_view r(recovery_id.data(), recovery_id.size());
  if (object_type(tree, r) != 0x10200003U ||
      !loader_profile(tree, r, true) || !true_flag(tree, r, "26000022"))
    return false;
  const auto ram = device(tree, r, "11000001");
  const auto osram = device(tree, r, "21000001");
  if (!ram || !osram ||
      !is_gpt_partition(*ram, expected.disk, expected.recovery_partition,
          BcdDeviceReferenceKind::ramdisk_file) ||
      !is_gpt_partition(*osram, expected.disk, expected.recovery_partition,
          BcdDeviceReferenceKind::ramdisk_file) ||
      ram->additional_options != osram->additional_options ||
      ram->additional_options == BcdDeviceGuid{}) return false;
  std::array<wchar_t, 39> options_id{};
  const auto option_guid = std::bit_cast<GUID>(ram->additional_options);
  if (StringFromGUID2(option_guid, options_id.data(), static_cast<int>(options_id.size())) != 39)
    return false;
  const auto expected_wim = equal_text(expected.recovery_directory, LR"(\Recovery\WindowsRE)")
      ? LR"(\Recovery\WindowsRE\Winre.wim)" : LR"(\Windows\System32\Recovery\Winre.wim)";
  if (!equal_text(ram->relative_file_path(), expected_wim) ||
      !equal_text(osram->relative_file_path(), expected_wim)) return false;
  std::array<char, 38> option_id{};
  for (std::size_t i = 0; i < option_id.size(); ++i)
    option_id[i] = static_cast<char>(options_id[i] >= L'A' && options_id[i] <= L'F'
        ? options_id[i] + 32 : options_id[i]);
  std::string_view o(option_id.data(), option_id.size());
  if (object_type(tree, o) != 0x30000000U ||
      !plain(tree, o, "31000003", expected.disk, expected.recovery_partition))
    return false;
  const auto expected_sdi = equal_text(expected.recovery_directory, LR"(\Recovery\WindowsRE)")
      ? LR"(\Recovery\WindowsRE\boot.sdi)" : LR"(\Windows\System32\Recovery\boot.sdi)";
  if (!text(tree, o, "32000004", REG_SZ, expected_sdi)) return false;

  std::optional<std::string_view> selected;
  for (const auto& key : tree.keys()) {
    if (!checkpoint(context)) return false;
    const std::string_view path(key);
    if (!path.starts_with(object_prefix) || !path.ends_with(description_suffix) ||
        path.size() != object_prefix.size() + 38 + description_suffix.size()) continue;
    const auto id = path.substr(object_prefix.size(), 38);
    if (equal_guid(id, expected.recovery_loader) ||
        object_type(tree, id) != 0x10200003U) continue;
    const bool d = plain(tree, id, "11000001", expected.disk, expected.windows_partition);
    const bool od = plain(tree, id, "21000001", expected.disk, expected.windows_partition);
    if (d != od || (d && selected)) return false;
    if (d) selected = id;
  }
  if (!selected || !loader_profile(tree, *selected, false) ||
      !true_flag(tree, *selected, "16000009") ||
      !text(tree, *selected, "14000008", REG_MULTI_SZ, expected.recovery_loader, 2) ||
      !valid_main_optional(tree, *selected)) return false;
  return checkpoint(context);
}

}
