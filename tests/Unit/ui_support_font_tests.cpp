#include "ytec/uisupport/private_fonts.h"
#include "ytec/windowsapp/layout.h"
#include "resource.h"

#include <Windows.h>

#include <cstdlib>
#include <array>
#include <iostream>
#include <string>

namespace {

[[noreturn]] void fail(const char* message) {
  std::cerr << "FAIL: " << message << '\n';
  std::exit(1);
}

void check(const bool condition, const char* message) {
  if (!condition) {
    fail(message);
  }
}

void verify_face(const wchar_t* requested, const wchar_t* expected) {
  const HFONT font = CreateFontW(
      -18,
      0,
      0,
      0,
      FW_NORMAL,
      FALSE,
      FALSE,
      FALSE,
      DEFAULT_CHARSET,
      OUT_DEFAULT_PRECIS,
      CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY,
      DEFAULT_PITCH,
      requested);
  if (font == nullptr) {
    fail("CreateFontW failed");
  }
  const HDC dc = CreateCompatibleDC(nullptr);
  if (dc == nullptr) {
    static_cast<void>(DeleteObject(font));
    fail("CreateCompatibleDC failed");
  }
  const HGDIOBJ previous = SelectObject(dc, font);
  if (previous == nullptr || previous == HGDI_ERROR) {
    static_cast<void>(DeleteDC(dc));
    static_cast<void>(DeleteObject(font));
    fail("SelectObject failed");
  }

  wchar_t face[LF_FACESIZE]{};
  const int copied = GetTextFaceW(dc, LF_FACESIZE, face);
  if (copied <= 0) {
    static_cast<void>(SelectObject(dc, previous));
    static_cast<void>(DeleteDC(dc));
    static_cast<void>(DeleteObject(font));
    fail("GetTextFaceW failed");
  }
  const bool face_matches = std::wstring(face) == expected;

  static_cast<void>(SelectObject(dc, previous));
  static_cast<void>(DeleteDC(dc));
  static_cast<void>(DeleteObject(font));
  check(face_matches, "private font face was substituted");
}

// This catches the resource's short fixed-width buttons clipping the actual
// long action labels after main.cpp installs its 18-pixel body font. Dialogs
// remain hidden and no product operation or password entry is invoked.
void verify_dialog_action_labels(const wchar_t* face) {
  struct Labels { int resource; const wchar_t* primary; const wchar_t* cancel; };
  constexpr std::array cases{
      Labels{IDD_TSUMUGI_PASSWORD, L"このパスワードを使用", L"キャンセル"},
      Labels{IDD_TSUMUGI_PASSWORD, L"Use this password", L"Cancel"},
      Labels{IDD_CLONE_CONFIRMATION, L"復元を開始", L"キャンセル"},
      Labels{IDD_CLONE_CONFIRMATION,
          L"完全拘束した所有対象だけを破棄", L"キャンセル"},
      Labels{IDD_CLONE_CONFIRMATION,
          L"Discard only the bound owned files", L"Cancel"}};
  unsigned failures{};
  // Logical layout-scale simulation, not a claim of running four OS DPI
  // settings. Scale real child bounds and the real font together, then measure
  // what the resulting native controls can display.
  for (const auto scale : {100, 125, 150, 200}) {
    for (const auto& value : cases) {
      const HWND dialog = CreateDialogParamW(GetModuleHandleW(nullptr),
          MAKEINTRESOURCEW(value.resource), nullptr,
          [](HWND, UINT, WPARAM, LPARAM) -> INT_PTR { return FALSE; }, 0);
      if (dialog == nullptr) { fail("hidden production dialog resource missing"); }
      check(!IsWindowVisible(dialog), "layout test must never show host UI");
      RECT client{};check(GetClientRect(dialog, &client) != FALSE, "dialog bounds");
      RECT window{};check(GetWindowRect(dialog, &window) != FALSE, "dialog frame");
      check(SetWindowPos(dialog, nullptr, 0, 0,
                MulDiv(client.right, scale, 100) +
                    window.right - window.left - client.right,
                MulDiv(client.bottom, scale, 100) +
                    window.bottom - window.top - client.bottom,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
          "scale hidden parent with its controls");
      check(GetClientRect(dialog, &client) != FALSE, "scaled dialog bounds");
      const HFONT font = CreateFontW(-MulDiv(18, scale, 100), 0, 0, 0,
          FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
      if (font == nullptr) { fail("real action-label font"); }
      RECT buttons[2]{};
      for (int index = 0; index != 2; ++index) {
        const HWND button = GetDlgItem(dialog, index == 0 ? IDOK : IDCANCEL);
        if (button == nullptr) { fail("real dialog action button"); }
        RECT rect{};check(GetWindowRect(button, &rect) != FALSE, "button bounds");
        SetLastError(ERROR_SUCCESS);
        check(MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&rect), 2)
                  != 0 || GetLastError() == ERROR_SUCCESS, "map button bounds");
        buttons[index] = rect;
        const int width = MulDiv(rect.right - rect.left, scale, 100);
        const int height = MulDiv(rect.bottom - rect.top, scale, 100);
        check(SetWindowPos(button, nullptr, MulDiv(rect.left, scale, 100),
                  MulDiv(rect.top, scale, 100), width, height,
                  SWP_NOZORDER | SWP_NOACTIVATE) != FALSE, "scale hidden control");
        const auto* label = index == 0 ? value.primary : value.cancel;
        check(SetWindowTextW(button, label) != FALSE, "real action label");
        SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        const HDC dc = GetDC(button);
        if (dc == nullptr) { fail("button text DC"); }
        const auto previous = SelectObject(dc, font);
        SIZE measured{};
        check(GetTextExtentPoint32W(dc, label, lstrlenW(label), &measured)
                  != FALSE, "measure rendered action label");
        SelectObject(dc, previous);ReleaseDC(button, dc);
        if (measured.cx + MulDiv(16, scale, 100) > width ||
            measured.cy + MulDiv(6, scale, 100) > height) {
          ++failures;
          std::cerr << "clipped action: resource=" << value.resource
                    << " scale=" << scale << " control="
                    << (index == 0 ? IDOK : IDCANCEL) << " textWidth="
                    << measured.cx << " available=" << width << '\n';
        }
        RECT actual{};check(GetWindowRect(button, &actual) != FALSE,
            "scaled button bounds");
        SetLastError(ERROR_SUCCESS);
        check(MapWindowPoints(nullptr, dialog,
                  reinterpret_cast<POINT*>(&actual), 2) != 0 ||
                  GetLastError() == ERROR_SUCCESS, "map scaled button bounds");
        check(actual.left >= 0 && actual.top >= 0 &&
                  actual.right <= client.right && actual.bottom <= client.bottom,
            "button outside scaled dialog client");
      }
      check(buttons[0].right <= buttons[1].left,
          "primary/cancel buttons must not overlap");
      DestroyWindow(dialog);DeleteObject(font);
    }
  }
  check(failures == 0, "production dialog clips action labels");
}

// A 202-pixel secondary action clipped the real capacity-settings label even
// at 1280px. Measure its actual body-font glyphs against the shared layout.
void verify_capacity_action_label(const wchar_t* face) {
  const HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE,
      FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
  if (font == nullptr) { fail("capacity action font"); }
  const HDC dc = CreateCompatibleDC(nullptr);
  if (dc == nullptr) { DeleteObject(font); fail("capacity action DC"); }
  const auto previous = SelectObject(dc, font);
  constexpr auto* label = L"パーティション・容量設定…";
  SIZE text{};
  check(GetTextExtentPoint32W(dc, label, lstrlenW(label), &text) != FALSE,
      "measure actual capacity action label");
  SelectObject(dc, previous);DeleteDC(dc);DeleteObject(font);
  for (const int width : {960, 1024, 1280, 1920}) {
    const auto layout = ytec::windowsapp::calculate_bottom_action_layout(width);
    if (text.cx + 24 > layout.secondary_action.width()) {
      std::cerr << "capacity action textWidth=" << text.cx
                << " available=" << layout.secondary_action.width() << '\n';
      fail("capacity settings action clips its label");
    }
    check(layout.secondary_action.right + 18 <= layout.primary_action.left,
        "capacity and primary actions overlap");
    check(layout.secondary_action.left >= 286 &&
              layout.primary_action.right <= width - 36,
        "actions escape content bounds");
  }
}

// The verification instruction wraps to three real-font lines; the original
// 30-DLU static clipped its final line even though the buttons fitted.
void verify_password_instructions(const wchar_t* face) {
  constexpr std::array messages{
      L"新しいイメージの暗号化パスワードを2回入力してください。パスワードはイメージ作成の完了または停止時にメモリから消去します。",
      L"固定ヘッダーはこのイメージが暗号化済みであることを示しています。完全検証のためパスワードを入力してください。パスワードは検証完了または停止時にメモリから消去します。",
      L"暗号化イメージを復元するため、パスワードをもう一度入力してください。復元処理の完了または停止時にメモリから消去します。"};
  const HWND dialog = CreateDialogParamW(GetModuleHandleW(nullptr),
      MAKEINTRESOURCEW(IDD_TSUMUGI_PASSWORD), nullptr,
      [](HWND, UINT, WPARAM, LPARAM) -> INT_PTR { return FALSE; }, 0);
  if (dialog == nullptr) { fail("hidden password resource"); }
  const HWND prompt = GetDlgItem(dialog, IDC_PASSWORD_PROMPT);
  if (prompt == nullptr) { fail("real password instruction control"); }
  RECT bounds{};check(GetClientRect(prompt, &bounds) != FALSE,
      "password instruction bounds");
  for (const int scale : {100, 125, 150, 200}) {
    const HFONT font = CreateFontW(-MulDiv(18, scale, 100), 0, 0, 0,
        FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    if (font == nullptr) { fail("instruction font"); }
    const HDC dc = CreateCompatibleDC(nullptr);
    if (dc == nullptr) { DeleteObject(font); fail("instruction DC"); }
    const auto previous = SelectObject(dc, font);
    for (const auto* message : messages) {
      RECT measured{0, 0, MulDiv(bounds.right, scale, 100), 0};
      check(DrawTextW(dc, message, -1, &measured,
                DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX) != 0,
          "measure complete password instruction");
      if (measured.bottom + MulDiv(4, scale, 100) >
          MulDiv(bounds.bottom, scale, 100)) {
        std::cerr << "password instruction height=" << measured.bottom
                  << " available=" << MulDiv(bounds.bottom, scale, 100) << '\n';
        fail("password instruction final line is clipped");
      }
    }
    SelectObject(dc, previous);DeleteDC(dc);DeleteObject(font);
  }
  DestroyWindow(dialog);
}

}  // namespace

int main() {
  ytec::uisupport::PrivateFontCollection fonts;
  check(
      fonts.load_line_seed_jp(GetModuleHandleW(nullptr)),
      "embedded LINE Seed JP resources failed to load");
  check(fonts.line_seed_jp_available(), "LINE Seed JP is unavailable");
  verify_face(fonts.regular_face(), L"LINE Seed JP App_TTF Regular");
  verify_face(fonts.bold_face(), L"LINE Seed JP App_TTF Bold");
  verify_dialog_action_labels(fonts.regular_face());
  verify_dialog_action_labels(L"Yu Gothic UI");
  verify_capacity_action_label(fonts.regular_face());
  verify_capacity_action_label(L"Yu Gothic UI");
  verify_password_instructions(fonts.regular_face());
  verify_password_instructions(L"Yu Gothic UI");
  std::cout << "ui support font tests: PASS\n";
  return 0;
}
