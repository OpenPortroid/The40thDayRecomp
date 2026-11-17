// port_dialog.h - A small modal question in the F1 menu's look (see
// port_dialog.cpp): the port's stand-in for the game's own popups.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ao2::dialog
{
  struct Spec
  {
    std::string title;              // in capitals
    std::vector<std::string> lines; // the message; the last one muted when there are three or more
    std::string ok;                 // the red button (A, Enter)
    std::string cancel;             // empty: no second button; else B, Esc
    // UI thread, once the window has gone: true for ok. Without a cancel
    // button every way of closing it is ok.
    std::function<void(bool ok)> done;
  };

  // Any thread: opens it (a port window, so the game gets no input meanwhile).
  // The same id again replaces the one open.
  void Show(const std::string &id, Spec spec);
} // namespace ao2::dialog
