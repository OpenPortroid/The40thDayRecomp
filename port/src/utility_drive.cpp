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
// (MountUtilityDrive below), so the game's mount reports success
// and its unmount (sub_82E95D78, which would delete the cache: link) does
// nothing.
#include "utility_drive.h"

#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>

namespace ao2
{
  void MountUtilityDrive(rex::Runtime *runtime)
  {
    auto *fs = runtime ? runtime->file_system() : nullptr;
    if (!fs)
    {
      return;
    }
    std::filesystem::path dir = runtime->cache_root() / "utility";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
      REXLOG_WARN("utility drive: could not create {} (error {})", rex::path_to_utf8(dir), ec.value());
      return;
    }
    // Not under \Device\Harddisk0: the SDK's null device there takes every
    // path below it.
    constexpr const char *kMount = "\\UTILITY";
    auto device = std::make_unique<rex::filesystem::HostPathDevice>(kMount, dir, false);
    if (!device->Initialize() || !fs->RegisterDevice(std::move(device)))
    {
      REXLOG_WARN("utility drive: could not mount {}", rex::path_to_utf8(dir));
      return;
    }
    if (!fs->RegisterSymbolicLink("cache:", kMount))
      REXLOG_WARN("utility drive: could not register cache:");
  }
} // namespace ao2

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
