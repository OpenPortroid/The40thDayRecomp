#include "shader_prewarm_window.h"

#include <windows.h>

#include <chrono>
#include <fstream>
#include <thread>
#include <string>
#include <string_view>

#include "../../game_language.h"
#include "../../startup_messages.h"
#include "../../mp_launch.h"
#include "renderer.h"
#include "shader_cache.h"

namespace ao2::gpu
{
  namespace
  {
    constexpr int kWidth = 424, kHeight = 132;

    struct ProgressText
    {
      std::string_view code;
      const wchar_t *title;
    };

    const ProgressText &GetProgressText(std::string_view code)
    {
      static constexpr ProgressText texts[] = {
          {"en", L"Compiling shaders"},
          {"ru", L"Компиляция шейдеров"},
          {"fr", L"Compilation des shaders"},
          {"de", L"Shader werden kompiliert"},
          {"es", L"Compilando sombreadores"},
          {"it", L"Compilazione degli shader"},
      };
      for (const auto &text : texts)
        if (text.code == code)
          return text;
      return texts[0];
    }

    struct Progress
    {
      uint32_t done = 0, total;
      const ProgressText &text;
    };

    void PaintProgress(HDC dc, const RECT &client, const Progress &progress)
    {
      auto x = [&](int v) { return MulDiv(v, client.right, kWidth); };
      auto y = [&](int v) { return MulDiv(v, client.bottom, kHeight); };
      auto fill = [&](int left, int top, int right, int bottom, COLORREF color) {
        RECT box{x(left), y(top), x(right), y(bottom)};
        SetDCBrushColor(dc, color);
        FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
      };
      auto text = [&](const wchar_t *value, int left, int top, int right, int bottom,
                      int size, const wchar_t *face, COLORREF color, UINT alignment = DT_LEFT) {
        HFONT font = CreateFontW(-y(size), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
        HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
        RECT box{x(left), y(top), x(right), y(bottom)};
        SetTextColor(dc, color);
        DrawTextW(dc, value, -1, &box, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | alignment);
        if (font)
        {
          SelectObject(dc, previous);
          DeleteObject(font);
        }
      };

      // Launcher modal palette (Skin.cs and Style.cs).
      constexpr COLORREF ink = RGB(22, 13, 11), raised = RGB(60, 24, 20);
      constexpr COLORREF red = RGB(224, 16, 16), paper = RGB(255, 250, 244), light = RGB(222, 214, 206);
      constexpr const wchar_t *heading = L"Bahnschrift SemiBold Condensed";
      constexpr const wchar_t *body = L"Bahnschrift Condensed";
      constexpr int left = 24, right = kWidth - 24;
      fill(0, 0, kWidth, kHeight, RGB(73, 66, 64));
      fill(1, 1, kWidth - 1, kHeight - 1, ink);
      SetBkMode(dc, TRANSPARENT);

      text(progress.text.title, left, 20, right, 48, 23, heading, paper);
      fill(left, 61, right, 69, raised);
      const int filled = int(uint64_t(progress.done) * (right - left) / progress.total);
      fill(left, 61, left + filled, 69, red);

      const auto count = std::to_wstring(progress.done) + L" / " + std::to_wstring(progress.total);
      const auto percent = std::to_wstring(uint64_t(progress.done) * 100 / progress.total) + L"%";
      text(count.c_str(), left, 81, right - 64, 109, 18, body, light);
      text(percent.c_str(), right - 64, 81, right, 109, 18, heading, paper, DT_RIGHT);
    }

    LRESULT CALLBACK ProgressWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
    {
      if (message == WM_NCCREATE)
      {
        const auto *creation = reinterpret_cast<const CREATESTRUCTW *>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
      }
      if (message == WM_ERASEBKGND)
        return 1;
      if (message == WM_PAINT)
      {
        const auto *progress = reinterpret_cast<const Progress *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        PAINTSTRUCT paint;
        HDC target = BeginPaint(window, &paint);
        RECT bounds{};
        GetClientRect(window, &bounds);
        if (progress)
        {
          HDC buffer = CreateCompatibleDC(target);
          HBITMAP bitmap = buffer ? CreateCompatibleBitmap(target, bounds.right, bounds.bottom) : nullptr;
          if (bitmap)
          {
            HGDIOBJ previous = SelectObject(buffer, bitmap);
            PaintProgress(buffer, bounds, *progress);
            BitBlt(target, 0, 0, bounds.right, bounds.bottom, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, previous);
            DeleteObject(bitmap);
          }
          else
          {
            PaintProgress(target, bounds, *progress);
          }
          if (buffer)
            DeleteDC(buffer);
        }
        EndPaint(window, &paint);
        return 0;
      }
      return DefWindowProcW(window, message, wparam, lparam);
    }

    HWND OpenProgressWindow(HWND owner, Progress &progress)
    {
      const HINSTANCE instance = GetModuleHandleW(nullptr);
      WNDCLASSW panel{};
      panel.lpfnWndProc = ProgressWindowProc;
      panel.hInstance = instance;
      panel.hCursor = LoadCursor(nullptr, IDC_ARROW);
      panel.lpszClassName = L"Ao40ShaderPrewarm";
      RegisterClassW(&panel);
      const UINT window_dpi = GetDpiForWindow(owner);
      const UINT dpi = window_dpi ? window_dpi : USER_DEFAULT_SCREEN_DPI;
      const int width = MulDiv(kWidth, dpi, 96), height = MulDiv(kHeight, dpi, 96);
      RECT parent{};
      GetWindowRect(owner, &parent);
      return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, panel.lpszClassName,
          progress.text.title,
          WS_POPUP | WS_VISIBLE,
          (parent.left + parent.right - width) / 2, (parent.top + parent.bottom - height) / 2,
          width, height, owner, nullptr, instance, &progress);
    }
  }

  void FinishShaderPrewarm(ShaderCache &shaders, const ShaderPrewarmCounts &counts, void *owner)
  {
    const auto total = counts.total;
    if (!total)
      return;

    const auto start = std::chrono::steady_clock::now();
    shaders.UseAllWorkersForStartup(true);
    Progress progress{0, total + RendererPendingPipelines(false), GetProgressText(lang::Code())};
    HWND panel = nullptr;
    bool tried_panel = false;
    std::vector<std::jthread> pipeline_workers;
    // The first advance creates the D3D12 device and built-in pipelines.
    // Wait for that exclusive renderer work before touching its queues again.
    bool first = true;
    bool draining = false;
    for (;;)
    {
      const uint32_t compiling = shaders.pending_count();
      const uint32_t pipelines = first
          ? startup::RunWhilePumping([] { return RendererPendingPipelines(true); })
          : RendererPendingPipelines(true);
      first = false;
      const uint32_t pending = compiling + pipelines;
      if (!pending)
        break;
      if (!compiling && !draining)
      {
        RendererDrainStartupPipelines(pipeline_workers);
        draining = true;
      }
      if (progress.done != progress.total - pending)
      {
        progress.done = progress.total - pending;
        if (panel)
          InvalidateRect(panel, nullptr, FALSE);
      }
      if (!tried_panel && owner && !ao2::mp::TransitionVisible() &&
          std::chrono::steady_clock::now() - start > std::chrono::milliseconds(350))
      {
        tried_panel = true;
        panel = OpenProgressWindow(static_cast<HWND>(owner), progress);
      }
      startup::PumpMessages();
      if (compiling)
        shaders.WaitIdleFor(std::chrono::milliseconds(50));
      else
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    shaders.UseAllWorkersForStartup(false);
    if (panel)
      DestroyWindow(panel);
    if (shaders.persisted_count() == total)
    {
      // The launcher retries its offer after a build or catalog update.
      if (counts.campaign)
        std::ofstream("shader_cache/startup.ready") << counts.campaign << '\n';
      if (counts.versus)
        std::ofstream("shader_cache/startup_mp.ready") << counts.versus << '\n';
    }
    NativeLog("startup shader compilation: %u ready (%u from disk), %u failed in %.2f s\n",
              shaders.compiled_count(), shaders.disk_hits(), shaders.failed_count(),
              std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  }
}
