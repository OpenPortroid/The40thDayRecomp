// utility_drive.cpp - The game's XMountUtilityDrive / XUnmountUtilityDrive.
//
// Signed in online, the Plasma manager mounts the utility drive (sub_82C61098:
// XMountUtilityDrive(0, 0x8000, 0)) and keeps the result at +34620. That flag
// gates cache:\AO2Logos.ini, the cache of downloaded custom masks: the
// character selection screen (sub_824DE3B0 -> sub_82C936A0) shows a custom
// mask only from that cache, and a download the screen starts finishes in the
// front end with a different context (sub_82C885C0), so it is dropped there.
//
// The XAM code statically linked into the game (sub_82E95D30) checks the
// executable's privileges, the console's signature and the cache partition,
// which the emulated kernel does not have, so the mount failed, the flag stayed
// 0 and the cache was never written or read. The port mounts cache: itself
// (MountUtilityDrive in ao40recomp_app.h), so the game's mount reports success
// and its unmount (sub_82E95D78, which would delete the cache: link) does
// nothing.
#include <rex/ppc.h>

// XMountUtilityDrive(fFormatClean, dwBytesPerCluster, dwFileCacheSize) -> ERROR_SUCCESS.
extern "C" REX_FUNC(sub_82E95D30)
{
  ctx.r3.u64 = 0;
}

// XUnmountUtilityDrive() -> ERROR_SUCCESS; cache: stays mounted.
extern "C" REX_FUNC(sub_82E95D78)
{
  ctx.r3.u64 = 0;
}
