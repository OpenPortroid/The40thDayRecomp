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
// above and below than 16:9. WidenFov in interp_camera.cpp preserves the
// vertical gameplay field of view when the viewport is wider than 16:9.
//
// Menus: their 3D scenes (the Shell level) are laid out by the menu's
// Scaleform movie, made for 1280 x 720, and were seen through a view 1280
// wide over the 1152-wide picture at 16:10. The scene was squeezed sideways
// and UE3's ScreenPositionScaleBias (view size over buffer size) put
// screen-space reads of the scene depth 10% off, so the deferred shadow
// projection shadowed the wrong pixels (hard, angular shadows across the
// characters). See sub_82E38CB0 below.
//
// Live (ao2_aspect_live, the default): the ratio changes while the game runs
// (the options' display page, F1, "auto" following the window as it is
// resized). Writing GScreenWidth / GScreenHeight later does not do: the
// surfaces made at init keep their pitch, and the scene came out sheared. So
// the device and every buffer stay 1280x720 (the largest picture of every
// ratio: 16:10 is 1152x720, 21:9 1280x544) and only the game's viewport is
// resized, the engine's own way (FViewport::UpdateViewportRHI, as a window's
// on the PC): the views, the canvas and the HUD take its size and draw the top
// left of the buffers, as a split-screen half does. The native renderer
// presents that part (GuestWidth x GuestHeight). The loading movies' viewports
// (the movie player's own) are made at the live size, and the menus' GFx
// viewports, set once when a screen opens, are given the new size (FitMovies).
//
// Not live: the size is decided once, when the game creates its device:
// "auto" follows the window's client area at that time (the monitor in
// fullscreen). The native renderer presents whatever size the game resolves,
// letterboxed only when the window's aspect differs.
#include "aspect_ratio.h"

#include "guest_call.h"
#include "menu_mouse.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_STRING(ao2_aspect_ratio, "auto", "GPU",
                      "Render aspect ratio: auto (the window's), or a ratio such as 16:10, 16:9 or 21:9");
REXCVAR_DEFINE_BOOL(ao2_aspect_live, true, "GPU",
                    "The aspect ratio changes while the game runs: the device is made 1280x720 and the game draws "
                    "the part of it the ratio takes");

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
  std::atomic<bool> g_live{false}; // the device was made 1280x720 for live changes
  // The game's viewport: an FXenonViewport (1948 bytes, its constructor
  // sub_82D036D8) made by the client's CreateViewport (sub_82D03918, a
  // vtable slot) once at start: its FViewport is at +4 (+116 SizeX, +120
  // SizeY); +140 / +144 the size it was made with, +1944 its aspect (float).
  // The movie player makes viewports of its own (sub_82BE69F8, for the
  // loading movies, made and freed with them): not those.
  constexpr uint32_t kXenonViewportVtable = 0x82153440; // FXenonViewport
  constexpr uint32_t kViewportVtable = 0x821533E8;      // its FViewport
  constexpr uint32_t kUpdateViewportRHI = 0x829177E0; // FViewport::UpdateViewportRHI(bDestroyed, SizeX, SizeY, bFullscreen)
  std::atomic<uint32_t> g_game_viewport{0};
  thread_local bool t_client_create = false; // in the client's CreateViewport

  // The game's FXenonViewport, 0 if none (or no longer one).
  uint32_t GameViewport(const uint8_t *base)
  {
    uint32_t v = g_game_viewport.load();
    if (!v || ao2::guest::LoadU32(base, v) != kXenonViewportVtable ||
        ao2::guest::LoadU32(base, v + 4) != kViewportVtable)
    {
      return 0;
    }
    return v;
  }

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

  // "auto", "21:9", "21/9", "21x9" or "2.0"; 0 if not understood.
  double RequestedAspect()
  {
    std::string v = REXCVAR_GET(ao2_aspect_ratio);
    v.erase(std::remove_if(v.begin(), v.end(), [](unsigned char c) { return std::isspace(c); }), v.end());
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    // Older settings files can still contain one of the removed menu presets.
    if (v.empty() || v == "auto" || v == "5:4" || v == "4:3" || v == "3:2" || v == "2:1" || v == "32:9")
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

  // The picture's size for the ratio asked for: narrower than 16:9 keeps 720
  // lines, wider keeps 1280 columns (never more pixels than 1280x720).
  void SizeFor(uint32_t &width, uint32_t &height)
  {
    width = kOriginalWidth;
    height = kOriginalHeight;
    double aspect = RequestedAspect();
    if (aspect <= 0.0)
    {
      return;
    }
    aspect = std::clamp(aspect, 1.0, 4.0);
    if (aspect < 16.0 / 9.0)
    {
      width = Round16(kOriginalHeight * aspect);
    }
    else
    {
      height = Round16(kOriginalWidth / aspect);
    }
  }

  // Called with the device about to be created: sets the back buffer size.
  void ApplyAspect(PPCContext &ctx, uint8_t *base)
  {
    if (RequestedAspect() <= 0.0)
    {
      REXLOG_WARN("ao2_aspect_ratio '{}' not understood: 16:9", REXCVAR_GET(ao2_aspect_ratio));
    }
    if (REXCVAR_GET(ao2_aspect_live))
    {
      // Made at 1280x720, the largest picture of every ratio: the render
      // targets hold any of them, and the size is set each frame (Tick).
      g_live = true;
      REXLOG_INFO("aspect ratio: live, the device at 1280x720");
      return;
    }
    uint32_t width, height;
    SizeFor(width, height);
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
    REXLOG_INFO("aspect ratio: rendering at {}x{}", width, height);
  }
  // The movies' GFx viewports. A screen (the menus, the pause menu) sets its
  // viewport once, when it opens, to the whole frame: left as it was, an open
  // menu kept the old size (drawn at the old frame, cut or short of the new
  // one). A movie whose viewport is the whole frame of a size the viewport
  // had before gets the size it has now, through GFxMovieView::SetViewport.
  // Looked at a few times a second, not only at the change: a screen opened
  // in the same frame (B on the display page puts the old ratio back while
  // the screen goes back to the options) is not in the movie list yet. The
  // HUD's movies, placed by the script every frame, are not whole-frame.
  // GFxMovieRoot: +0x38 its GViewport (52 bytes: BufferWidth, BufferHeight,
  // Left, Top, Width, Height, the scissor rectangle, Scale, AspectRatio,
  // Flags), vtable +80 SetViewport(const GViewport &) (sub_8320ED58: copies
  // it and lays the stage out again, Stage.onResize).
  constexpr uint32_t kMovieViewport = 0x38;
  constexpr uint32_t kSetViewportSlot = 80;
  std::vector<uint64_t> g_old_sizes; // game thread: width << 32 | height
  uint32_t g_next_movie_look = 0;

  // Keep the complete 16:9 stage visible in noBorder mode on wide displays.
  uint32_t StageWidth(uint32_t width, uint32_t height)
  {
    return std::min<uint64_t>(width, (uint64_t(height) * 16 + 4) / 9);
  }

  void FitMovies(PPCContext &ctx, uint8_t *base, bool now)
  {
    if ((g_old_sizes.empty() && g_height == kOriginalHeight) || (!now && int32_t(GetTickCount() - g_next_movie_look) < 0))
    {
      return;
    }
    g_next_movie_look = GetTickCount() + 100;
    uint32_t width = g_width, height = g_height;
    uint32_t top = ao2::guest::ScratchStack(ctx);
    uint32_t desc = top + 256;
    for (uint32_t view : ao2::menumouse::MovieViews(base))
    {
      uint32_t vp = view + kMovieViewport;
      uint32_t w = LoadU32(base, vp + 0), h = LoadU32(base, vp + 4);
      const uint32_t left = LoadU32(base, vp + 8), movie_w = LoadU32(base, vp + 16);
      const uint32_t target_w = StageWidth(width, height), target_left = (width - target_w) / 2;
      const bool current = w == width && h == height;
      if (current && left == target_left && movie_w == target_w)
        continue;
      const uint64_t size = uint64_t(w) << 32 | h;
      if (!current && size != (uint64_t(kOriginalWidth) << 32 | kOriginalHeight) &&
          std::find(g_old_sizes.begin(), g_old_sizes.end(), size) == g_old_sizes.end())
        continue;
      // Only a full-screen movie or its previously fitted rectangle.
      if (LoadU32(base, vp + 12) || LoadU32(base, vp + 20) != h ||
          !((left == 0 && movie_w == w) || (movie_w == StageWidth(w, h) && left == (w - movie_w) / 2)))
        continue;
      std::memcpy(base + desc, base + vp, 52);
      StoreU32(base, desc + 0, width);
      StoreU32(base, desc + 4, height);
      StoreU32(base, desc + 8, target_left);
      StoreU32(base, desc + 16, target_w);
      StoreU32(base, desc + 20, height);
      uint32_t set = LoadU32(base, LoadU32(base, view) + kSetViewportSlot);
      ao2::guest::Call(ctx, base, set, top, view, desc);
      REXLOG_INFO("aspect ratio: movie {:08X} viewport {}x{} -> {}x{}", view, w, h, width, height);
    }
  }
} // namespace

namespace ao2::aspect
{
  void Tick(PPCContext &ctx, uint8_t *base)
  {
    uint32_t viewport = g_live ? GameViewport(base) : 0;
    if (!viewport)
    {
      if (!g_live && g_height < kOriginalHeight)
        FitMovies(ctx, base, false);
      return;
    }
    uint32_t width, height;
    SizeFor(width, height);
    if (width == g_width && height == g_height && LoadU32(base, viewport + 4 + 116) == width &&
        LoadU32(base, viewport + 4 + 120) == height)
    {
      FitMovies(ctx, base, false);
      return;
    }
    // The engine's own resize (as a window's on the PC): the views and the
    // canvas take the viewport's size; the buffers stay 1280x720.
    ao2::guest::Call(ctx, base, kUpdateViewportRHI, ao2::guest::ScratchStack(ctx), viewport + 4, 0, width, height, 1);
    StoreU32(base, viewport + 140, width);
    StoreU32(base, viewport + 144, height);
    StoreU32(base, viewport + 1944, std::bit_cast<uint32_t>(float(width) / float(height)));
    uint64_t old = uint64_t(g_width.load()) << 32 | g_height.load();
    if (std::find(g_old_sizes.begin(), g_old_sizes.end(), old) == g_old_sizes.end())
    {
      g_old_sizes.push_back(old);
    }
    g_width = width;
    g_height = height;
    REXLOG_INFO("aspect ratio: viewport {:08X} now {}x{}", viewport, width, height);
    FitMovies(ctx, base, true);
  }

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

// TCHUD draws these screen-space items directly on UCanvas in guest pixels.
// Apply a relative FCanvas transform so each item's textures and text share
// one scale. The player's existing transform still supplies the split offset.
namespace
{
  using HudDraw = void (*)(PPCContext &, uint8_t *);
  void DrawHudItem(PPCContext &ctx, uint8_t *base, HudDraw draw, float anchor_x, float anchor_y)
  {
    const uint32_t width = g_width, height = g_height;
    if (uint64_t(width) * 9 <= uint64_t(height) * 16 || ctx.lr != 0x82DA600C)
    {
      draw(ctx, base);
      return;
    }
    const uint32_t canvas = ctx.r4.u32;
    const uint32_t native = LoadU32(base, canvas + 116);
    const float w = float(LoadU32(base, canvas + 108)), h = float(LoadU32(base, canvas + 112));
    const float scale = float(height) * 16 / (float(width) * 9);
    const float matrix[16] = {scale, 0, 0, 0, 0, scale, 0, 0, 0, 0, 1, 0,
                              w * anchor_x * (1 - scale), h * anchor_y * (1 - scale), 0, 1};
    const uint32_t stack = ao2::guest::ScratchStack(ctx), transform = stack + 256;
    for (unsigned i = 0; i < 16; ++i)
      StoreU32(base, transform + 4 * i, std::bit_cast<uint32_t>(matrix[i]));
    ao2::guest::Call(ctx, base, 0x82916720, stack, native, transform); // PushRelativeTransform
    draw(ctx, base);
    ao2::guest::Call(ctx, base, 0x82923180, stack, native); // PopTransform
  }
}

extern "C" REX_FUNC(__imp__sub_824808F0);
extern "C" REX_FUNC(sub_824808F0) // command wheel
{
  DrawHudItem(ctx, base, __imp__sub_824808F0, 1, 1);
}

extern "C" REX_FUNC(__imp__sub_8246E960);
extern "C" REX_FUNC(sub_8246E960) // aggro meter
{
  DrawHudItem(ctx, base, __imp__sub_8246E960, 0.5f, 0);
}

extern "C" REX_FUNC(__imp__sub_8247F5B0);
extern "C" REX_FUNC(sub_8247F5B0) // partner interaction prompt
{
  DrawHudItem(ctx, base, __imp__sub_8247F5B0, 0.5f, 1);
}

// Gameplay places its HUD into a centered title-safe rectangle. Some HUD
// movies calculate both axes from 1280x720, others already use the live
// height. Fit their horizontal extent to the same stage as the menus.
extern "C" REX_FUNC(__imp__sub_8320ED58);
extern "C" REX_FUNC(sub_8320ED58)
{
  const uint32_t desc = ctx.r4.u32;
  const uint32_t w = LoadU32(base, desc), h = LoadU32(base, desc + 4);
  const uint32_t left = LoadU32(base, desc + 8), top = LoadU32(base, desc + 12);
  const uint32_t rw = LoadU32(base, desc + 16), rh = LoadU32(base, desc + 20);
  const uint32_t stage = StageWidth(w, h);
  // Fitted full-screen stages have top=0. Ignore split-screen and any
  // independently positioned movie: both safe margins must be symmetric.
  auto centered = [](uint32_t start, uint32_t size, uint32_t extent)
  {
    return std::abs(2.0 * start + size - extent) <= 8;
  };
  if (ctx.lr == 0x82E38C1C && w == g_width && h == g_height && stage < w && left && top &&
      centered(left, rw, w) && (centered(top, rh, h) || centered(top, rh, kOriginalHeight)))
  {
    const uint32_t copy = ctx.r1.u32 - 64;
    std::memcpy(base + copy, base + desc, 52);
    const uint32_t fitted = uint32_t(std::lround(double(rw) * stage / w));
    StoreU32(base, copy + 8, (w - fitted) / 2);
    StoreU32(base, copy + 16, fitted);
    const float scale = std::bit_cast<float>(LoadU32(base, desc + 40));
    StoreU32(base, copy + 40, std::bit_cast<uint32_t>(scale * w / stage));
    if (centered(top, rh, kOriginalHeight))
    {
      StoreU32(base, copy + 12, uint32_t(std::lround(double(top) * h / kOriginalHeight)));
      StoreU32(base, copy + 20, uint32_t(std::lround(double(rh) * h / kOriginalHeight)));
    }
    ctx.r1.u32 -= 128;
    ctx.r4.u32 = copy;
    __imp__sub_8320ED58(ctx, base);
    ctx.r1.u32 += 128;
    return;
  }
  __imp__sub_8320ED58(ctx, base);
}

// The client's CreateViewport: the viewport it makes is the game's.
extern "C" REX_FUNC(__imp__sub_82D03918);
extern "C" REX_FUNC(sub_82D03918)
{
  t_client_create = true;
  __imp__sub_82D03918(ctx, base);
  t_client_create = false;
}

// FXenonViewport's constructor (r3 = it, r7 / r8 = its size). The movie
// player's (the loading screens) are made at the live size: made at
// GScreenWidth x GScreenHeight (1280x720) they were cut to the picture's part.
extern "C" REX_FUNC(__imp__sub_82D036D8);
extern "C" REX_FUNC(sub_82D036D8)
{
  uint32_t viewport = ctx.r3.u32;
  bool resized = false;
  if (!t_client_create && g_live && ctx.r7.u32 == kOriginalWidth && ctx.r8.u32 == kOriginalHeight &&
      (g_width != kOriginalWidth || g_height != kOriginalHeight))
  {
    ctx.r7.u64 = g_width;
    ctx.r8.u64 = g_height;
    resized = true;
  }
  __imp__sub_82D036D8(ctx, base);
  if (resized)
  {
    StoreU32(base, viewport + 1944, std::bit_cast<uint32_t>(float(g_width) / float(g_height)));
  }
  if (t_client_create)
  {
    g_game_viewport = viewport;
    REXLOG_INFO("aspect ratio: the game's viewport {:08X}", viewport);
  }
}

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
