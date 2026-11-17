// movie_codec_guard.cpp - The menus' background videos are not decoded while no menu is up.
//
// sub_82934B38 is UCodecMovieBink's render-thread tick (via sub_82935090):
// codec +72 the BINK handle, +100 looping; when the next frame is due it
// decodes it (sub_836D71D0 -> sub_836DE288 -> sub_836DBF70, the Bink decoder).
// The menu screens' TextureMovies (package AO3Screens, e.g. 03_Embassy:
// 1280x720, 900 frames, 30 fps, looping) play on whether a screen shows them
// or not: in the middle of 02_051 the render thread decoded 30 frames a
// second at ~4.3 ms each - a third of it, the frame's limit then.
//
// A codec whose TextureMovie (its Decoder, +220) is in AO3Screens is ticked
// only while a menu screen is up (menu_mouse.cpp, player 1's last poll) or
// while the game thread does not poll (a level loading: its loading screen).
// Out of the menus the texture keeps its last frame.
#include "guest_call.h"
#include "menu_mouse.h"
#include "ue3_reflect.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <windows.h>

#include <mutex>
#include <string>
#include <unordered_map>

REXCVAR_DEFINE_BOOL(ao2_menu_movies_only_in_menus, true, "Gameplay",
                    "The menu screens' background videos are decoded only while a menu is up (they took a third of "
                    "the render thread in the levels)");

extern "C" REX_FUNC(__imp__sub_82934B38);

namespace
{
  constexpr uint32_t kTextureMovieDecoder = 220; // UTextureMovie::Decoder
  constexpr uint32_t kOuter = 40, kClass = 52, kIndex = 4;
  constexpr uint64_t kPollStale = 250; // ms without a game thread poll: a load

  struct Codec
  {
    uint32_t index = 0; // its GObjObjects index when looked at
    bool menu = false;  // its TextureMovie is in AO3Screens
  };
  std::mutex g_mutex;
  std::unordered_map<uint32_t, Codec> g_codecs;

  // Whether `codec` belongs to a menu screen's TextureMovie (one pass over the
  // objects the first time a codec is seen; kept while it keeps its index).
  bool MenuCodec(const uint8_t *base, uint32_t codec)
  {
    uint32_t index = ao2::guest::LoadU32(base, codec + kIndex);
    std::lock_guard lock(g_mutex);
    if (auto it = g_codecs.find(codec); it != g_codecs.end() && it->second.index == index)
    {
      return it->second.menu;
    }
    Codec c;
    c.index = index;
    uint32_t texture_movie = ao2::ue3::FindClass(base, "TextureMovie");
    std::string owner = "-", package = "-";
    for (uint32_t i = 0, n = texture_movie ? ao2::ue3::ObjectCount(base) : 0; i < n; ++i)
    {
      uint32_t o = ao2::ue3::ObjectAt(base, i);
      if (!o || ao2::guest::LoadU32(base, o + kClass) != texture_movie ||
          ao2::guest::LoadU32(base, o + kTextureMovieDecoder) != codec)
      {
        continue;
      }
      uint32_t outer = ao2::guest::LoadU32(base, o + kOuter);
      owner = ao2::ue3::ObjectName(base, o);
      package = outer ? ao2::ue3::ObjectName(base, outer) : "-";
      c.menu = package == "AO3Screens";
      break;
    }
    if (g_codecs.size() > 256)
    {
      g_codecs.clear();
    }
    g_codecs[codec] = c;
    REXLOG_INFO("movie_codec_guard: codec {:08X} plays {}.{}{}", codec, package, owner,
                c.menu ? ": decoded only in the menus" : "");
    return c.menu;
  }
} // namespace

extern "C" REX_FUNC(sub_82934B38)
{
  uint32_t codec = ctx.r3.u32;
  // The game hands the codec over: no IsLive here (its VirtualQuery cost more
  // than a tenth of the render thread when the readable regions' cache had
  // just been dropped).
  if (REXCVAR_GET(ao2_menu_movies_only_in_menus) && codec)
  {
    uint64_t polled = 0;
    bool screen = ao2::menumouse::ScreenUp(&polled);
    bool loading = GetTickCount64() - polled > kPollStale;
    if (!screen && !loading && MenuCodec(base, codec))
    {
      return;
    }
  }
  __imp__sub_82934B38(ctx, base);
}
