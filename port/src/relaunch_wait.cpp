#include "mp_launch.h"
#include "game_language.h"
#include <string_view>
#include "gpu/native/native_graphics_system.h"
#include <algorithm>
#include <atomic>
#include <thread>

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <rex/filesystem.h>
#include <vector>
#include <gdiplus.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <cstdlib>

REXCVAR_DEFINE_INT32(ao2_relaunch_wait_pid, 0, "Debug",
                     "Internal: the process this one was started by when the game started itself again (it waits "
                     "for that one to end first)");

namespace ao2::mp
{
  std::wstring TransitionEvent(unsigned long pid)
  {
    return L"Local\\Ao40Transition_" + std::to_wstring(pid);
  }

  static std::atomic<bool> covering{}, menu_ready{};
  bool TransitionVisible() { return covering.load(); }
  static ULONGLONG incoming_start = 0;
  void MenuReady()
  {
    if (incoming_start && !menu_ready.load(std::memory_order_relaxed) && !menu_ready.exchange(true))
      REXLOG_INFO("mp_launch: menu detected {} ms after process wait began", GetTickCount64() - incoming_start);
  }

  // Both splash screens use linear 720p BC1 textures. WIC decodes it
  // before the new renderer exists, without bundling game data in the port.
  static bool DrawSplash(HDC dc, int w, int h, const std::filesystem::path &path)
  {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width{}, height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        width != 1280 || height != 720 || FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom)))
      return false;
    std::vector<BYTE> pixels(width * height * 4);
    if (FAILED(converter->CopyPixels(nullptr, width * 4, UINT(pixels.size()), pixels.data())))
      return false;
    Gdiplus::Bitmap art(width, height, width * 4, PixelFormat32bppRGB, pixels.data());
    Gdiplus::Graphics canvas(dc);
    float scale = std::max(float(w) / width, float(h) / height);
    float sw = width * scale, sh = height * scale;
    canvas.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    if (canvas.DrawImage(&art, (w - sw) / 2, (h - sh) * 0.12f, sw, sh) != Gdiplus::Ok)
      return false;
    Gdiplus::LinearGradientBrush shade(Gdiplus::Point(0, h / 2), Gdiplus::Point(0, h),
        Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(210, 0, 0, 0));
    shade.SetWrapMode(Gdiplus::WrapModeTileFlipY);
    canvas.FillRectangle(&shade, 0, h / 2 + 1, w, h - h / 2 - 1);
    return true;
  }

  static void DrawBackdrop(HDC dc, int w, int h, int center, bool versus, const wchar_t *title,
                           const std::filesystem::path &root)
  {
    RECT area{0, 0, w, h};
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(com))
    {
      if (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok)
      {
        // MP ships the same DDS with a .bmp extension.
        const auto dds = versus ? "VsSplash.DDS" : "CmpnSplash.DDS";
        const auto bmp = versus ? "VsSplash.bmp" : "CmpnSplash.bmp";
        if (!DrawSplash(dc, w, h, root / "AO3Game/Splash/Xbox360" / dds) &&
            !DrawSplash(dc, w, h, root / "AO3MPGame/Splash/Xbox360" / bmp))
          REXLOG_WARN("mp_launch: unable to decode transition splash");
        Gdiplus::GdiplusShutdown(token);
      }
      CoUninitialize();
    }
    HFONT font = CreateFontW(-std::max(18, h / 22), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Bahnschrift");
    auto previous = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(236, 229, 210));
    RECT label{center - w / 4, h * 3 / 4, center + w / 4, h * 17 / 20};
    DrawTextW(dc, title, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, previous);
    DeleteObject(font);
  }

  // Match the Campaign and Versus entries in AO3FrontEnd.
  static constexpr const wchar_t *TransitionTitle(std::string_view code, bool versus)
  {
    if (code == "ru") return versus ? L"ПРОТИВОСТОЯНИЕ" : L"КАМПАНИЯ";
    if (code == "fr") return versus ? L"DUEL" : L"CAMPAGNE";
    if (code == "de") return versus ? L"MULTIPLAYER" : L"KAMPAGNE";
    if (code == "es") return versus ? L"VERSUS" : L"CAMPAÑA";
    if (code == "it") return versus ? L"VERSUS" : L"CAMPAGNA";
    return versus ? L"VERSUS" : L"CAMPAIGN";
  }

  // Owned by the incoming process so the curtain outlives the old swap chain.
  // Never use TOPMOST: switching away must leave other applications accessible.
  static void Curtain(HANDLE ready, HWND outgoing, RECT bounds, bool versus, const wchar_t *title,
                      std::filesystem::path root)
  {
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    HWND panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        L"STATIC", nullptr, WS_POPUP | SS_BITMAP | SS_REALSIZECONTROL, bounds.left, bounds.top, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!panel)
    {
      SetEvent(ready);
      CloseHandle(ready);
      return;
    }
    covering = true;
    SetLayeredWindowAttributes(panel, 0, 0, LWA_ALPHA);
    const int center = w * 4 >= h * 5 ? (versus ? w * 3 / 4 : w / 5) : w / 2;
    HDC dc = GetDC(panel);
    HDC buffer = CreateCompatibleDC(dc);
    HBITMAP backdrop = CreateCompatibleBitmap(dc, w, h);
    if (buffer && backdrop)
    {
      auto old = SelectObject(buffer, backdrop);
      DrawBackdrop(buffer, w, h, center, versus, title, root);
      SelectObject(buffer, old);
      SendMessageW(panel, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(backdrop));
    }
    DeleteDC(buffer);
    ShowWindow(panel, SW_SHOWNOACTIVATE);
    UpdateWindow(panel);
    const auto start = GetTickCount64();
    ULONGLONG fade = 0, visible_since = 0;
    for (;;)
    {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
      auto now = GetTickCount64(), elapsed = now - start;
      HWND game = static_cast<HWND>(gpu::PresentWindow());
      bool visible = game && IsWindowVisible(game) && !IsIconic(game);
      if (visible && !visible_since) visible_since = now;
      if (visible && GetForegroundWindow() == panel)
        SetForegroundWindow(game);
      if (game && GetForegroundWindow() == game && GetWindow(game, GW_HWNDPREV) != panel)
        SetWindowPos(panel, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      int y = h * 17 / 20;
      int step = std::max(4, h / 60);
      for (int i = 0; i < 12; ++i)
      {
        int x = center + (i - 6) * step;
        RECT tick{x, y, x + step - 2, y + step / 3};
        SetDCBrushColor(dc, i == int(elapsed / 80 % 12) ? RGB(215, 54, 32) : RGB(74, 65, 58));
        FillRect(dc, &tick, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
      }
      // A different renderer or an unexpected prompt can bypass menu detection.
      if (!fade && ((visible && menu_ready) || (visible_since && now - visible_since >= 6500) ||
                    elapsed >= 30000))
        fade = now;
      if (fade && now - fade >= 240) break;
      BYTE alpha = fade ? BYTE(255 - (now - fade) * 255 / 240) :
                          elapsed >= 180 ? 255 : BYTE(elapsed * 255 / 180);
      SetLayeredWindowAttributes(panel, 0, alpha, LWA_ALPHA);
      if (ready && alpha == 255)
      {
        GdiFlush();
        // Keep foreground eligibility across the gap, unless the user switched away.
        if (GetForegroundWindow() == outgoing) SetForegroundWindow(panel);
        SetEvent(ready);
        CloseHandle(ready);
        ready = nullptr;
      }
      Sleep(16);
    }
    if (ready) CloseHandle(ready);
    ReleaseDC(panel, dc);
    auto displayed = reinterpret_cast<HBITMAP>(SendMessageW(panel, STM_SETIMAGE, IMAGE_BITMAP, 0));
    if (displayed && displayed != backdrop) DeleteObject(displayed);
    DeleteObject(backdrop);
    DestroyWindow(panel);
    covering = false;
  }

  void WaitForPreviousProcess()
  {
    int32_t pid = REXCVAR_GET(ao2_relaunch_wait_pid);
    if (pid <= 0 || DWORD(pid) == GetCurrentProcessId())
    {
      return;
    }
    incoming_start = GetTickCount64();
    if (!rex::cvar::Query<bool>("versus"))
      rex::cvar::SetFlagByName("ao2_skip_startup_movies", "true");
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid)))
    {
      const bool versus = rex::cvar::Query<bool>("versus");
      if (HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, TransitionEvent(pid).c_str()))
      {
        HWND foreground = GetForegroundWindow();
        DWORD owner = 0;
        RECT bounds{};
        GetWindowThreadProcessId(foreground, &owner);
        if (owner == DWORD(pid) && GetWindowRect(foreground, &bounds))
          std::thread(Curtain, ready, foreground, bounds, versus, TransitionTitle(ao2::lang::Code(), versus),
                      rex::to_path(rex::cvar::GetFlagByName("game_data_root"))).detach();
        else
        {
          SetEvent(ready);
          CloseHandle(ready);
        }
      }
      const auto result = WaitForSingleObject(h, 20000);
      CloseHandle(h);
      if (result != WAIT_OBJECT_0)
      {
        REXLOG_ERROR("mp_launch: previous process {} has not stopped, cancelling switch", pid);
        rex::FlushLogging();
        std::_Exit(1);
      }
    }
  }
} // namespace ao2::mp
