<p align="center">
  <img src="./launcher/res/bg.jpg" alt="Army of Two: The 40th Day" width="100%">
  <br>
  <a href="https://github.com/OpenPortroid/The40thDayRecomp/releases/latest"><img src="https://img.shields.io/github/v/release/OpenPortroid/The40thDayRecomp?label=release" alt="Latest release"></a>
  <a href="https://github.com/OpenPortroid/The40thDayRecomp/releases"><img src="https://img.shields.io/github/downloads/OpenPortroid/The40thDayRecomp/total" alt="Downloads"></a>
  <a href="https://discord.gg/jp9QhKPz3Z"><img src="https://img.shields.io/badge/discord-join-5865F2?logo=discord&logoColor=white" alt="Discord"></a>
  <br>
  <img src="https://img.shields.io/badge/platform-Windows%20x64-0078D6?logo=windows&logoColor=white" alt="Windows x64">
  <img src="https://img.shields.io/badge/renderer-Direct3D%2012-76B900" alt="Direct3D 12">
  <img src="https://img.shields.io/badge/co--op-online-1E5BB8" alt="Online co-op">
</p>

# Army of Two: The 40th Day Recompilation

Unofficial PC port of the Xbox 360 version of Army of Two: The 40th Day (2010), made by static recompilation. The
console's PowerPC code is translated to C++ with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) and built as
a native Windows x64 program; the port draws through its own Direct3D 12 renderer instead of emulating the console GPU.

The campaign can be played solo, in split-screen and in **online co-op** over OpenPortroid, a LAN or a VPN, without EA
servers. Versus (the disc's separate multiplayer executable) is being ported as a second program and is not available
yet.

**This repository and its releases contain no game files. You need your own copy of the game.**

[**Download the latest release**](https://github.com/OpenPortroid/The40thDayRecomp/releases/latest) ·
[Discord](https://discord.gg/jp9QhKPz3Z) ·
[Report a bug or suggest something](https://github.com/OpenPortroid/The40thDayRecomp/issues)

## Requirements

- Windows 10/11 x64, a GPU with Direct3D 12
- A CPU with AVX2; for CPUs without it there is an AVX1 build (the launcher picks the right one)
- About 6 GB of disk space for the game files, plus about 0.5 GB for the DLC
- Army of Two: The 40th Day for Xbox 360 (a disc image or a Games on Demand package) and its **Title Update 3**
  package `TU_12K226O_0000008000000.00000000000O2`. The DLC **Chapters of Deceit** is optional but needs TU3.

## Installation

1. Download the package from [Releases](https://github.com/OpenPortroid/The40thDayRecomp/releases) and extract it to a
   writable folder (not `Program Files`).
2. Run `ArmyOfTwo40thDayLauncher.exe`. When the game files are missing, Play is replaced by the install screen.
3. Choose your disc image (`.iso`), a Games on Demand package or the `default.xex` of an extracted game, then the TU3
   package (or its extracted `default.xexp`). DLC packages can be added in the same window.
4. Press Install. The launcher copies the files to `assets\` next to the game and checks them.

The launcher is a single executable and needs .NET Framework 4.x, which comes with Windows 10/11. It also updates
itself and the game; downloads are checked against a SHA-256, and a launcher that Windows cannot start is replaced
with the previous one.

Saves and the profile stay in `Documents\ao40recomp`. The launcher offers new versions by itself, and an update keeps
`settings\*.toml` and saves.

The launcher reads common disc images and Games on Demand packages directly; no separate extraction tool is needed.

Builds of this port are published only on the Releases page of this repository. Be careful with copies from other
sites: a package with game files in it is not ours.

## Features

#### Native Direct3D 12 renderer
The console's draws are translated to Direct3D 12 by the port's own renderer, not executed by a GPU emulator. The
renderer translates shaders and prepares pipelines as it meets them and keeps a cache in `shader_cache\`, so later
runs stutter less. The SDK's Xenos emulation is still available as a fallback (`ao2_native_gpu = "off"`).

#### Graphics settings in the game
Options → Graphics or the F1 menu: render resolution from the console's 720p up to 2880p, aspect ratio (applied
live), FPS limit, VSync and the FPS counter; anti-aliasing (off, the game's own, FXAA), ambient occlusion (off, normal,
strong), depth of field, motion blur, field of view; anisotropic filtering (2x–16x), CAS sharpness, brightness,
contrast and saturation. The launcher has the display, aspect ratio, render resolution, FPS limit and FPS counter.

#### Online co-op without EA servers
Private and public games, invites, a players window, open rooms and a ping/desync overlay. The game keeps checkpoints
in co-op, so a session can be continued later. Co-op is a deterministic lockstep; when the checksums diverge, the
host's state is sent to the partner. See [Online co-op](#online-co-op).

#### Split-screen on one PC
Two players on one PC, each with their own keyboard, mouse or gamepad. The devices are picked in a window in the game
or in the launcher, and button prompts follow each player's half of the screen.

#### Keyboard, mouse and gamepad
Native mouse aiming with camera prediction, mouse wheel support, keyboard prompts in the game's own button pictures,
the movement keys as a pad stick (diagonals are not faster), and rebinding for every key and gamepad button. Gamepads
use the Xbox 360 layout, with other controllers mapped by SDL.

#### Launcher
Installs the game from your files, finds a co-op host on the LAN and picks the role, has the graphics, controls,
keyboard, gamepad, split-screen and network settings, the achievements with progress and the time played, a mask
editor, and a version browser for the game and the launcher.

#### Achievements
The game's 50 achievements plus the 8 of Chapters of Deceit, with icons and unlock notices. Unlocks are stored in
`Documents\ao40recomp\achievements\454108D8.toml`; the launcher lists them by section with progress.

#### Languages and subtitles
English, German, French, Spanish and Italian from the disc, plus Russian text (the voices stay English). The port adds
subtitles for the voice lines in English and Russian, with three sizes, and the menus and HUD render the Russian
letters in the game's own fonts.

#### Custom masks
The launcher's Mask Creator writes masks into the game's custom slots; a partner's mask travels over the network. The
editor needs the Microsoft Edge WebView2 Runtime and reads the mask geometry from your installed game.

## Controls

| Action | Keyboard / mouse | Controller |
| --- | --- | --- |
| Move | W A S D | Left stick |
| Camera / aim | Mouse | Right stick |
| Fire | LMB | RT |
| Precision aim | RMB | LT |
| Reload / pick up | R | X |
| Melee | V, Backspace | B |
| Action (use, open, high five) | E | A |
| Roll / cover / vault | Space | A |
| Sprint | Shift | A (hold) |
| Crouch | Ctrl, C | L3 |
| Cycle guns / customize (hold) | Q, MB4 | Y |
| Weapons 1–3 | 1, 2, 3 | D-pad |
| Grenade | G, MB5 | RB |
| Partner orders | F + arrows | LB + D-pad |
| Partner camera | Down, 4 | D-pad down |
| Walk (toggle) | CapsLock | — |
| Shoulder swap | MMB | R3 |
| GPS | Tab | Back |
| Pause | Esc | Start |
| Skip a movie | Enter, Space | — |
| Port menu | F1 | — |
| Frame rate overlay | F2 | — |
| Players window / accept an invite | F8 / F6 | — |

Bindings: in the launcher, Settings → Keyboard and Gamepad (press a key or button to assign it; combinations and
mouse buttons 4–5 work), or in `settings\mapping.toml` (`keybind_*`, `padbind_*`). The F1 menu has the port's own
controls and mouse settings.

## Online co-op

Online play goes one of three ways (`ao2_net_mode` in `settings\online.toml`, or the launcher's Network page):

- **OpenPortroid** (default): the OpenPortroid server at `openportroid.com`. Anyone on the internet, no VPN and no
  ports to open; the host is whoever starts the game in the menu. Traffic goes straight between the PCs when the
  routers allow it (NAT punching), otherwise through the server's relay. Player names belong to a key the launcher
  creates once; no account or password.
- **LAN**: the local network or a virtual one (Radmin VPN, ZeroTier, Tailscale...). The host's game runs the lobby
  server; the partner enters the host's address. On a LAN the launcher finds the host by itself and picks the role.
- **Steam**: LAN's roles with Steam friends and lobbies over Steam's relays. A draft: it needs the Steamworks SDK at
  build time, has not been tested, and the first game's join-by-code and quick match are not in this game's menus yet.

Both players need the same build (`ao40recomp.exe` + `rexruntime.dll`), the same DLC and the same language: English and
Russian go together, the other languages only with themselves. Allow the game through Windows Firewall for all network
types, including the VPN adapter.

**Private game (invites).** Host: Campaign → Online Private Co-op → save slot → character and difficulty → the lobby →
Invite Friend (X). The players window opens; pick your partner. The partner accepts the notice with F6 (or F8 → the
players window). Then both press Ready and the host starts the game.

**Public game.** Host: Campaign → Online Public Co-op → save slot → Continue. Partner: the same menu, but an empty save
slot or New on a used one. Or, from anywhere, F8 → Open rooms: the list shows the chapter and the players; Join sends
the host a request and the host's game invites the sender, who accepts by itself. A private lobby is never listed.

The players window lists players on your LAN or VPN, recent partners (on OpenPortroid the server says which of them are
online), and a field to find a player by name or address. It never lists strangers.

In a network game a small overlay at the top right shows **ping** and the number of **desyncs**. When the checksums
diverge, the host sends its state and the partner applies it; this corrects positions, health and the shared random
stream, but not animations or projectiles, and can stall the game briefly. `--ao2_coop_resync=false` turns the
correction off for a test.

Details: [port/docs/online_coop.md](port/docs/online_coop.md).

## Split-screen

- Campaign Mode → Split-Screen. A window opens: player 1 presses a button on their device, then player 2. A key or a
  mouse button gives the keyboard and mouse, a gamepad button gives that gamepad. Esc or B takes the last player out.
- The launcher's Settings → Split-Screen sets both gamertags and the devices; without the launcher the same is in
  `settings\mapping.toml` (`input_player1`, `input_player2`, `input_share_pads`, `user_gamertag_2`,
  `max_local_users`).
- The mouse aims for the player with the keyboard. Button prompts follow each player: keys in the keyboard player's
  half, Xbox buttons in the other's.

Details and open problems: [port/docs/split_screen.md](port/docs/split_screen.md).

## Versus

Versus is not part of this port yet. On the disc it is a separate program (`AO3MPGame`), and it is being recompiled
as a second executable, `ao40mp.exe`, next to the campaign. The main menu's Versus item says it is in development. The
same goes for Extraction.

## Settings

TOML files in `settings\`. Most settings can also be changed in the game (Options → Graphics, the F1 menu) or in the
launcher; command-line flags override the files.

File | Contents
-|-
`hardware.toml` | Window, fullscreen, native renderer, render resolution, FPS limit, decoupling and simulation rate
`graphics.toml` | Anti-aliasing, AO, depth of field, motion blur, FOV, aspect ratio, anisotropy, sharpness, colours
`mapping.toml` | Key and gamepad bindings, mouse aiming and sensitivity, split-screen devices
`audio.toml` | Master, speech, effects and music volume, mute, subtitle size
`online.toml` | Network mode, OpenPortroid server and port, LAN roles, gamertag, friends by address

## Known issues

- **Skipping cutscenes can leave a level half loaded.** After a skip, parts of the level may not be drawn while their
  collision stays. Playing without the skip avoids it.
- **Mouse buttons cannot press LT/RT in menus that page with them** (for example, weapon customization). Use the
  gamepad or bind a key to LT/RT.
- **Split-screen:** the shop may show gamepad prompts for the keyboard player, and after leaving co-op for the campaign
  menu the gamepad may stop responding to player 1.

## Troubleshooting

- The port's menu: F1. It has graphics, sound, controls, game, co-op and checkpoint pages, cheats, UE3's console and
  the achievements.
- Logs: `logs\ao40recomp_NNN.log` for the runtime, `native_gpu.log` for the renderer. For online problems start the
  game with `--ao2_coop_debug=true` and read `coop_debug.log`, `ea_server.log` and `invite.log`.
- Co-op does not connect: allow `ao40recomp.exe` through Windows Firewall for all network types, and make sure both
  players run the same build and DLC.

## Building

Needed: Visual Studio 2022 Build Tools (C++), LLVM/Clang, CMake, Ninja and Git. The game's `default.xex` and the TU3
`default.xexp` go to `port\assets\`; the rest of the game data is needed to run the build.

This game has its own ReXGlue SDK, separate from the first game's port. `sdk\` (not in git) holds the SDK sources with
this port's changes; `sdk_changes\files` holds those changes.

1. Prepare the SDK and the codegen:

   ```
   powershell -ExecutionPolicy Bypass -File sdk_changes\apply.ps1
   build.cmd sdk
   ```

   `port\rexglue` (not in git) must hold the prebuilt ReXGlue SDK release named by `sdk_version` in
   `port\ao40recomp_manifest.toml` (0.10.0), with the port's modified codegen (see
   [sdk_changes/README.md](sdk_changes/README.md)).

2. Generate the recompiled code:

   ```
   build.cmd codegen
   ```

   For Versus: `build.cmd codegen-mp`.

3. Build the game:

   ```
   build.cmd
   ```

   Other modes are listed at the top of `build.cmd`: `pdb` for symbols, `pgo-gen` / `pgo-merge` for profile-guided
   optimization. The build copies the modified `rexruntime.dll` from `sdk\out\win-amd64\Release` next to the game and
   stops if it is missing: the stock runtime has no native mouse or online support.

4. Build the launcher:

   ```
   launcher\build.cmd
   ```

   The launcher goes to `launcher\bin`.

Folder | Contents
-|-
`port/` | The port: manifest, sources, native renderer, settings, docs
`port/mp/` | Versus, the second executable (work in progress)
`launcher/` | The launcher ([README](launcher/README.md))
`sdk_changes/` | The SDK files this port changes ([README](sdk_changes/README.md))
`tools/` | Debug and test tools (co-op on one PC, autopilot, benchmarks, image tools)

## Documentation

- [Online co-op](port/docs/online_coop.md): protocols, lobbies, invites, lockstep, desync correction
- [Split-screen](port/docs/split_screen.md): devices, prompts, open problems
- [Options menu](port/docs/options_menu.md): the port's pages in the game's own menus
- [Performance](port/docs/performance.md): measurements and what was optimized
- [Title Update 3](port/docs/tu3.md): the required update, the DLC and the moved addresses
- [SDK changes](sdk_changes/README.md) and [launcher](launcher/README.md)

## Special Thanks

- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) — the recompilation SDK this port is built on
- [Army of Two Recompilation](https://github.com/OpenPortroid/ArmyOfTwoRecompilation) — the first game's port, whose
  approach and launcher this project started from
- Everyone who tested co-op, reported crashes and sent logs

## Legal

A fan project, not affiliated with Electronic Arts. Army of Two and related names are trademarks of their owners.
The repository contains the port's code, its recompilation configuration and the port's own text and art assets; the
recompiled code is generated locally from your own copy of the game. No game files are distributed here.
