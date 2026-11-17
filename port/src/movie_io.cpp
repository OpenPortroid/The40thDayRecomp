// movie_io.cpp - A playing movie no longer pauses level loading.
//
// While a full-screen movie plays, its player keeps the disc for itself: when
// Bink's read buffer runs low (or the movie nears its end) it suspends the
// engine's async IO system (sub_82900670: the IO system's Suspend, a counter
// at +104 that its thread waits on in sub_82D01E20), and resumes it once the
// buffer is 80% full or the movie stops (sub_82900728). On a DVD that avoids
// seeking between the movie and the level; here it only delays the loading
// the movie is covering - and when the resume never came (seen with the
// loading screen's movie over a checkpoint load started right after the
// title screen: the last Suspend had no Resume) the load waited forever.
//
// The player never suspends the IO system now.
#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_movie_keeps_loading, true, "Gameplay",
                    "A playing movie does not pause level loading (the console pauses it to spare the DVD drive)");

// Movie player: suspend the async IO system (r3 = player; +76 = suspended).
extern "C" REX_FUNC(__imp__sub_82900670);
extern "C" REX_FUNC(sub_82900670)
{
  if (REXCVAR_GET(ao2_movie_keeps_loading))
  {
    return;
  }
  __imp__sub_82900670(ctx, base);
}
