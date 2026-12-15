// ao40recomp - ReXGlue Recompiled Project

#include "generated/default/ao40recomp_init.h"

#include "ao40recomp_app.h"

#include "mp_mode.h"

#if AO40_HAS_MP
std::unique_ptr<rex::ui::WindowedApp> CreateVersus(rex::ui::WindowedAppContext &ctx);
#endif

REXCVAR_DEFINE_BOOL(versus, false, "General", "Start the Versus guest image");

namespace ao2::mp
{
  bool active = false;
}

static std::unique_ptr<rex::ui::WindowedApp> CreateGame(rex::ui::WindowedAppContext &ctx)
{
  ao2::mp::WaitForPreviousProcess();
  if (REXCVAR_GET(versus))
  {
#if AO40_HAS_MP
    ao2::mp::active = true;
    return CreateVersus(ctx);
#else
    REXLOG_WARN("Versus was not included in this build");
#endif
  }
  return Ao40recompApp::Create(ctx);
}

REX_DEFINE_APP(ao40recomp, CreateGame)

#ifdef _WIN32
// Ask hybrid-graphics drivers (NVIDIA Optimus / AMD PowerXpress) to run the
// game on the discrete GPU. Drivers only honor these exports from the .exe.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
