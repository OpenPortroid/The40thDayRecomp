// media's RIFX header (sub_8313EA18, r3 = data, r4 = size; its eight callers
// movie. The player opens a movie in sub_82BF1E60 (r3 = player, r5 = the

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
extern "C" REX_FUNC(__imp__sub_8313EA18);
extern "C" REX_FUNC(sub_8313EA18)
  __imp__sub_8313EA18(ctx, base);
extern "C" REX_FUNC(__imp__sub_82BF1E60);
extern "C" REX_FUNC(sub_82BF1E60)
  __imp__sub_82BF1E60(ctx, base);
