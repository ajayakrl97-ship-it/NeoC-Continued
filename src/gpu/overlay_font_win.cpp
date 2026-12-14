// overlay/font.rs's GDI half: characters outside ASCII drawn by the system's
// fonts into a cell of the panel's grid.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "larp/gpu/overlay.h"

namespace larp::gpu::overlay::detail {

namespace {

bool ascii_equal_ignore_case(std::wstring_view a, std::wstring_view b) {
  if (a.size() != b.size()) return false;
  for (usize i = 0; i < a.size(); ++i) {
    const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c; };
    if (lower(a[i]) != lower(b[i])) return false;
  }
  return true;
}

// The first of `families` the system has (the face GDI gives when asked for
// it is that one); the first if it has none.
std::wstring installed(std::initializer_list<const wchar_t*> families) {
  const HDC dc = CreateCompatibleDC(nullptr);
  if (dc == nullptr) return *families.begin();
  const wchar_t* found = nullptr;
  for (const wchar_t* family : families) {
    const HFONT font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    if (font == nullptr) continue;
    const HGDIOBJ old = SelectObject(dc, font);
    if (old == nullptr) {
      DeleteObject(font);
      continue;
    }
    wchar_t got[64] = {};
    int len = GetTextFaceW(dc, 64, got);
    SelectObject(dc, old);
    DeleteObject(font);
    len = len < 0 ? 0 : len > 64 ? 64 : len;
    std::wstring_view name(got, static_cast<usize>(len));
    while (!name.empty() && name.back() == L'\0') name.remove_suffix(1);
    if (ascii_equal_ignore_case(name, family)) {
      found = family;
      break;
    }
  }
  DeleteDC(dc);
  return found != nullptr ? found : *families.begin();
}

const std::wstring& face_for(char32_t c, bool traditional_cjk) {
  if (char_width(c) == 2) {
    if (traditional_cjk) {
      static const std::wstring tc = installed({L"Microsoft JhengHei UI", L"Microsoft JhengHei", L"Microsoft YaHei UI"});
      return tc;
    }
    static const std::wstring sc = installed({L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimHei"});
    return sc;
  }
  static const std::wstring latin = installed({L"Consolas", L"Segoe UI", L"Tahoma"});
  return latin;
}

using CacheKey = std::tuple<char32_t, u32, u32, bool>;
std::mutex g_cache_lock;
std::map<CacheKey, std::vector<u8>>& cache() {
  static std::map<CacheKey, std::vector<u8>> c;
  return c;
}

}  // namespace

std::optional<std::vector<u8>> rasterize_unicode(char32_t c, u32 width_px, u32 height_px, bool traditional_cjk) {
  if (width_px == 0 || height_px == 0) return std::nullopt;
  const CacheKey key{c, width_px, height_px, traditional_cjk};
  {
    const std::lock_guard guard(g_cache_lock);
    if (const auto hit = cache().find(key); hit != cache().end()) return hit->second;
  }

  const std::wstring& face = face_for(c, traditional_cjk);
  wchar_t units[2] = {};
  int count = 1;
  if (c >= 0x10000) {
    const u32 v = static_cast<u32>(c) - 0x10000;
    units[0] = static_cast<wchar_t>(0xD800 + (v >> 10));
    units[1] = static_cast<wchar_t>(0xDC00 + (v & 0x3FF));
    count = 2;
  } else {
    units[0] = static_cast<wchar_t>(c);
  }

  // The font a little lower than the cell, so that what rises above and
  // hangs below the line fits.
  const int font_px = std::max(static_cast<int>(std::round(static_cast<f32>(height_px) * 0.88f)), 8);

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = static_cast<LONG>(width_px);
  info.bmiHeader.biHeight = -static_cast<LONG>(height_px);
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;

  const HDC dc = CreateCompatibleDC(nullptr);
  if (dc == nullptr) return std::nullopt;
  void* bits_ptr = nullptr;
  const HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits_ptr, nullptr, 0);
  if (bmp == nullptr || bits_ptr == nullptr) {
    if (bmp != nullptr) DeleteObject(bmp);
    DeleteDC(dc);
    return std::nullopt;
  }
  const HGDIOBJ old_bmp = SelectObject(dc, bmp);
  const HFONT font =
      CreateFontW(-font_px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, face.c_str());
  if (font == nullptr) {
    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return std::nullopt;
  }
  const HGDIOBJ old_font = SelectObject(dc, font);

  const usize total = usize{width_px} * height_px;
  std::memset(bits_ptr, 0, total * 4);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, 0x00FF'FFFF);

  SIZE extent{};
  GetTextExtentPoint32W(dc, units, count, &extent);
  const int x = std::max(static_cast<int>((static_cast<LONG>(width_px) - extent.cx) / 2), 0);
  const int y = std::max(static_cast<int>((static_cast<LONG>(height_px) - extent.cy) / 2), 0);
  TextOutW(dc, x, y, units, count);
  GdiFlush();

  std::vector<u8> alpha;
  alpha.reserve(total);
  const u32* raw = static_cast<const u32*>(bits_ptr);
  for (usize i = 0; i < total; ++i) {
    const u32 pixel = raw[i];
    const u32 r = (pixel >> 16) & 0xFF, g = (pixel >> 8) & 0xFF, b = pixel & 0xFF;
    alpha.push_back(static_cast<u8>((r + 2 * g + b) / 4));
  }

  SelectObject(dc, old_font);
  DeleteObject(font);
  SelectObject(dc, old_bmp);
  DeleteObject(bmp);
  DeleteDC(dc);

  const std::lock_guard guard(g_cache_lock);
  cache().insert_or_assign(key, alpha);
  return alpha;
}

}  // namespace larp::gpu::overlay::detail
