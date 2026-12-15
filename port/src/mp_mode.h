#pragma once
#include "mp_config.h"

namespace ao2::mp
{
  // Selected once by the factory, before starting the renderer or guest threads.
  extern bool active;
  inline bool IsVersus() { return active; }
}

#if AO40_HAS_MP
#include "../mp/src/mp_ui.h"
#else
namespace mp_ui
{
  inline bool MenuVisible() { return false; }
  inline void DrawMenu() {}
  inline void Toggle() {}
  inline void Label(float, float, float, unsigned) {}
  inline void EndFrame() {}
}
#endif
