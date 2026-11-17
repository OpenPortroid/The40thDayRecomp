// gfx_input_lock.cpp - The loading movie's pad poll does not meet the close of the GFx movies.
//
// A fullscreen movie's tick (sub_82BF5BB0, the movie player's vtable +84) runs
// on the movie's own thread while a level loads, and polls the pads itself:
// [[player + 212] + 8] = the viewport, vtable +60 = the pad poll (sub_82CFCD78).
// The poll's key events go through ViewportClient::InputKey into the GFx
// movies (GFxMovieRoot's Invoke, sub_8320BE08, runs their ActionScript). The
// game thread at that moment closes every GFx movie for the new level
// (sub_82E3E928, from sub_82508498: each movie released and deleted, then the
// list emptied), with nothing between the two threads. A key event at the
// start of a load ran a movie that was being deleted:
//   - the movie thread called through the freed level 0 movie's vtable
//     ("Call to invalid or unregistered function at guest address 0x8801800A"),
//   - or the game thread's delete read the movie's freed state (read of guest
//     0x00000908).
// Both 14-20 ms after "movie loadingcoin" opened. The console has the same
// race for a pad button changing in that window; the port's keyboard events
// (action_keys.cpp, sent from the same poll) made it likely.
//
// One lock around the whole poll and the whole close: the poll sees the movie
// list either full and alive or empty.
#include "gfx_input_lock.h"

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_gfx_input_lock, true, "Gameplay",
                    "The pad poll of a loading movie waits for the close of the GFx movies (a crash at the start of a load)");

namespace
{
  std::recursive_mutex g_lock; // recursive: a key event may close the movies itself
} // namespace

namespace ao2::gfx
{
  std::unique_lock<std::recursive_mutex> InputLock()
  {
    return REXCVAR_GET(ao2_gfx_input_lock) ? std::unique_lock(g_lock) : std::unique_lock<std::recursive_mutex>();
  }
} // namespace ao2::gfx

// Close every GFx movie (r3 = their owner: the list at +40, its count at +44).
extern "C" REX_FUNC(__imp__sub_82E3E928);
extern "C" REX_FUNC(sub_82E3E928)
{
  auto lock = ao2::gfx::InputLock();
  __imp__sub_82E3E928(ctx, base);
}
