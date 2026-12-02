#ifdef _MSC_VER
// MSVC emits C6553 for the scalar _In_opt_ declaration in winreg.h.
#pragma warning(disable : 6553)
#endif

#include "esp_loaded_bcd.h"

#include <algorithm>
#include <tuple>

namespace ytec::vssrequester::detail {
namespace {
constexpr std::wstring_view nt_volume_prefix = L"\\Device\\HarddiskVolume";
constexpr std::wstring_view global_root = L"\\\\?\\GLOBALROOT";
constexpr std::wstring_view volume_guid_prefix = L"\\\\?\\Volume";
constexpr std::wstring_view bcd_suffix = L"\\EFI\\Microsoft\\Boot\\BCD";
constexpr REGSAM read_key = KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY;

bool equal_ordinal(std::wstring_view a, std::wstring_view b) noexcept {
  return a.size() == b.size() && !a.empty() &&
      CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(),
          static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool is_nt_volume(std::wstring_view volume) noexcept {
  if (volume.size() <= nt_volume_prefix.size() ||
      !equal_ordinal(volume.substr(0, nt_volume_prefix.size()), nt_volume_prefix)) return false;
  const auto number = volume.substr(nt_volume_prefix.size());
  if (number.size() > 10 || number.front() < L'1' || number.front() > L'9') return false;
  std::uint64_t parsed = 0;
  for (const auto c : number) {
    if (c < L'0' || c > L'9') return false;
    parsed = parsed * 10 + static_cast<unsigned>(c - L'0');
  }
  return parsed <= MAXDWORD;
}

std::wstring_view resolve_volume(std::wstring_view alias, std::span<wchar_t> buffer) noexcept {
  if (alias.size() > global_root.size() &&
      equal_ordinal(alias.substr(0, global_root.size()), global_root)) {
    const auto path = alias.substr(global_root.size());
    return is_nt_volume(path) ? path : std::wstring_view{};
  }
  if (alias.size() != volume_guid_prefix.size() + 38 ||
      !equal_ordinal(alias.substr(0, volume_guid_prefix.size()), volume_guid_prefix) ||
      alias.find(L'\0') != std::wstring_view::npos) return {};
  std::array<wchar_t, 49> device{};
  const auto name = alias.substr(4);
  std::copy(name.begin(), name.end(), device.begin());
  const auto size = QueryDosDeviceW(device.data(), buffer.data(), static_cast<DWORD>(buffer.size()));
  if (size < 3 || size > buffer.size()) return {};
  const auto returned = buffer.first(size);
  const auto end = std::find(returned.begin(), returned.end(), L'\0');
  const auto length = static_cast<std::size_t>(end - returned.begin());
  if (length + 2 != size || returned[length + 1] != L'\0') return {};
  const std::wstring_view target(returned.data(), length);
  return is_nt_volume(target) ? target : std::wstring_view{};
}

DWORD check_hivelist(HKEY hivelist, std::wstring_view volume) noexcept {
  std::array<wchar_t, 512> path{};
  DWORD type = REG_NONE;
  DWORD size = static_cast<DWORD>(sizeof(path));
  const auto result = RegQueryValueExW(hivelist, L"\\REGISTRY\\MACHINE\\BCD00000000",
      nullptr, &type, reinterpret_cast<BYTE*>(path.data()), &size);
  if (result != ERROR_SUCCESS) return static_cast<DWORD>(result);
  if (size > sizeof(path) || size % sizeof(wchar_t) != 0 ||
      !esp_bcd_hivelist_matches(volume, type, std::span(path).first(size / sizeof(wchar_t)))) {
    return ERROR_INVALID_DATA;
  }
  return ERROR_SUCCESS;
}

bool ascii_name(std::span<const wchar_t> source, std::span<char> destination) noexcept {
  if (source.size() > destination.size()) return false;
  for (std::size_t index = 0; index < source.size(); ++index) {
    auto c = source[index];
    if (c < 32 || c >= 127 || c == L'\\') return false;
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + L'a' - L'A');
    destination[index] = static_cast<char>(c);
  }
  return true;
}

DWORD query_stamp(HKEY key, EspBcdKeyStamp& stamp) noexcept {
  std::array<wchar_t, 256> class_name{};
  DWORD class_length = static_cast<DWORD>(class_name.size());
  FILETIME write{};
  const auto result = RegQueryInfoKeyW(key, class_name.data(), &class_length, nullptr,
      &stamp.children, &stamp.child_name_limit, nullptr, &stamp.values, &stamp.value_name_limit,
      &stamp.data_limit, nullptr, &write);
  if (result != ERROR_SUCCESS) return static_cast<DWORD>(result);
  if (class_length != 0 || stamp.children > 4096 || stamp.child_name_limit > 255 ||
      stamp.values > 256 || stamp.value_name_limit > 255 || stamp.data_limit > 512) {
    return ERROR_INVALID_DATA;
  }
  stamp.last_write = (static_cast<std::uint64_t>(write.dwHighDateTime) << 32) | write.dwLowDateTime;
  return ERROR_SUCCESS;
}

class RegistryObservation final {
 public:
  RegistryObservation(EspBcdRegistryHandles& handles, EspLoadedBcdView& view,
      EspBcdCheckpoint checkpoint, void* context)
      : handles_(handles), view_(view), checkpoint_(checkpoint), context_(context) {}

  DWORD read(std::wstring_view alias) {
    if (!active()) return ERROR_CANCELLED;
    std::array<wchar_t, 128> volume_buffer{};
    const auto volume = resolve_volume(alias, volume_buffer);
    if (volume.empty()) return ERROR_INVALID_DATA;
    EspBcdRegistryHandles::Key hivelist(handles_);
    auto result = hivelist.open(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\hivelist", KEY_QUERY_VALUE | KEY_WOW64_64KEY);
    if (result != ERROR_SUCCESS) return result;
    result = check_hivelist(hivelist.get(), volume);
    if (result != ERROR_SUCCESS) return result;
    EspBcdRegistryHandles::Key root(handles_);
    result = root.open(HKEY_LOCAL_MACHINE, L"BCD00000000", read_key);
    if (result != ERROR_SUCCESS) return result;
    result = read_key_tree(root.get(), {}, 0);
    if (result != ERROR_SUCCESS) return result;
    if (!active()) return ERROR_CANCELLED;
    std::array<wchar_t, 128> last_buffer{};
    if (!equal_ordinal(volume, resolve_volume(alias, last_buffer))) return ERROR_INVALID_DATA;
    result = check_hivelist(hivelist.get(), volume);
    if (result != ERROR_SUCCESS) return result;
    root.close();
    hivelist.close();
    if (const auto cleanup = handles_.cleanup_failure(); cleanup.error != ERROR_SUCCESS) {
      return cleanup.error;
    }
    return active() && view_.tree.seal() ? ERROR_SUCCESS : ERROR_INVALID_DATA;
  }

 private:
  bool active() const noexcept { return checkpoint_ && checkpoint_(context_); }

  DWORD read_values(HKEY key, std::string_view path, const EspBcdKeyStamp& before) {
    std::array<wchar_t, 256> name{};
    std::array<char, 255> ascii{};
    std::array<std::byte, 512> bytes{};
    for (DWORD index = 0; index <= before.values; ++index) {
      if (!active()) return ERROR_CANCELLED;
      DWORD count = static_cast<DWORD>(name.size());
      DWORD size = static_cast<DWORD>(bytes.size());
      DWORD type = REG_NONE;
      const auto status = RegEnumValueW(key, index, name.data(), &count, nullptr, &type,
          reinterpret_cast<BYTE*>(bytes.data()), &size);
      if (index == before.values) {
        return status == ERROR_NO_MORE_ITEMS ? ERROR_SUCCESS : ERROR_INVALID_DATA;
      }
      if (status != ERROR_SUCCESS) return static_cast<DWORD>(status);
      if (count >= name.size() || name[count] != L'\0' || size > bytes.size() ||
          !ascii_name(std::span(name).first(count), ascii) ||
          !view_.tree.add_value(path, {ascii.data(), count}, type, std::span(bytes).first(size))) {
        return ERROR_INVALID_DATA;
      }
    }
    return ERROR_INVALID_DATA;
  }

  DWORD read_children(HKEY key, std::string_view path, unsigned depth,
      const EspBcdKeyStamp& before) {
    std::array<wchar_t, 256> name{};
    std::array<char, 255> ascii{};
    for (DWORD index = 0; index <= before.children; ++index) {
      if (!active()) return ERROR_CANCELLED;
      DWORD count = static_cast<DWORD>(name.size());
      const auto status = RegEnumKeyExW(key, index, name.data(), &count, nullptr,
          nullptr, nullptr, nullptr);
      if (index == before.children) {
        return status == ERROR_NO_MORE_ITEMS ? ERROR_SUCCESS : ERROR_INVALID_DATA;
      }
      if (status != ERROR_SUCCESS) return static_cast<DWORD>(status);
      if (depth == 8 || count == 0 || count >= name.size() || name[count] != L'\0' ||
          !ascii_name(std::span(name).first(count), ascii)) return ERROR_INVALID_DATA;
      std::pmr::string child_path(path, &view_.tree.memory());
      if (!child_path.empty()) child_path += '\\';
      child_path.append(ascii.data(), count);
      EspBcdRegistryHandles::Key child(handles_);
      const auto open = child.open(key, name.data(), read_key);
      if (open != ERROR_SUCCESS) return open;
      const auto enumerated = read_key_tree(child.get(), child_path, depth + 1);
      if (enumerated != ERROR_SUCCESS) return enumerated;
      child.close();
      if (const auto cleanup = handles_.cleanup_failure(); cleanup.error != ERROR_SUCCESS) {
        return cleanup.error;
      }
    }
    return ERROR_INVALID_DATA;
  }

  DWORD read_key_tree(HKEY key, std::string_view path, unsigned depth) {
    if (!active()) return ERROR_CANCELLED;
    EspBcdKeyStamp before{};
    auto result = query_stamp(key, before);
    if (result != ERROR_SUCCESS) return result;
    if (!view_.tree.add_key(path)) return ERROR_INVALID_DATA;
    result = read_values(key, path, before);
    if (result != ERROR_SUCCESS) return result;
    result = read_children(key, path, depth, before);
    if (result != ERROR_SUCCESS) return result;
    EspBcdKeyStamp after{};
    result = query_stamp(key, after);
    if (result != ERROR_SUCCESS) return result;
    if (before != after || !view_.stamps.emplace(std::piecewise_construct,
        std::forward_as_tuple(path), std::forward_as_tuple(before)).second) return ERROR_INVALID_DATA;
    return active() ? ERROR_SUCCESS : ERROR_CANCELLED;
  }

  EspBcdRegistryHandles& handles_;
  EspLoadedBcdView& view_;
  EspBcdCheckpoint checkpoint_;
  void* context_;
};
}

std::wstring_view resolve_esp_nt_volume(std::wstring_view source_alias,
    std::span<wchar_t> buffer) noexcept {
  return resolve_volume(source_alias, buffer);
}

bool esp_bcd_hivelist_matches(std::wstring_view nt_volume, DWORD value_type,
    std::span<const wchar_t> value) noexcept {
  if (value_type != REG_SZ || !is_nt_volume(nt_volume)) return false;
  const auto path_size = nt_volume.size() + bcd_suffix.size();
  if (value.size() != path_size + 1 && value.size() != path_size + 2) return false;
  const std::wstring_view path(value.data(), path_size);
  return equal_ordinal(path.substr(0, nt_volume.size()), nt_volume) &&
      equal_ordinal(path.substr(nt_volume.size()), bcd_suffix) &&
      std::all_of(value.begin() + static_cast<std::ptrdiff_t>(path_size), value.end(),
          [](wchar_t c) { return c == L'\0'; });
}

EspBcdRegistryHandles::Key::~Key() { close(); }

DWORD EspBcdRegistryHandles::Key::open(HKEY parent, const wchar_t* name, REGSAM rights) noexcept {
  if (owner_.failure_.error != ERROR_SUCCESS) return owner_.failure_.error;
  if (slot_ != capacity) return ERROR_INVALID_STATE;
  const auto slot = std::find(owner_.keys_.begin(), owner_.keys_.end(), nullptr);
  if (slot == owner_.keys_.end()) return ERROR_TOO_MANY_OPEN_FILES;
  HKEY opened = nullptr;
  const auto result = RegOpenKeyExW(parent, name, REG_OPTION_OPEN_LINK, rights, &opened);
  if (result != ERROR_SUCCESS) return static_cast<DWORD>(result);
  if (!opened) return ERROR_INVALID_HANDLE;
  *slot = opened;
  slot_ = static_cast<std::size_t>(slot - owner_.keys_.begin());
  return ERROR_SUCCESS;
}

HKEY EspBcdRegistryHandles::Key::get() const noexcept {
  return slot_ < capacity ? owner_.keys_[slot_] : nullptr;
}

void EspBcdRegistryHandles::Key::close() noexcept {
  if (slot_ >= capacity) return;
  const auto index = slot_;
  slot_ = capacity;
  const auto result = RegCloseKey(owner_.keys_[index]);
  if (result == ERROR_SUCCESS) {
    owner_.keys_[index] = nullptr;
  } else {
    auto& failure = owner_.failure_;
    if (failure.error == ERROR_SUCCESS) {
      failure.error = static_cast<DWORD>(result);
      failure.slot = static_cast<std::uint32_t>(index);
    }
    ++failure.outstanding;
  }
}

DWORD read_loaded_esp_bcd(std::wstring_view source_alias, EspBcdRegistryHandles& handles,
    EspLoadedBcdView& view, EspBcdCheckpoint checkpoint, void* context) {
  if (view.tree.key_count() != 0 || view.tree.value_count() != 0 || !view.stamps.empty()) {
    return ERROR_INVALID_STATE;
  }
  return RegistryObservation(handles, view, checkpoint, context).read(source_alias);
}

bool equal_esp_bcd_observations(const EspLoadedBcdView& before, const EspBcdTree& disk,
    const EspLoadedBcdView& after, EspBcdCheckpoint checkpoint, void* context) noexcept {
  if (!checkpoint || !before.tree.same_content(disk, checkpoint, context) ||
      !after.tree.same_content(disk, checkpoint, context) ||
      before.stamps.size() != before.tree.key_count() ||
      after.stamps.size() != after.tree.key_count()) return false;
  for (auto left = before.stamps.begin(), right = after.stamps.begin();
       left != before.stamps.end(); ++left, ++right) {
    if (!checkpoint(context) || *left != *right) return false;
  }
  return checkpoint(context);
}
}
