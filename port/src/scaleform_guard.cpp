// scaleform_guard.cpp - A null ActionScript value at a level start.
//
// sub_8322FFF8 (Scaleform: an ActionScript value to a number, f1; r3 = the
// value, its type in the first byte: 1 undefined, 2 boolean, 3 number, 4
// int, 5 string...) was called with r3 = 0 on a worker thread (the stack
// from sub_82CFCE0C through sub_8320F480 / sub_83217054) while a level loaded,
// now and then, and the read of address 0 crashed the game (exe+242DF0,
// 2026-10-19 and 2026-10-25, with and without the autopilot). A missing
// value is taken as 0 instead, logged once (scaleform_guard.log).
#include <cstdio>

#include <rex/ppc.h>

#include "log_files.h"

extern "C" REX_FUNC(__imp__sub_8322FFF8);
extern "C" REX_FUNC(sub_8322FFF8)
{
  if (ctx.r3.u32 == 0)
  {
    static int logged = 0;
    if (logged++ < 8)
    {
      if (FILE *f = ao2::OpenLogFile("scaleform_guard.log", "a"))
      {
        std::fprintf(f, "ToNumber of a null value (lr %08X): 0\n", uint32_t(ctx.lr));
        std::fclose(f);
      }
    }
    ctx.f1.f64 = 0.0;
    return;
  }
  __imp__sub_8322FFF8(ctx, base);
}
