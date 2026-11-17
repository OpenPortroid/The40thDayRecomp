// ao40mp - Versus (the multiplayer executable), recompiled.

#include "generated/default/ao40mp_init.h"

#include "ao40mp_app.h"

REX_DEFINE_APP(ao40mp, Ao40mpApp::Create)

#ifdef _WIN32
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
