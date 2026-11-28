<p align="center">
  <img src="launcher/res/readme-logo.png" alt="Army of Two: The 40th Day Recompilation" width="540">
</p>

<p align="center">
  <a href="https://github.com/OpenPortroid/The40thDayRecomp/releases"><img src="https://img.shields.io/github/downloads/OpenPortroid/The40thDayRecomp/total" alt="Total downloads"></a>
  <a href="https://discord.gg/jp9QhKPz3Z"><img src="https://img.shields.io/badge/Discord-Join-5865F2?logo=discord&amp;logoColor=white" alt="Join Discord"></a>
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-0078D6" alt="Windows x64">
  <a href="#online-co-op"><img src="https://img.shields.io/badge/Co--op-Online-1E5BB8" alt="Online co-op"></a>
</p>

# Army of Two: The 40th Day Recompilation

> [!WARNING]
> **Work in progress.** The port is still being developed. Expect bugs and occasional crashes.

An unofficial Windows port of *Army of Two: The 40th Day* for Xbox 360. ReXGlue converts the game's PowerPC code to C++ for an x64 build, and the port renders through Direct3D 12.

The port currently fully supports the campaign in solo, local split-screen, and online co-op, though with some graphical issues. You need your own copy of the Xbox 360 game and Title Update 3.

[Download](https://github.com/OpenPortroid/The40thDayRecomp/releases/latest) · [Discord](https://discord.gg/jp9QhKPz3Z) · [Report a bug](https://github.com/OpenPortroid/The40thDayRecomp/issues)

## Requirements

- Windows 10 or 11 (x64) and a GPU that supports Direct3D 12.
- The Xbox 360 disc image or extracted game files, plus Title Update 3. *Chapters of Deceit* DLC is optional.

## Installation

1. Download `ArmyOfTwo40thDayLauncher.exe` from Releases and put it in a writable folder where you want to install the port.
2. Run the launcher. It downloads the latest game build and opens the installation screen.
3. Select your `.iso` or the `default.xex` from your extracted disc. Add the Title Update 3 package and, if you have it, the *Chapters of Deceit* DLC package.
4. Click **Install**, then **Play**. The launcher puts the disc files in `assets\`.

Saves and achievements are stored in `Documents\ao40recomp`. You can install an update or switch game versions from the launcher.

## Features

- **Unlocked FPS.** This port uses a native D3D12 renderer instead of Xenia GPU emulation, providing a major performance boost. 
- **Keyboard and mouse.** Full keyboard and mouse support, including separate button prompts for keyboard/mouse and gamepads. 
- **Co-op support.** The game can be played in split-screen or online co-op via our custom servers or LAN. Steam matchmaking will be available later.
- **Mask creator.** Create your own masks to use in-game. Online is fully supported, so you will see other players' custom masks. Note that this feature is currently in beta and has limited functionality.
- **In-game tools.** **F1** opens the port menu with graphics, sound, controls, debug and achievements. **F2** cycles the frame rate overlay.

## Online co-op

1. Run the same build on both PCs and sign in through OpenPortroid. If you're playing *Chapters of Deceit*, both players need the DLC.
2. The host opens **Campaign → Online Private Co-op**, sets up the lobby and selects **Invite Friend**.
3. The other player accepts with **F6**. Once both players are ready, the host starts the game.

OpenPortroid works over the internet without a VPN or manual port forwarding. **Online Public Co-op** is also available from the campaign menu.

### LAN co-op

You can also play over a virtual LAN using Radmin VPN or ZeroTier. Join the same virtual network and set `ao2_net_mode = "lan"` in `settings\online.toml` on both PCs. The host sets `ao2_coop_server = true`. The other player sets `ao2_coop_host` to the host's virtual LAN IP address. Start `ao40recomp.exe` directly on both PCs and open the campaign co-op menu.

## Split-screen

Choose **Campaign → Split-Screen**. Player 1 presses a button on their device, then player 2 does the same on theirs. One player can use keyboard and mouse while the other uses a gamepad, or both can use separate gamepads.

## Versus

Versus is still in development. It has its own Xbox 360 executable and a separate recompilation target, `ao40mp.exe`.

## Settings

Use the launcher, the game's Options menu or **F1** to change settings. The port reads these files from `settings\` next to the executable.

| File | Settings |
| --- | --- |
| `hardware.toml` | Window, display and renderer startup options |
| `graphics.toml` | Resolution, aspect ratio, frame rate and graphics effects |
| `mapping.toml` | Keyboard and gamepad bindings, mouse aiming and local input devices |
| `audio.toml` | Volume and subtitles |
| `online.toml` | Network mode and co-op settings |

## Building

Install Visual Studio 2022 with the C++ tools, LLVM/Clang, CMake 3.25 or later, Ninja, Git and Python. Put the Windows x64 ReXGlue package in `port\rexglue\win-amd64` with the port's patched `rexglue.exe` in `bin\`. Put the extracted disc files in `port\assets\` and place the TU3 `default.xexp` alongside the original `default.xex`.

Run from the repository root in PowerShell.

```powershell
powershell -ExecutionPolicy Bypass -File .\sdk_changes\apply.ps1
& .\build.cmd sdk
& .\build.cmd codegen
& .\build.cmd
& .\launcher\build.cmd
```

The game builds to `port\out\build\win-amd64-release`. The script copies the modified `rexruntime.dll` there. The launcher builds to `launcher\bin`.

For debug symbols, run `& .\build.cmd pdb`. To generate the experimental Versus target, put `AO3MPGame-XeReleaseLTCG.xex` and its TU3 `.xexp` in `port\assets\`, then run `& .\build.cmd codegen-mp` before the regular build.

## Known issues

- Minor graphical artifacts may occur at random moments. 
- Upon first launch, the game requires some time to compile shaders. 
- Some menu and HUD elements display incorrectly in a 21:9 aspect ratio. 
- Incorrect keyboard prompts are displayed during loading screens. 
- Graphical artifacts may appear on the co-op partner's screen at certain points in the game.
- Mouse controls do not work properly in the shop menu. Please use keyboard controls as a temporary workaround.
## Reporting bugs

Include the port version, what you did before the problem appeared and the matching `logs\ao40recomp_*.log` from the game folder. For a graphics issue, include `native_gpu.log` if available.

This is a fan project. Electronic Arts is unaffiliated with it. Releases require your own copy of the game.
