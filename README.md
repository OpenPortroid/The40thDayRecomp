# Army of Two: The 40th Day recompilation

A ReXGlue port of the Xbox 360 game (`port/`) and its Windows launcher (`launcher/`, see
[launcher/README.md](launcher/README.md)). Online co-op: [port/docs/online_coop.md](port/docs/online_coop.md).

The port is the game with **Title Update 3** (version 0.0.3.2): `port\assets` needs the disc's `default.xex` and
`default.xexp` from the TU3 package `TU_12K226O_0000008000000.00000000000O2`. The DLC (Chapters of Deceit) works only
with it. See [port/docs/tu3.md](port/docs/tu3.md).

## Building

```
build.cmd           release build of port\ (port\out\build\win-amd64-release)
build.cmd sdk       rexruntime.dll from sdk\, after changing the SDK
build.cmd pdb       release with debug symbols
build.cmd codegen   regenerate the recompiled code from port\assets\default.xex patched by default.xexp (TU3)
launcher\build.cmd  the launcher (launcher\bin)
```

This game has its own ReXGlue SDK, apart from the first game's port (`ArmyOfTwoRecompilation`): the two build and
change their SDKs on their own. `sdk\` (not in git) is the SDK's source with this game's changes, kept in
`sdk_changes\files` (see [sdk_changes/README.md](sdk_changes/README.md)); `powershell -ExecutionPolicy Bypass -File
sdk_changes\apply.ps1` makes it on a new machine, `tools\sync_sdk_changes.ps1` brings edits back into `sdk_changes`.
`port\rexglue` (not in git) is the ReXGlue release the port builds against, with the modified codegen `rexglue.exe`.

**The game needs the modified `rexruntime.dll`**, not the stock one the CMake build copies next to the exe. The stock
runtime has no `rex_input_keyboard_user` / `rex_input_set_mouse_look` exports and no `mnk_mouse_to_stick`, so native
mouse aiming does nothing, and it has none of the online emulation. `build.cmd` copies the one from
`sdk\out\win-amd64\Release` after the build and fails if it cannot (the game running, or not built yet: `build.cmd sdk`).
Check: the modified one is about 10.5 MB, the stock one 9.9 MB.

A build can link while the game runs (the old exe is renamed to `ao40recomp.running-*.exe`), but then the running game is
still the old one: restart it.

## Known problems

- **Skipping cutscenes can leave the level half loaded.** After a skip (`ao2_skip_cutscenes`, `ao2_skip_unskippable`,
  both on in the launcher by default) whole parts of the level were not drawn - floors, walls, distant buildings, a grey
  void instead - while their collision mostly stayed (the partner walked on the invisible floor; once the player fell
  through the world). Playing without the skip fixed it. Not fixed in `src/cutscene_skip.cpp` yet. Suspects: the matinee
  skip marks *every* playing matinee skippable and sends `CANCELMATINEE`, and the skip key (Enter / Space) is also A
  in game, so a press during play reaches gameplay matinees too (the key path does not check `bCinematicMode`, only the
  automatic one does); and a cinematic cut short may never run its own level streaming / visibility steps.
- **Mouse buttons do nothing as triggers in the menus.** While a menu screen is up, `src/menu_mouse.cpp` clears the
  triggers when a mouse button is down (LMB is RT, RMB is LT in game) and RMB is B (back), so menus that page with
  LT / RT (Customization) cannot be paged with the mouse. Use the gamepad or bind a key to RT as well.
- **Clicking menu items** works on the title screen, the screens that keep their items in
  `_root.screen.mHighlightGroup` (main menu, campaign, options, controls, cheats, extras, concept art, the EA account
  screens), the save slots (`F13_Save`), the masks (`F12_Appearance`: the presets, their scroll arrows, the custom
  masks) and character selection (`F15_CharacterSelection`: pointing at a character switches to it, a click on a
  settings row steps its value). On every screen the button prompts at the bottom (A SELECT, B BACK...) click as their
  button. The Scaleform movies have no mouse handlers of their own: `src/menu_mouse.cpp` hit-tests the items' clips,
  puts the screen in the state its pad handler would for the item under the cursor, and a left click presses the pad
  button that triggers it. Video settings, chapter selection and the online lobby have only the prompts.

## How the mouse is split between menus and game

`src/menu_mouse.cpp` lets the cursor go (`rex_input_set_mouse_look(0)`) while a menu is up, and native aiming
(`src/mouse_aim.cpp`) only takes mouse movement while the cursor is captured. A menu is a Scaleform movie of
`AO3MovieType` 1 (the menu screens: `F00_TitleScreen`, `F01_MainMenu`, `F03_Options`...); 2 is the transitions. The
in-game HUD is a Scaleform movie too: counting every movie as a menu kept the cursor free in game, so the camera never
turned. On top of that, while the game updates the player's look (`UpdateLookingAction` in the last 250 ms) it is never a
menu.

## The F1 menu and achievements

F1 (`ao2_debug_menu_key`) opens the port's menu, laid out like the first game's port's: a bar of sections over a sheet
(a click, `1`-`6`, Tab / Shift+Tab), `src/debug_menu.cpp`. Graphics, Controls and Game are rows of choices and sliders
over the port's cvars (they last until the game is closed; `settings\*.toml` and the launcher keep the lasting ones);
Co-op has the session, the teleport and the co-op start checkpoint; Debug has the checkpoints, the cheats and UE3's
console; Achievements lists every achievement with its icon, score and unlock date. The menu is in Russian when the
game is, otherwise in English. There is no gamepad navigation in it yet (the first game's menu has it).

`src/achievements.cpp` gives the runtime the game's 50 achievements in the game's language (Russian is the port's own
table) and adds those of the installed content packages (Chapters of Deceit: 8 more, from the package's `spa.bin`),
which the title's own list lacks. An unlock shows a notice at the bottom of the screen with a short sound
(`ao2_achievement_notices`, `ao2_achievement_sound`); Game > Achievements in the menu plays a test one. Unlocks are in
`<user data>\achievements\454108D8.toml`.

## Utility drive

Signed in online (the modified runtime) the game mounts the utility drive and opens files on `cache:\`
(`AO3Global.ini`). The SDK registers no device for it on purpose, so the port mounts a host folder,
`<cache root>\utility` (`Documents\ao40recomp\cache\utility` by default), as `\UTILITY`. Not under `\Device\Harddisk0`:
the SDK's null device there takes every path below it.

## Custom masks

The mask editor (in the repository ArmyOfTwoOpenPortroid, `ao2/www/masks/`) is a replacement for the mask creator that
was on armyoftwo.com: shapes, text and pictures on the mask (or the multiplayer shoulder pad), laid over shading averaged
from the game's own presets, with a 3D preview. The preview shows the game's own mask mesh once `tools\mask_mesh.py <pid>`
has taken it from the running game (Masks menu open) into that folder's `mask_mesh.js`; the mesh is EA's, so that file
is not in git, and without it the preview is an approximate head with the game's UV layout.
Open it on the OpenPortroid site (`/masks/`, the button on the main page), or run its `serve.cmd`; writing into a folder needs Chrome / Edge / Helium and an https or `localhost` page. Press
*Подключить папку игры* and pick `port\assets`. The site only hosts the page: masks go into the player's own folder.

- **Custom slots** (the Masks menu's five slots under the presets): the site writes
  `assets\CustomMasks\custom_mask_N.png` (256 x 256 RGB) and `custom_mask_N_thumb.png` (64 x 64). The game took these
  from EA's locker; `src/mask_locker.cpp` serves the folder as that locker on `127.0.0.1:18132` (FESL's `GetLockerURL`
  points there), so X (*Refresh custom masks*) in the menu loads them. The Masks menu needs the online sign-in
  (`ao2_coop_server = true`, or a host). A partner's custom mask (the game asks the locker for the partner's persona)
  comes from the partner's game through the presence service (`coop_invite.cpp` MLISTQ / MGETQ): straight, or over
  the OpenPortroid relay, which passes the packets on and keeps nothing.
  The character selection screen shows a custom mask only from the game's own cache of downloaded masks
  (`cache:\AO2Logos.ini` and `.ful` / `.tmb` files, `<cache root>\utility`): at startup `mask_locker.cpp` writes the
  folder's masks there, `utility_drive.cpp` lets the game use that drive (its own `XMountUtilityDrive` fails under the
  emulated kernel), and a download asked for in the front end is marked as the front end's, so it is not dropped.
  In-engine cinematics are played by actors of their own; `cinematic_masks.cpp` puts the players' masks on their Salem
  and Rios while a matinee plays (not yet in the scene where the masks are taken from the bin; never in the movies).
- **Over a preset** (`AO3Game` / `AO3MPGame` `CustomLogos\preset_logo_*`, `shoulderpad_*`): the original goes to
  `CustomLogos\_mask_creator_backup`, `Xbox360TOC.txt` gets the new size and SHA-1, *Вернуть оригинал* puts it back.
  Shoulder pads only have this way (their custom slots in multiplayer are not served).

## Debugging

| What | How |
| --- | --- |
| Native mouse aiming | `--ao2_mouse_debug=true` → `mouse_aim.log` |
| Menu detection, the movies up | `--ao2_menu_mouse_debug=true` → `menu_mouse.log` (`[playing]` = the game turns the camera) |
| Cutscene / movie skipping | `cutscene_skip.log` next to the exe |
| One frame of the native renderer | create `capture.trigger` in the exe's folder → `frame_trace.txt` (every draw; skipped draws with the reason) |
| Several frames in a row | `capture.trigger` with `frames N` in it → `frame_trace_<frame>.txt` for each, text only (a glitch in one frame of many) |
| Custom masks (locker requests) | `mask_locker.log` |
| Occlusion queries | `--ao2_native_gpu_occlusion_queries=false` reports every query as visible |
| Game log | `logs\ao40recomp_NNN.log`; `native_gpu.log` for the renderer |

Logs of the stock and the modified runtime differ at a glance: only the modified one logs `[net]` lines.
