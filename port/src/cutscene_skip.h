// cutscene_skip.h - Skip cutscenes and movies with a key (see cutscene_skip.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace rex::ui
{
  class Window;
}

namespace ao2::skip
{
  // Starts listening for Enter in the window (UI thread).
  void Attach(rex::ui::Window *window);

  // Asks for an immediate skip (scripted input).
  void Request();

  // Any thread: the co-op partner skipped a movie on lockstep frame `frame`
  // (coop_invite.cpp carries it); this game ends the movie it plays too.
  void RemoteRequest(uint32_t frame);

  // Game thread, once a frame (game_thread.cpp): ends the in-engine cinematic
  // a skip was asked for.
  void GameThreadTick(PPCContext &ctx, uint8_t *base);

  // A full-screen movie that ends by itself (not the loading screen's loop)
  // is on the screen.
  bool MoviePlaying();

  // -1 when manual skip is unavailable, otherwise the Enter hold progress (0 to 1).
  float PromptProgress();

  // A matinee of the level's top sequence plays: a cinematic, even when the
  // controller is not in cinematic mode (the ambient ones are in sub-sequences).
  bool StoryMatineePlaying();

  // Any matinee plays (an in-engine cinematic or an ambient one).
  bool MatineePlaying();

  // A playing Matinee has a director group, even outside Main_Sequence.
  bool DirectedMatineePlaying();
} // namespace ao2::skip
