// perf_host.h - The port's own ImGui layers over the picture (see perf_host.cpp):
// the frame rate overlay, notices and windows.
#pragma once

#include <functional>
#include <string>

namespace rex::input
{
  class InputSystem;
}
namespace rex::ui
{
  class ImmediateDrawer;
  class Window;
} // namespace rex::ui

namespace ao2::perf
{
  // Once, UI thread, native renderer only: the overlay's ImGui layers and keys.
  void Attach(rex::ui::Window *window, rex::input::InputSystem *input);
} // namespace ao2::perf

namespace ao2::menu
{
  // The calling thread reads the pads for a port window (rexruntime's
  // rex_input_pressed_pads): while on, the game's block on the pads (a port
  // window is open) does not apply to its reads.
  void ReadPadsHere(bool on);

  // Any thread: a port window is open (the game gets no input).
  bool IsOpen();
  // Any thread: the key or mouse button `vk` (a Windows virtual key) is held
  // for the game - GetAsyncKeyState for the port's own key readers, but false
  // while a port window is open and, for one pressed for a window, until it
  // is let go after the window closed.
  bool KeyHeld(int vk);

  // Any thread: a window of the port's own (invites, coop_invite.cpp).
  // `draw` runs on the UI thread inside an ImGui frame and returns false to
  // close the window. Modal: the game gets no input while it is open; Esc
  // closes it unless own_escape (the window handles Esc itself, e.g. to
  // animate its closing). Opening a window with the same id again replaces it.
  void OpenWindow(const std::string &id, std::function<bool()> draw, bool own_escape = false);
  // Any thread: closes that window if it is open.
  void CloseWindow(const std::string &id);

  // Any thread: a notice drawn over the picture that takes no input (in the
  // frame rate overlay's layer). `draw` runs on the UI thread inside an ImGui
  // frame and returns false when the notice is over; null clears it.
  void SetNotice(std::function<bool()> draw);
  // Any thread: the same in a slot of its own, drawn after the notice (the
  // achievement toast, achievements.cpp), so neither replaces the other.
  void SetToast(std::function<bool()> draw);
  // UI thread: the immediate drawer of the notices' layer, for their textures
  // (null before Attach, and without the native renderer).
  rex::ui::ImmediateDrawer *NoticeImmediateDrawer();
} // namespace ao2::menu
