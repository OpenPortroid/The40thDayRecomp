// aspect_ratio.cpp - Local render sizing and the online simulation viewport.
//
// The console's 1280x720 back buffer holds every supported viewport.
// The RHI viewport and native presentation use the local frame size.
// Online, the main FViewport exposes console dimensions to gameplay and
// temporarily exposes the local dimensions while the game builds the draw.
// Loading movies and Scaleform follow the local frame, including in co-op.
#include "aspect_ratio.h"
#include "mp_mode.h"

#include "coop.h"
#include "guest_call.h"
#include "menu_mouse.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_STRING(ao2_aspect_ratio, "auto", "GPU",
                      "Render aspect ratio: auto (the window's), or a ratio such as 16:10, 16:9 or 21:9");
REXCVAR_DEFINE_BOOL(ao2_aspect_live, true, "GPU",
                    "Update the render aspect while the game runs; otherwise keep the startup aspect");

namespace
{
  constexpr uint32_t kOriginalWidth = 1280, kOriginalHeight = 720;

  std::atomic<HWND> g_window{nullptr};
  std::atomic<uint32_t> g_width{kOriginalWidth}, g_height{kOriginalHeight};
  std::optional<double> g_startup_aspect; // game thread, set when live resizing is off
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

  // FViewport size, FXenonViewport dimensions, and FXenonViewport aspect.
  constexpr uint32_t kViewportFields[] = {120, 124, 140, 144, 1944};
  using ViewportFields = std::array<uint32_t, std::size(kViewportFields)>;

  ViewportFields Dimensions(uint32_t width, uint32_t height)
  {
    return {width, height, width, height, std::bit_cast<uint32_t>(float(width) / float(height))};
  }

  void WriteDimensions(uint8_t *base, uint32_t viewport, const ViewportFields &fields)
  {
    for (size_t i = 0; i < fields.size(); ++i)
      StoreU32(base, viewport + kViewportFields[i], fields[i]);
  }

  bool InOnlineSession(const uint8_t *base)
  {
    return ao2::coop::SessionPlayers(base) != 0;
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

  // The picture's size for the ratio asked for: narrower than 16:9 keeps 720
  // lines, wider keeps 1280 columns (never more pixels than 1280x720).
  void SizeFor(double aspect, uint32_t &width, uint32_t &height)
  {
    width = kOriginalWidth;
    height = kOriginalHeight;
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
  constexpr uint32_t kMovieScaleMode = 0x80;
  constexpr uint32_t kMovieNoScale = 0;
  constexpr uint32_t kSetViewportSlot = 80;
  constexpr char kAmmoMovie[] = "AO3InGameScreens.H02_Ammo";
  constexpr std::string_view kScopeMovie = "AO3InGameScreens.H10_SnipingScope";
  constexpr std::string_view kCrosshairMovie = "AO3InGameScreens.H06_Crosshair";

  bool SingleLocalView(const uint8_t *base)
  {
    const uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    return engine && LoadU32(base, engine + 824) == 1;
  }

  // The NoScale HUD's projected size is inversely proportional to GViewport.Scale.
  uint32_t AmmoViewportScale(uint32_t height)
  {
    return std::bit_cast<uint32_t>(float(kOriginalHeight) / height);
  }
  std::vector<uint64_t> g_old_sizes; // game thread: width << 32 | height
  uint32_t g_next_movie_look = 0;

  bool CenteredMovieAxis(uint32_t start, uint32_t size, uint32_t extent)
  {
    return size && extent && std::abs(2.0 * start + size - extent) <= 8;
  }

  bool FitScopeViewport(uint8_t *base, uint32_t desc, uint32_t copy, uint32_t width, uint32_t height)
  {
    const uint32_t w = LoadU32(base, desc), h = LoadU32(base, desc + 4);
    const uint32_t left = LoadU32(base, desc + 8), top = LoadU32(base, desc + 12);
    const uint32_t rw = LoadU32(base, desc + 16), rh = LoadU32(base, desc + 20);
    auto matches = [&](uint32_t x, uint32_t y)
    {
      return CenteredMovieAxis(left, rw, x) && CenteredMovieAxis(top, rh, y);
    };
    uint32_t source_w = w, source_h = h;
    if (matches(width, height))
    {
      source_w = width;
      source_h = height;
    }
    else if (!matches(w, h))
    {
      auto old = std::find_if(g_old_sizes.rbegin(), g_old_sizes.rend(), [&](uint64_t size)
      {
        return matches(uint32_t(size >> 32), uint32_t(size));
      });
      if (old == g_old_sizes.rend())
        return false;
      source_w = uint32_t(*old >> 32);
      source_h = uint32_t(*old);
    }
    if (w == width && h == height && source_w == width && source_h == height)
      return false;

    // Keep the scope's native margins when its rectangle outlives a resize.
    const uint32_t fitted_w = std::min(width, uint32_t(std::lround(double(rw) * width / source_w)));
    const uint32_t fitted_h = std::min(height, uint32_t(std::lround(double(rh) * height / source_h)));
    std::memcpy(base + copy, base + desc, 52);
    StoreU32(base, copy + 0, width);
    StoreU32(base, copy + 4, height);
    StoreU32(base, copy + 8, (width - fitted_w) / 2);
    StoreU32(base, copy + 12, (height - fitted_h) / 2);
    StoreU32(base, copy + 16, fitted_w);
    StoreU32(base, copy + 20, fitted_h);
    return true;
  }

  // Keep the complete 16:9 stage visible in noBorder mode on wide displays.
  uint32_t StageWidth(uint32_t width, uint32_t height)
  {
    return std::min<uint64_t>(width, (uint64_t(height) * 16 + 4) / 9);
  }

  constexpr std::string_view kMainMenuMovie = "AO3Screens.F01_MainMenu";

  uint32_t MenuHeight(uint32_t width, uint32_t height)
  {
    return std::min<uint64_t>(height, (uint64_t(width) * 9 + 8) / 16);
  }

  uint32_t AmmoViewportHeight(uint32_t height)
  {
    // Move the bottom-aligned counter to the height of the command wheel.
    return height - (height * 78 + 500) / 1000;
  }

  bool IsOversizedConsoleMovie(uint32_t width, uint32_t height, uint32_t left, uint32_t top,
                               uint32_t movie_width, uint32_t movie_height)
  {
    return width > 0 && width <= kOriginalWidth && height > 0 && height <= kOriginalHeight &&
           left == 0 && top == 0 &&
           (movie_width == width || movie_width == kOriginalWidth) &&
           (movie_height == height || movie_height == kOriginalHeight) &&
           (movie_width > width || movie_height > height);
  }

  void FitMovies(PPCContext &ctx, uint8_t *base, bool now)
  {
    if ((g_old_sizes.empty() && g_height == kOriginalHeight && g_width == kOriginalWidth) ||
        (!now && int32_t(GetTickCount() - g_next_movie_look) < 0))
    {
      return;
    }
    g_next_movie_look = GetTickCount() + 100;
    uint32_t width = g_width, height = g_height;
    uint32_t top = ao2::guest::ScratchStack(ctx);
    uint32_t desc = top + 256;
    for (const auto &movie : ao2::menumouse::MovieViews(base))
    {
      const uint32_t view = movie.address;
      uint32_t vp = view + kMovieViewport;
      if (movie.name == kScopeMovie && SingleLocalView(base))
      {
        if (FitScopeViewport(base, vp, desc, width, height))
        {
          uint32_t set = LoadU32(base, LoadU32(base, view) + kSetViewportSlot);
          ao2::guest::Call(ctx, base, set, top, view, desc);
        }
        continue;
      }
      uint32_t w = LoadU32(base, vp + 0), h = LoadU32(base, vp + 4);
      const uint32_t left = LoadU32(base, vp + 8), movie_w = LoadU32(base, vp + 16);
      const uint32_t movie_top = LoadU32(base, vp + 12), movie_h = LoadU32(base, vp + 20);
      // The lens mask and crosshair use the same rectangle as the scene.
      const bool scene_overlay = movie.name == kScopeMovie || movie.name == kCrosshairMovie;
      const uint32_t target_w = scene_overlay ? width : StageWidth(width, height);
      const uint32_t target_left = (width - target_w) / 2;
      const bool ammo = movie.name == kAmmoMovie && LoadU32(base, view + kMovieScaleMode) == kMovieNoScale;
      const bool main_menu = movie.name == kMainMenuMovie;
      const uint32_t target_h = main_menu ? MenuHeight(width, height)
                                         : ammo && target_w < width ? AmmoViewportHeight(height) : height;
      const uint32_t target_top = main_menu ? (height - target_h) / 2 : 0;
      const bool current = w == width && h == height;
      if (current && left == target_left && movie_w == target_w && movie_top == target_top && movie_h == target_h)
        continue;
      const uint64_t size = uint64_t(w) << 32 | h;
      if (!current && size != (uint64_t(kOriginalWidth) << 32 | kOriginalHeight) &&
          std::find(g_old_sizes.begin(), g_old_sizes.end(), size) == g_old_sizes.end())
        continue;
      // The HUD may submit console extents even after the buffer shrinks.
      const bool full_screen = movie_top == 0 && movie_h == h &&
                               ((left == 0 && movie_w == w) ||
                                (movie_w == StageWidth(w, h) && left == (w - movie_w) / 2));
      const bool fitted_ammo = ammo && movie_top == 0 && movie_w < w && movie_w == StageWidth(w, h) &&
                               left == (w - movie_w) / 2 && movie_h == AmmoViewportHeight(h);
      const bool fitted_menu = main_menu && left == 0 && movie_w == w &&
                               movie_h == MenuHeight(w, h) && movie_top == (h - movie_h) / 2;
      if (!full_screen && !fitted_menu && !fitted_ammo && !IsOversizedConsoleMovie(w, h, left, movie_top, movie_w, movie_h))
        continue;
      std::memcpy(base + desc, base + vp, 52);
      StoreU32(base, desc + 0, width);
      StoreU32(base, desc + 4, height);
      StoreU32(base, desc + 8, target_left);
      StoreU32(base, desc + 12, target_top);
      StoreU32(base, desc + 16, target_w);
      StoreU32(base, desc + 20, target_h);
      if (ammo)
        StoreU32(base, desc + 40, AmmoViewportScale(height));
      uint32_t set = LoadU32(base, LoadU32(base, view) + kSetViewportSlot);
      ao2::guest::Call(ctx, base, set, top, view, desc);
      REXLOG_INFO("aspect ratio: movie {:08X} viewport {}x{} -> {}x{}", view, w, h, width, height);
    }
  }
  bool ResizeRenderViewport(PPCContext &ctx, uint8_t *base, uint32_t viewport, uint32_t width, uint32_t height)
  {
    // The RHI viewport has its own size (+4/+8, set by sub_82D0A668).
    // The FViewport can already contain the simulation dimensions here.
    const uint32_t rhi = LoadU32(base, viewport + 116);
    if (width == g_width && height == g_height &&
        (!rhi || (LoadU32(base, rhi + 4) == width && LoadU32(base, rhi + 8) == height)))
      return false;

    ao2::guest::Call(ctx, base, kUpdateViewportRHI, ao2::guest::ScratchStack(ctx), viewport + 4, 0, width, height, 1);
    uint64_t old = uint64_t(g_width.load()) << 32 | g_height.load();
    if (std::find(g_old_sizes.begin(), g_old_sizes.end(), old) == g_old_sizes.end())
      g_old_sizes.push_back(old);
    g_width = width;
    g_height = height;
    REXLOG_INFO("aspect ratio: render viewport {:08X} now {}x{}", viewport, width, height);
    return true;
  }

  // The SDK may derive the guest mode from the launcher window size.
  // Keep both guest video APIs at the console size before D3D allocates
  // surfaces, while letting the renderer and window use the host settings.
  void QueryConsoleVideoMode(uint8_t *base, uint32_t address)
  {
    rex::system::X_VIDEO_MODE mode{};
    rex::kernel::xboxkrnl::VdQueryVideoMode(&mode);
    mode.display_width = kOriginalWidth;
    mode.display_height = kOriginalHeight;
    mode.is_widescreen = 1;
    mode.is_hi_def = 1;
    std::memcpy(base + address, &mode, sizeof(mode));
  }
} // namespace

namespace ao2::aspect
{
  void UpdateSimulationViewport(uint8_t *base)
  {
    const uint32_t viewport = GameViewport(base);
    if (!viewport)
      return;

    const bool online = InOnlineSession(base);
    const uint32_t width = online ? kOriginalWidth : g_width.load();
    const uint32_t height = online ? kOriginalHeight : g_height.load();
    const auto fields = Dimensions(width, height);
    for (size_t i = 0; i < fields.size(); ++i)
    {
      const uint32_t address = viewport + kViewportFields[i];
      if (LoadU32(base, address) != fields[i])
        StoreU32(base, address, fields[i]);
    }
  }

  void Tick(PPCContext &ctx, uint8_t *base)
  {
    const uint32_t viewport = GameViewport(base);
    if (!viewport)
      return;

    uint32_t width, height;
    SizeFor(g_startup_aspect ? *g_startup_aspect : RequestedAspect(), width, height);
    const bool resized = ResizeRenderViewport(ctx, base, viewport, width, height);
    UpdateSimulationViewport(base);
    FitMovies(ctx, base, resized);
  }

  ScopedViewport::ScopedViewport(uint8_t *base, ViewportUse use) : base_(base)
  {
    if (!InOnlineSession(base))
      return;
    const uint32_t viewport = GameViewport(base);
    if (!viewport)
      return;

    const uint32_t width = g_width, height = g_height;
    const auto fields = use == ViewportUse::Render ? Dimensions(width, height)
                                                  : Dimensions(kOriginalWidth, kOriginalHeight);
    for (size_t i = 0; i < saved_.size(); ++i)
    {
      const uint32_t address = viewport + kViewportFields[i];
      saved_[i] = LoadU32(base, address);
      if (saved_[i] != fields[i])
      {
        StoreU32(base, address, fields[i]);
        viewport_ = viewport;
      }
    }
  }

  ScopedViewport::~ScopedViewport()
  {
    if (viewport_ && GameViewport(base_) == viewport_)
      WriteDimensions(base_, viewport_, saved_);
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

extern "C" REX_FUNC(__imp__XGetVideoMode)
{
  QueryConsoleVideoMode(base, ctx.r3.u32);
}

extern "C" REX_FUNC(__imp__VdQueryVideoMode)
{
  QueryConsoleVideoMode(base, ctx.r3.u32);
}

// The viewport draw can update the game camera and create its view target.
// Run those operations with the simulation dimensions even during a draw.
extern "C" REX_FUNC(__imp__sub_824144C8);
extern "C" REX_FUNC(sub_824144C8)
{
  ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Simulation);
  __imp__sub_824144C8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_824144D8);
extern "C" REX_FUNC(sub_824144D8)
{
  ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Simulation);
  __imp__sub_824144D8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_828FD4B8);
extern "C" REX_FUNC(sub_828FD4B8)
{
  ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Simulation);
  __imp__sub_828FD4B8(ctx, base);
}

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
// movies calculate their safe margins from 1280x720. Map those margins to
// the local frame before fitting the horizontal extent to the menu stage.
extern "C" REX_FUNC(__imp__sub_8320ED58);
extern "C" REX_FUNC(sub_8320ED58)
{
  if (ctx.lr != 0x82E38C1C)
  {
    __imp__sub_8320ED58(ctx, base);
    return;
  }
  const uint32_t desc = ctx.r4.u32;
  const uint32_t w = LoadU32(base, desc), h = LoadU32(base, desc + 4);
  const uint32_t left = LoadU32(base, desc + 8), top = LoadU32(base, desc + 12);
  const uint32_t rw = LoadU32(base, desc + 16), rh = LoadU32(base, desc + 20);
  const uint32_t width = g_width, height = g_height;
  const uint32_t stage = StageWidth(width, height);
  // Fitted full-screen stages have top=0. Ignore split-screen and any
  // independently positioned movie: both safe margins must be symmetric.
  const uint32_t source_w = CenteredMovieAxis(left, rw, w) ? w : kOriginalWidth;
  const uint32_t source_h = CenteredMovieAxis(top, rh, h) ? h : kOriginalHeight;
  const bool title_safe = left && top && (stage != source_w || height != source_h || w != width || h != height) &&
                          CenteredMovieAxis(left, rw, source_w) && CenteredMovieAxis(top, rh, source_h);
  const bool local_buffer = w == width && h == height;
  const bool console_buffer = w == kOriginalWidth && h == kOriginalHeight;
  const bool full_screen = local_buffer && IsOversizedConsoleMovie(w, h, left, top, rw, rh);
  // FGFxMovie's viewport setter keeps the owning GFxMovie in r31 at this call.
  const bool scope = SingleLocalView(base) &&
                     ao2::menumouse::MovieNamed(base, ctx.r31.u32, kScopeMovie);
  if (scope)
  {
    const uint32_t copy = ctx.r1.u32 - 64;
    if (FitScopeViewport(base, desc, copy, width, height))
    {
      ctx.r1.u32 -= 128;
      ctx.r4.u32 = copy;
      __imp__sub_8320ED58(ctx, base);
      ctx.r1.u32 += 128;
      return;
    }
    __imp__sub_8320ED58(ctx, base);
    return;
  }
  const bool narrow_main = MenuHeight(width, height) < height &&
                           ao2::menumouse::MovieNamed(base, ctx.r31.u32, kMainMenuMovie);
  const bool menu_stage = (stage < width || narrow_main) && (local_buffer || console_buffer) &&
                          ((left == 0 && top == 0 && rw == w && rh == h) || full_screen) &&
                          ao2::menumouse::IsMenuMovie(base, ctx.r31.u32);
  // Fit the ammo movie into the centered stage so it stays in view.
  const bool ammo = stage < width && (local_buffer || console_buffer) &&
                    rw >= w * 3 / 4 && rh >= h * 3 / 4 &&
                    ao2::menumouse::MovieNamed(base, ctx.r31.u32, kAmmoMovie);
  if (menu_stage || ammo || (title_safe && (local_buffer || console_buffer)) || full_screen)
  {
    const uint32_t copy = ctx.r1.u32 - 64;
    std::memcpy(base + copy, base + desc, 52);
    StoreU32(base, copy + 0, width);
    StoreU32(base, copy + 4, height);
    if (menu_stage)
    {
      const uint32_t menu_h = narrow_main ? MenuHeight(width, height) : height;
      StoreU32(base, copy + 8, (width - stage) / 2);
      StoreU32(base, copy + 12, (height - menu_h) / 2);
      StoreU32(base, copy + 16, stage);
      StoreU32(base, copy + 20, menu_h);
    }
    else if (ammo)
    {
      StoreU32(base, copy + 8, (width - stage) / 2);
      StoreU32(base, copy + 12, 0);
      StoreU32(base, copy + 16, stage);
      const bool no_scale = LoadU32(base, ctx.r3.u32 + kMovieScaleMode) == kMovieNoScale;
      StoreU32(base, copy + 20, no_scale ? AmmoViewportHeight(height) : height);
      if (no_scale)
        StoreU32(base, copy + 40, AmmoViewportScale(height));
    }
    else if (full_screen)
    {
      StoreU32(base, copy + 16, w);
      StoreU32(base, copy + 20, h);
    }
    else
    {
      const uint32_t fitted = uint32_t(std::lround(double(rw) * stage / source_w));
      StoreU32(base, copy + 8, (width - fitted) / 2);
      StoreU32(base, copy + 16, fitted);
      const float scale = std::bit_cast<float>(LoadU32(base, desc + 40));
      StoreU32(base, copy + 40, std::bit_cast<uint32_t>(scale * width / stage));
      if (source_h != height)
      {
        StoreU32(base, copy + 12, uint32_t(std::lround(double(top) * height / source_h)));
        StoreU32(base, copy + 20, uint32_t(std::lround(double(rh) * height / source_h)));
      }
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
  if (!t_client_create && ctx.r7.u32 == kOriginalWidth && ctx.r8.u32 == kOriginalHeight &&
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

// The loading and failure screens reuse a movie viewport across launches.
// Refresh it before playback, including when switching back to 16:9.
extern "C" REX_FUNC(__imp__sub_82BE69F8);
extern "C" REX_FUNC(sub_82BE69F8)
{
  const uint32_t movie = ctx.r3.u32;
  __imp__sub_82BE69F8(ctx, base);
  const uint32_t view = LoadU32(base, movie + 8); // FViewport subobject
  if (!view || LoadU32(base, view) != kViewportVtable)
  {
    return;
  }
  const uint32_t width = g_width, height = g_height;
  if (LoadU32(base, view + 116) != width || LoadU32(base, view + 120) != height)
  {
    ao2::guest::Call(ctx, base, kUpdateViewportRHI, ao2::guest::ScratchStack(ctx), view, 0, width, height, 1);
    StoreU32(base, view + 136, width);
    StoreU32(base, view + 140, height);
    StoreU32(base, view + 1940, std::bit_cast<uint32_t>(float(width) / float(height)));
  }
}

// Direct3D_CreateDevice(adapter, type, window, flags, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **).
extern "C" REX_FUNC(__imp__sub_82EB0838);
extern "C" REX_FUNC(sub_82EB0838)
{
  const double aspect = RequestedAspect();
  if (aspect <= 0.0)
  {
    REXLOG_WARN("ao2_aspect_ratio '{}' not understood: 16:9", REXCVAR_GET(ao2_aspect_ratio));
  }
  g_startup_aspect = REXCVAR_GET(ao2_aspect_live) ? std::nullopt : std::optional{aspect};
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

#if AO40_HAS_MP
// TU3 MP FXenonViewport takes width and height in r6/r7. Both the client
// (82F950F8) and the loading movie (8304F1A4) use this constructor.
// Choose once so already-open Scaleform movies keep their original viewport.
extern "C" REX_FUNC(__imp__mp_sub_82F943E0);
extern "C" REX_FUNC(mp_sub_82F943E0)
{
  const auto viewport = ctx.r3.u32;
  const bool full = viewport && ctx.r6.u32 == kOriginalWidth && ctx.r7.u32 == kOriginalHeight &&
                    (ctx.lr == 0x82F950F8 || ctx.lr == 0x8304F1A4);
  if (full)
  {
    static const auto size = [] {
      uint32_t width, height;
      SizeFor(RequestedAspect(), width, height);
      g_width = width;
      g_height = height;
      REXLOG_INFO("Versus viewport {}x{}", width, height);
      return Dimensions(width, height);
    }();
    ctx.r6.u64 = size[0];
    ctx.r7.u64 = size[1];
  }
  __imp__mp_sub_82F943E0(ctx, base);
  if (full)
    StoreU32(base, viewport + 1944, std::bit_cast<uint32_t>(float(g_width.load()) / float(g_height.load())));
}
#endif
