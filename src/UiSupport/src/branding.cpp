#include "ytec/uisupport/branding.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ytec::uisupport::brand {

bool draw_asset(HDC dc, const RECT& bounds, const Asset asset,
    const COLORREF background) noexcept {
  if (dc == nullptr || bounds.right <= bounds.left || bounds.bottom <= bounds.top) {
    return false;
  }
  const HMODULE module = GetModuleHandleW(nullptr);
  const HRSRC resource = FindResourceW(module,
      MAKEINTRESOURCEW(static_cast<unsigned int>(asset)), RT_RCDATA);
  if (resource == nullptr) {
    return false;
  }
  const DWORD length = SizeofResource(module, resource);
  const HGLOBAL loaded = LoadResource(module, resource);
  if (loaded == nullptr) {
    return false;
  }
  const auto* bytes = static_cast<const std::uint8_t*>(
      LockResource(loaded));
  if (bytes == nullptr || length < 8U) {
    return false;
  }
  std::uint32_t width{}, height{};
  std::memcpy(&width, bytes, sizeof(width));
  std::memcpy(&height, bytes + 4U, sizeof(height));
  // These are build-time-owned resources, never files from disk or images.
  if (width == 0U || width > 512U || height == 0U || height > 512U ||
      length != 8U + width * height * 4U) {
    return false;
  }
  try {
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
    const std::uint32_t bg[3]{GetBValue(background), GetGValue(background), GetRValue(background)};
    for (std::size_t index = 0; index < pixels.size(); ++index) {
      const auto* source = bytes + 8U + index * 4U;
      const std::uint32_t alpha = source[3];
      std::uint32_t pixel{};
      for (unsigned int channel = 0; channel < 3U; ++channel) {
        const auto value = (source[channel] * alpha + bg[channel] * (255U - alpha) + 127U) / 255U;
        pixel |= value << (channel * 8U);
      }
      pixels[index] = pixel;
    }
    const double scale = (std::min)(
        static_cast<double>(bounds.right - bounds.left) / width,
        static_cast<double>(bounds.bottom - bounds.top) / height);
    const int draw_width = (std::max)(1, static_cast<int>(width * scale));
    const int draw_height = (std::max)(1, static_cast<int>(height * scale));
    const int left = bounds.left + (bounds.right - bounds.left - draw_width) / 2;
    const int top = bounds.top + (bounds.bottom - bounds.top - draw_height) / 2;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const int saved = SaveDC(dc);
    if (saved == 0) {
      return false;
    }
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    const int result = StretchDIBits(dc, left, top, draw_width, draw_height,
        0, 0, static_cast<int>(width), static_cast<int>(height), pixels.data(),
        &info, DIB_RGB_COLORS, SRCCOPY);
    RestoreDC(dc, saved);
    return result != GDI_ERROR && result != 0;
  } catch (...) {
    return false;
  }
}

void draw_mark(HDC dc, const RECT& bounds) noexcept {
  static_cast<void>(draw_asset(dc, bounds, Asset::mark, sidebar));
}

}  // namespace ytec::uisupport::brand
