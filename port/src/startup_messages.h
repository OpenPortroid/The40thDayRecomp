#pragma once

#include <windows.h>
#include <chrono>
#include <future>
#include <utility>

namespace ao2::startup
{
  // SDL queues the game events until the SDK enters its normal event loop.
  // Limit each batch so continuous input cannot starve startup work.
  inline void PumpMessages()
  {
    MSG message;
    for (int i = 0; i < 128 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i)
    {
      if (message.message == WM_QUIT)
      {
        PostQuitMessage(int(message.wParam));
        break;
      }
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  template <typename Work>
  auto RunWhilePumping(Work work)
  {
    auto task = std::async(std::launch::async, std::move(work));
    do
    {
      PumpMessages();
    } while (task.wait_for(std::chrono::milliseconds(25)) != std::future_status::ready);
    return task.get();
  }
}
