// This translation unit intentionally excludes the campaign's generated headers.
#include <rex/ppc.h>
#include <rex/image_info.h>
#include <rex/rex_app.h>
extern const rex::PPCImageInfo MpImageConfig;
#include "ao40mp_app.h"

std::unique_ptr<rex::ui::WindowedApp> CreateVersus(rex::ui::WindowedAppContext &ctx)
{
  return Ao40mpApp::Create(ctx);
}
