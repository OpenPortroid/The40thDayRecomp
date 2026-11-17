#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
REXCVAR_DECLARE(double, ao2_native_gpu_resolution_scale);
REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(int32_t, ao2_fps_target);
REXCVAR_DECLARE(bool, ao2_mouse_dash_smooth);

  bool HitTest(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &clip, int32_t x, int32_t y)
  {
    return IsTrue(Invoke(ctx, base, view, clip + ".hitTest", {x, y, 1}));
  }

