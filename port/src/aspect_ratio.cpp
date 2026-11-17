// aspect_ratio.cpp - The game renders at the window's aspect ratio instead of
// a 16:9 picture letterboxed into it (ao2_aspect_ratio).
//
// The engine already handles back buffers other than 1280x720: its D3D init
// (sub_82D0C7F0) sets GScreenHeight = 720 and GScreenWidth = 720 x the display
// aspect clamped to 900..1280 (a 4:3 display gets 960x720), and the render
// targets, EDRAM budgets, resolves and viewports all follow GScreenWidth /
// GScreenHeight. The display aspect comes from XGetVideoMode, which is always
// 16:9 here, and only 900..1280 x 720 is possible that way.
//
// Instead, right before the init creates the device (Direct3D_CreateDevice,
// sub_82EB0838, its only caller) the size it was given is replaced: the
// present parameters' BackBufferWidth / BackBufferHeight and GScreenWidth /
// GScreenHeight, which the rest of the init and the engine read afterwards.
// Narrower than 16:9 keeps 720 lines (16:10 = 1152x720, 4:3 = 960x720),
// wider keeps 1280 columns (21:9 = 1280x544): the picture never has more
// pixels than 1280x720, so it still fits the EDRAM in the same number of
// predicated tiles.
//
// The predicated tiling rectangles assume 1280x720 regardless: a constant
// table of three D3DRECTs per tiling mode (4xAA 3 tiles, 2xAA 2 tiles, ...),
// 1280 wide, 256 / 384 / 720 lines per tile. The game takes the tiling
// surface size from the last rectangle of the mode. They are rebuilt for the
// new size, the same number of tiles with equal heights (32-line multiples).
//
// Field of view: the engine keeps the horizontal one, so 16:10 sees more
// above and below than 16:9, and wider than 16:9 sees less (no Hor+ here: the
// first game's hook was on FPerspectiveMatrix, which is inlined in this one).
//
// Menus: their 3D scenes (the Shell level) are laid out by the menu's
// Scaleform movie, made for 1280 x 720, and were seen through a view 1280
// wide over the 1152-wide picture at 16:10. The scene was squeezed sideways
// and UE3's ScreenPositionScaleBias (view size over buffer size) put
// screen-space reads of the scene depth 10% off, so the deferred shadow
// projection shadowed the wrong pixels (hard, angular shadows across the
// characters). See sub_82E38CB0 below.
//
// The size is decided once, when the game creates its device: "auto" follows
// the window's client area at that time (the monitor in fullscreen). The
// native renderer presents whatever size the game resolves, letterboxed only
// when the window's aspect differs.
#include "aspect_ratio.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_STRING(ao2_aspect_ratio, "auto", "GPU",
                      "Render aspect ratio: auto (the window's), or a ratio such as 16:9, 16:10, 21:9, 4:3, 1.6");

namespace
{
    constexpr uint32_t kScreenWidth = 0x837249B0;  // GScreenWidth
  constexpr uint32_t kScreenHeight = 0x837249B4; // GScreenHeight
  constexpr uint32_t kTileCounts = 0x8372495C;   // tiles per tiling mode
  constexpr uint32_t kTileRects = 0x82153AF8;    // D3DRECT[3] per tiling mode
  constexpr uint32_t kTilingModes = 5;
  constexpr uint32_t kRectsPerMode = 3;
  constexpr uint32_t kOriginalWidth = 1280, kOriginalHeight = 720;

  std::atomic<HWND> g_window{nullptr};
  std::atomic<uint32_t> g_width{kOriginalWidth}, g_height{kOriginalHeight};

  uint32_t LoadU32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }
  void StoreU32(uint8_t *base, uint32_t addr, uint32_t value)
  {
    value = std::byteswap(value);
    std::memcpy(base + addr, &value, 4);
  }

  // Window client area, else its monitor, else the primary monitor.
  double WindowAspect()
  {
    HWND hwnd = g_window.load();
    RECT r = {};
    if (hwnd && GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0 && !IsIconic(hwnd))
    {
      return double(r.right) / double(r.bottom);
    }
    MONITORINFO mi = {sizeof(mi)};
    HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)
                            : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (GetMonitorInfoW(monitor, &mi) && mi.rcMonitor.right > mi.rcMonitor.left &&
        mi.rcMonitor.bottom > mi.rcMonitor.top)
    {
      return double(mi.rcMonitor.right - mi.rcMonitor.left) / double(mi.rcMonitor.bottom - mi.rcMonitor.top);
    }
    return 16.0 / 9.0;
  }

  // "auto", "16:10", "16/10", "16x10" or "1.6"; 0 if not understood.
  double RequestedAspect()
  {
    std::string v = REXCVAR_GET(ao2_aspect_ratio);
    v.erase(std::remove_if(v.begin(), v.end(), [](unsigned char c) { return std::isspace(c); }), v.end());
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (v.empty() || v == "auto")
    {
      return WindowAspect();
    }
    const char *s = v.c_str();
    char *end = nullptr;
    double a = std::strtod(s, &end);
    if (end == s || !(a > 0.0))
    {
      return 0.0;
    }
    if (*end == 0)
    {
      return a;
    }
    if (*end != ':' && *end != '/' && *end != 'x')
    {
      return 0.0;
    }
    const char *second = end + 1;
    double b = std::strtod(second, &end);
    return end != second && *end == 0 && b > 0.0 ? a / b : 0.0;
  }

  uint32_t Round16(double x)
  {
    return uint32_t(std::lround(x / 16.0)) * 16u;
  }

  // Rebuilds the tiling rectangles for width x height; false (nothing written)
  // if the table is not the 1280x720 one this was written for.
  bool PatchTileRects(uint8_t *base, uint32_t width, uint32_t height)
  {
    uint32_t counts[kTilingModes];
    for (uint32_t m = 0; m < kTilingModes; ++m)
    {
      counts[m] = LoadU32(base, kTileCounts + m * 4);
      uint32_t last = kTileRects + (m * kRectsPerMode + counts[m] - 1) * 16;
      if (counts[m] < 1 || counts[m] > kRectsPerMode || LoadU32(base, last + 8) != kOriginalWidth ||
          LoadU32(base, last + 12) != kOriginalHeight)
      {
        return false;
      }
    }
    uint8_t *table = base + kTileRects;
    constexpr size_t kTableSize = kTilingModes * kRectsPerMode * 16;
    rex::memory::PageAccess old_access{};
    rex::memory::Protect(table, kTableSize, rex::memory::PageAccess::kReadWrite, &old_access);
    for (uint32_t m = 0; m < kTilingModes; ++m)
    {
      uint32_t rows = ((height + counts[m] - 1) / counts[m] + 31) & ~31u;
      for (uint32_t k = 0; k < counts[m]; ++k)
      {
        uint32_t rect = kTileRects + (m * kRectsPerMode + k) * 16;
        StoreU32(base, rect + 0, 0);
        StoreU32(base, rect + 4, k * rows);
        StoreU32(base, rect + 8, width);
        StoreU32(base, rect + 12, std::min(height, (k + 1) * rows));
      }
    }
    rex::memory::Protect(table, kTableSize, old_access, nullptr);
    return true;
  }

  // Called with the device about to be created: sets the back buffer size.
  void ApplyAspect(PPCContext &ctx, uint8_t *base)
  {
    double aspect = RequestedAspect();
    if (aspect <= 0.0)
    {
      REXLOG_WARN("ao2_aspect_ratio '{}' not understood: 16:9", REXCVAR_GET(ao2_aspect_ratio));
      return;
    }
    aspect = std::clamp(aspect, 1.0, 4.0);
    uint32_t width = kOriginalWidth, height = kOriginalHeight;
    if (aspect < 16.0 / 9.0)
    {
      width = Round16(kOriginalHeight * aspect);
    }
    else
    {
      height = Round16(kOriginalWidth / aspect);
    }
    if (width == kOriginalWidth && height == kOriginalHeight)
    {
      return;
    }
    // D3DPRESENT_PARAMETERS: BackBufferWidth, BackBufferHeight.
    uint32_t params = ctx.r7.u32;
    if (LoadU32(base, params) != kOriginalWidth || LoadU32(base, params + 4) != kOriginalHeight ||
        LoadU32(base, kScreenWidth) != kOriginalWidth || LoadU32(base, kScreenHeight) != kOriginalHeight)
    {
      REXLOG_WARN("aspect ratio: the device is not created at 1280x720, left as it is");
      return;
    }
    if (!PatchTileRects(base, width, height))
    {
      REXLOG_WARN("aspect ratio: unexpected tiling rectangles, rendering stays 1280x720");
      return;
    }
    StoreU32(base, params, width);
    StoreU32(base, params + 4, height);
    StoreU32(base, kScreenWidth, width);
    StoreU32(base, kScreenHeight, height);
    g_width = width;
    g_height = height;
    REXLOG_INFO("aspect ratio {:.4f}: rendering at {}x{}", aspect, width, height);
  }
} // namespace

namespace ao2::aspect
{
  void SetWindow(void *native_window_handle)
  {
    g_window = static_cast<HWND>(native_window_handle);
  }
  uint32_t GuestWidth()
  {
    return g_width;
  }
  uint32_t GuestHeight()
  {
    return g_height;
  }
} // namespace ao2::aspect

// Direct3D_CreateDevice(adapter, type, window, flags, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **).
extern "C" REX_FUNC(__imp__sub_82EB0838);
extern "C" REX_FUNC(sub_82EB0838)
{
  ApplyAspect(ctx, base);
  __imp__sub_82EB0838(ctx, base);
}

// A number from a Scaleform movie by its path (r3 = the movie's owner, r4 =
// the path, f1 = the number). The menus' 3D scenes are laid out by the movie:
// the view is (_root.screen.mRenderTargetSizeX + 0.5) / the frame's width
// times as wide as the frame (sub_82E40958 and three more), and the movies
// say 1280 x 720 at every size: at 16:10 a view 1280 wide over the 1152-wide
// picture. The size is the movie's stage scaled to the frame, as the movie
// itself is.
extern "C" REX_FUNC(__imp__sub_82E38CB0);
extern "C" REX_FUNC(sub_82E38CB0)
{
  constexpr uint32_t kRenderTargetSizeX = 0x8203CDC4, kRenderTargetSizeY = 0x8203CDA4;
  uint32_t path = ctx.r4.u32;
  __imp__sub_82E38CB0(ctx, base);
  uint32_t width = g_width, height = g_height;
  if (path == kRenderTargetSizeX && width != kOriginalWidth)
  {
    ctx.f1.f64 = float(ctx.f1.f64 * width / kOriginalWidth);
  }
  else if (path == kRenderTargetSizeY && height != kOriginalHeight)
  {
    ctx.f1.f64 = float(ctx.f1.f64 * height / kOriginalHeight);
  }
}
