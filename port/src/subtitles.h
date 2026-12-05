// subtitles.h - Subtitles for the voice lines (see subtitles.cpp).
#pragma once

#include <string_view>

struct ImFontAtlas;

namespace ao2::subs
{
  // Configured language (auto, ru or en), including migrated legacy values.
  std::string_view LanguageSetting();

  // Inside a drawer's font setup (perf_overlay.cpp ConfigureFonts): the subtitles' font.
  void AddFonts(ImFontAtlas *atlas);

  // Any thread: a subtitle is on screen (the overlay layer must draw).
  bool Active();

  // The Radio Logs screen stopped playback or closed.
  void RadioPlaybackStopped();

  // UI thread, inside an ImGui frame of the overlay layer: draws the subtitles.
  void Draw();
} // namespace ao2::subs
