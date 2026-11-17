# ReXGlue SDK changes

The port needs a modified ReXGlue runtime (`rexruntime.dll`). This folder holds only the SDK files changed or added
for this game, at their paths in the SDK tree (`files/`). Base: ReXGlue SDK commit `1406e1b` (0.10.0.8-dev).

It started as a copy of the first game's port's changes (`ArmyOfTwoRecompilation\sdk_changes`, 2026-11-06) and goes
on by itself from there: a change made here is not in the first game, and the other way round.

What the changes cover:

- **Online co-op**: `xam_net.cpp`, `xlive_net.cpp/.h` (XNet, sessions), `xsocket.*` (sockets, traffic counters),
  `xgi_app.cpp`, `xlivebase_app.cpp`, `xam_user.cpp`
- **Keyboard, mouse and split-screen**: `mnk_input_driver.cpp` (modifiers, mouse without the right stick, mouse buttons
  4-5), `keybinds.cpp` (their names), `input_system.*` (gamepad remapping, `padbind_*`), `device_assignment.cpp` (the
  players' devices, `input_player1/2`), `sdl_input_driver.cpp`, `xam_user.cpp` (second player's gamertag)
- **Graphics**: GPU hooks for the native renderer (`command_processor.*`, `xboxkrnl_video.cpp`), high-performance
  adapter choice (`d3d12_provider.cpp`), `rex_app.cpp`
- **Filesystem**: `virtual_file_system.cpp` picks the device with the longest matching mount path, so a folder can be
  mounted over the game data; `host_path_device.cpp` and `content_manager.cpp` let a content package's files be
  replaced by those of an overlay folder (`content_overlay_root`)
- **Saves**: the game names the file in each save package after the player (`save:\mey`, the first three letters of
  the gamertag). `save_file_name` / `save_file_guest_chars` (the port sets `player` / 3) keep it on disk as `player`
  whatever the name, so the saves stay with the profile when the player renames: `xam_content.cpp` passes the
  player's name to the package (`content_manager.cpp`), `host_path_device.cpp` / `host_path_entry.cpp` show the
  host file under the game's name (populate, create, delete, rename) and copy a file left under that name over once,
  and `virtual_file_system.cpp` checks an entry's own host path before dropping it as gone
- **Performance**: `timer_queue.cpp` waits on a high-resolution timer instead of spinning
- **Log**: `xboxkrnl_io.cpp` logs a missing `.xxx` (Unreal Engine 3 asks for one before every `.bnk` / `.bik`) as a
  trace, not a warning, and the stub `IoDismountVolumeByFileHandle` as debug; `virtual_file_system.cpp` no longer
  warns about `ShaderDumpxe:\CompareBackEnds`; `xex_module.cpp` gives the export table's base and count when an
  ordinal is out of bounds
- **Achievements**: `achievement_manager.cpp` reads the unlock save through a stream (a non-ASCII folder broke it)
- **Codegen** (`rexglue.exe`, not `rexruntime.dll`): `codegen/builders/context.cpp` emits a conditional tail call
  like an unconditional one (see the first game's notes). `port\rexglue\win-amd64\bin\rexglue.exe` is built from it.

Usage:

```
powershell -ExecutionPolicy Bypass -File sdk_changes\apply.ps1
build.cmd sdk
```

`apply.ps1` clones the SDK into `sdk\` at the base commit (if it is not there yet) and copies these files over it.
`build.cmd sdk` builds `rexruntime.dll` and copies it next to the game; `build.cmd` takes it from
`sdk\out\win-amd64\Release`. After changing the SDK, refresh this folder with `tools\sync_sdk_changes.ps1`.
