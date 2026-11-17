// ao40recomp - ReXGlue Recompiled Project

#include "generated/default/ao40recomp_init.h"

#include "ao40recomp_app.h"

REX_DEFINE_APP(ao40recomp, Ao40recompApp::Create)

#ifdef _WIN32
// Ask hybrid-graphics drivers (NVIDIA Optimus / AMD PowerXpress) to run the
// game on the discrete GPU. Drivers only honor these exports from the .exe.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
