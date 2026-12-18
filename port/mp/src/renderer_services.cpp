// The MP binary uses the same fixed-size guest back buffer. These campaign
// services depend on SP guest objects and have no MP implementation.
#include "aspect_ratio.h"
#include "coop.h"
#include "d3d_wait.h"
#include "hang_watchdog.h"
#include "keyboard_prompts.h"
#include "perf_overlay.h"
#include "scene_view.h"
namespace ao2::aspect {
uint32_t GuestWidth() { return 1280; }
uint32_t GuestHeight() { return 720; }
}
namespace ao2::camera {
float SceneFov() { return 70.f; }
bool ScopeTraceActive() { return false; }
}
namespace ao2::coop { bool NetworkStatsActive() { return false; } }
namespace ao2::gpu { void NotifyGuestProgress() {} }
namespace ao2::hang {
bool OnHeartbeat(uint64_t, char *, size_t) { return false; }
std::string GuestStacks(bool) { return {}; }
}
#include <rex/cvar.h>
REXCVAR_DEFINE_INT32(ao2_antialiasing, 1, "GPU", "Post-process antialiasing mode");
REXCVAR_DEFINE_INT32(ao2_scope_trace_frames, 0, "Debug", "Scope trace length");
REXCVAR_DEFINE_BOOL(ao2_fps_unlock, false, "Gameplay", "Use the custom presentation frame target");
REXCVAR_DEFINE_INT32(ao2_fps_target, 60, "Gameplay", "Presentation frame target");
int FpsTarget() { return std::max(1, REXCVAR_GET(ao2_fps_target)); }
