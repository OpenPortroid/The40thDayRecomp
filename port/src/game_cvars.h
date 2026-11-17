// game_cvars.h - Game-specific CVAR definitions
#pragma once

#include <rex/cvar.h>

REXCVAR_DEFINE_STRING(graphics_backend, "any", "GPU",
                      "Graphics API backend: any, d3d12, vulkan")
    .allowed({"any", "d3d12", "vulkan"});

REXCVAR_DEFINE_STRING(ao2_dump_image, "", "Debug",
                      "Write the loaded executable image (0x82000000 up) to this file at startup");

REXCVAR_DEFINE_BOOL(ao2_fps_unlock, true, "Gameplay",
                    "Unlock FPS: the game's frame limiter runs at ao2_fps_target instead of 30");

REXCVAR_DEFINE_INT32(ao2_fps_target, 60, "Gameplay",
                     "Frame rate cap when ao2_fps_unlock is enabled (e.g. 60, 90, 120)");

REXCVAR_DEFINE_INT32(ao2_present_interval, -1, "Gameplay",
                     "VdSwap presentation interval override when ao2_fps_unlock is enabled: -1 = from the target, "
                     "0 = immediate, 1 = every vblank, 2 = every other vblank");
