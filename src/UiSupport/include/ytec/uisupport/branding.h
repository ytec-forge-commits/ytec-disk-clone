#pragma once

#include <Windows.h>

namespace ytec::uisupport::brand {

// The approved three-thread identity is shared by the Windows and WinPE UIs.
inline constexpr COLORREF canvas = RGB(249, 251, 252);
inline constexpr COLORREF sidebar = RGB(244, 247, 249);
inline constexpr COLORREF selected = RGB(221, 239, 241);
inline constexpr COLORREF ink = RGB(29, 52, 69);
inline constexpr COLORREF muted = RGB(82, 107, 126);
inline constexpr COLORREF border = RGB(205, 219, 229);
inline constexpr COLORREF teal = RGB(20, 119, 130);
inline constexpr COLORREF blue = RGB(82, 135, 167);
inline constexpr COLORREF purple = RGB(136, 115, 175);
inline constexpr COLORREF warning = RGB(153, 94, 22);

enum class Asset : unsigned int {
  mark = 5700,
  hdd,
  sata_ssd,
  nvme_ssd,
  clone,
  create_image,
  restore_image,
  boot_repair,
  rescue_media,
  diagnostics,
};

// Embedded generated artwork only. The alpha is composited onto the solid UI
// background without requiring an image codec (also usable in minimal WinPE).
[[nodiscard]] bool draw_asset(
    HDC dc, const RECT& bounds, Asset asset, COLORREF background) noexcept;

void draw_mark(HDC dc, const RECT& bounds) noexcept;

}  // namespace ytec::uisupport::brand
