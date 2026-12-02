#pragma once

#include <Windows.h>

namespace ytec::test {

// VM product fixtures address controls within the product's scrollable pane
// as well as controls in native modal dialogs. Never search another window.
inline HWND find_control(HWND root, int identifier) {
  DWORD process{};
  if (root == nullptr || IsWindow(root) == FALSE ||
      GetWindowThreadProcessId(root, &process) == 0U ||
      process != GetCurrentProcessId()) {
    return nullptr;
  }
  if (const HWND direct = GetDlgItem(root, identifier)) {
    return direct;
  }
  struct Search final {
    int identifier;
    HWND found{};
    bool ambiguous{};
  } search{identifier};
  EnumChildWindows(root, [](HWND child, LPARAM data) -> BOOL {
    auto& current = *reinterpret_cast<Search*>(data);
    if (GetDlgCtrlID(child) == current.identifier) {
      if (current.found != nullptr) {
        current.ambiguous = true;
        return FALSE;
      }
      current.found = child;
    }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.ambiguous ? nullptr : search.found;
}

}  // namespace ytec::test
