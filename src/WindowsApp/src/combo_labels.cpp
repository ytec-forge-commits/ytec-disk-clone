#include "ytec/windowsapp/combo_labels.h"

#include <array>
#include <new>
#include <string>
#include <vector>

namespace ytec::windowsapp {

bool relabel_combo_choices(
    const HWND combo, const std::span<const std::wstring_view> labels) {
  std::array<wchar_t, 32> class_name{};
  if (combo == nullptr ||
      GetWindowThreadProcessId(combo, nullptr) != GetCurrentThreadId() ||
      GetClassNameW(combo, class_name.data(),
          static_cast<int>(class_name.size())) == 0 ||
      _wcsicmp(class_name.data(), L"COMBOBOX") != 0) {
    return false;
  }
  const auto style = GetWindowLongPtrW(combo, GWL_STYLE);
  if ((style & 3) != CBS_DROPDOWNLIST ||
      (style & (CBS_SORT | CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) != 0 ||
      labels.empty() || labels.size() > 256 ||
      SendMessageW(combo, CB_GETCOUNT, 0, 0) !=
          static_cast<LRESULT>(labels.size())) {
    return false;
  }
  // Copy all views before changing anything: caller views need not have a
  // trailing NUL. No memory-allocation failure may reset the current choices.
  std::vector<std::wstring> strings;
  try {
    strings.reserve(labels.size());
    for (const auto label : labels) {
      if (label.empty() || label.size() > 32767 ||
          label.find(L'\0') != std::wstring_view::npos) {
        return false;
      }
      strings.emplace_back(label);
    }
  } catch (const std::bad_alloc&) {
    return false;
  }
  const auto selection = SendMessageW(combo, CB_GETCURSEL, 0, 0);
  struct RestoreSelection final {
    HWND combo;
    LRESULT selection;
    ~RestoreSelection() {
      SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(selection), 0);
    }
  } restore{combo, selection};
  for (std::size_t index = 0; index < strings.size(); ++index) {
    const auto data = SendMessageW(combo, CB_GETITEMDATA, index, 0);
    // Insert first. If native allocation fails the old item still exists.
    if (SendMessageW(combo, CB_INSERTSTRING, index,
            reinterpret_cast<LPARAM>(strings[index].c_str())) !=
        static_cast<LRESULT>(index)) {
      return false;
    }
    if (SendMessageW(combo, CB_SETITEMDATA, index, data) == CB_ERR ||
        SendMessageW(combo, CB_DELETESTRING, index + 1, 0) == CB_ERR) {
      SendMessageW(combo, CB_DELETESTRING, index, 0);
      return false;
    }
  }
  return true;
}

}  // namespace ytec::windowsapp
