# Port settings in the game's options menu

The code is in `port/src/menu_settings.cpp`; the file's header comment describes the mechanism. This file holds
the state of the work and what is still to be done.

## Shared settings (27.11)

- The launcher, the game's options and F1 share display and mouse values in
  `settings/graphics.toml` and `settings/mapping.toml`. The launcher reloads them
  when it regains focus and before launching the game. The launcher's INI supplies
  fallbacks for keys missing in the game files.
- Both in-game menus also share effects and sound. F1 saves its mouse controls and
  subtitle size. All editors update only the keys they change, keeping other keys
  and comments in the file.
- Display controls share the same render-scale range and FPS limit. The
  30 FPS lock, VSync and the three counter modes are available on all three surfaces.

## Done (16.11)

- Main menu → «Настройки» (`AO3Screens.F03_Options`) has the items ВИДЕО, УПРАВЛЕНИЕ, **ЭКРАН**, **ЭФФЕКТЫ**,
  ЗВУК, МЫШЬ. All seven fit: the list moves up half a step for each item past four.
  - ЭКРАН:
    - render resolution: 720P…2880P = `ao2_native_gpu_resolution_scale` 1…4;
    - aspect ratio: `ao2_aspect_ratio`, applied after a restart;
    - FPS limit: `ao2_fps_target`, also sets `ao2_fps_unlock`;
    - FPS counter: `ao2_fps_overlay` 0/1/2;
    - VSync.
  - ЭФФЕКТЫ:
    - anti-aliasing: `ao2_antialiasing` 0 off / 1 game / 2 FXAA;
    - AO: `ao2_ambient_occlusion` 0..2;
    - depth of field: `ao2_depth_of_field`;
    - motion blur: `ao2_motion_blur` 0..2;
    - field of view: `ao2_fov` 50..120.
  - Pages are opened on the control settings screen (`F04_ControlSettings`), which shows the port's rows. When the
    screen is left with A, the values go to `port\settings\graphics.toml`. F1 → Графика writes the same keys
    (`debug_menu.cpp`, `SaveGraphicsWhenChanged`).
  - Launcher: `Game.ImportGameSettings` (`launcher/src/Game.cs`) takes aspect / render_scale / fps / fps_overlay from
    `graphics.toml` (and the mouse settings from `mapping.toml`) when the file is newer than the launcher's settings.
    So the launcher's flags do not overwrite what was set in the game.
- `gfx_script.h` `InvokeN`: the argument count was lost, because `guest::Call` zeroes r7. As a result
  `createTextField` did not work, and the pages had no titles. Fixed: the count is passed as Call's r7 argument.
- All of this was checked in the test window (main menu, ЭКРАН and ЭФФЕКТЫ pages, titles), without saving.

## The same pages in the pause menu (16.11)

The pause menu's settings are separate movies:

| Pause menu | Main menu |
| --- | --- |
| `AO3InGameScreens.G07_Options` | `F03_Options` |
| `AO3InGameScreens.G08_ControlSettings` | `F04_ControlSettings` |

The code is the same apart from the sounds (`Play_UI_PauseMenu_*`) and the places below. The AS dumps are in
`work/menu/as/` (`G07_Options*.txt`, `G08*.txt`, `G10*.txt`), made with `tools/loc/as2dis.py` + `as2pseudo.py` from
`port/assets/AO3Game/CookedXenon/AO3InGameScreens_SF.xxx`. The sprite tree of a movie (names, depths, translations,
edit texts) can be printed by walking the DefineSprite/PlaceObject tags of `gfx.movie_bytes`: that is how the
differences below were found.

G07 items (constants `kVideo=0, kControl=1, kStorage=2, kReport=3`): each is the `moveable` of its own holder
`_level0.resizableLeft_(i+2)`; storage is hidden on PS3 (`mIsPS3`), report only shown when `CanReportOnlinePlayer`.
- `g_pause` comes from the movie name; `VideoItem()` is 0 in the pause menu, 1 in the main menu.
- `ItemsMake` drops storage, copies the holder and keeps `inner = ".moveable"`; the list is not moved.
- A G07 item's label sprite (`text_txt`) is at depth **-16381** (-16383 is the flicker sprite, -16379 the `>`).
- G08 has the same names as F04 (`mcSettings.buttons.mMenuItem0..5_mc`, `text_mc.text_txt/value_txt`,
  `optionsMeter_mc.mask_mc`, rows 3-4 meters) but other places: `RowLayout` per screen (`kPauseLayout`: first row
  -182.95, value step 40.6, value→meter 27.1, meter step 74.65). A page that would reach the help bar starts up to 90
  higher (`room`, `max_lift`): МЫШЬ is lifted.
- G08's arrow at the pad picture is `_level0.mcSettings` depth -16381 (a square turned 45°), not F04's -16310.
- G08's title (`resizableLeft_1.moveable`) is built as a G07 item: no red dot; `PageTitleFollow` writes the nameless
  field (depth -16383 of the text sprite at -16381) each poll, since the sprite is placed anew on frames 37/46/79.
- G08 rows have no backing shape out of their highlight and their fields' boxes reach below the text: the cursor
  takes a row by bands in the row's own space (`kPauseValueTop/MeterTop/RowLeft/RowRight`), not by `hitTest`.

The highlight handover between the game's items and the port's (both menus):
- On the options screen up / down are always the port's (stripped from the screen, the stick too): the port steps
  its items and the game's (the group's own `highlightPrevious/NextControl`, `mCurrentSelection` kept), with its
  repeat (`g_presses`: 350 ms, then every 140 ms). So a held direction goes on across the handover. Before, the
  screen stepped its own items and a held press handed over stopped (kept from the screen until released by
  `g_strip_held`, which is still there for A). Earlier still, without `g_strip_held`, the held press handed back up
  reached the screen on the next pad poll and stepped once more ("a lost press"; the old "input lags" note).
- Taking the highlight puts the game control's `Highlighted` state off (the group is left without a current
  control); up from the port's first item sets it on the last game item. Only playing `Unhighlight` on the clip
  (tried 16.11) left the state on, and the screen's view lit УПРАВЛЕНИЕ again under a cursor resting below it.
- The list goes round as one: up from the first game item shown goes to the port's last item, down from the
  port's last to the first game item shown (`FirstGameItem`: the main menu's control 0 is hidden, its ВИДЕО is 1).
  Before, the screen's own wrap went from ВИДЕО to its last (УПРАВЛЕНИЕ) and the port's last did not wrap.
  Checked 16.11 in both menus; holding up / down checked in the main menu.
- Back from a page the screen is still coming in (its highlight may not have played yet): all its items get
  `setState('Highlighted', false)` and the group is left without a current control.
- The cursor: where two items' or rows' shapes overlap, the lower one wins (`Mouse` looks from the bottom up), as
  `GroupItemAt` does for the game's items. F03's slanted items reach well above their text: taking the first hit
  gave the item above ("crooked hitboxes"). Checked 16.11 in the main menu (16:10 in the 16:9 window): a sweep
  down the items and down the ЭКРАН page's rows lights the one under the cursor.

Checked in the test window 16.11 (checkpoint `01_03`, pause → НАСТРОЙКИ, without saving): labels, all five pages
and their titles, ВИДЕО → the port's graphics page, B back to the item, pad up/down across the handover in both
directions, cursor hover/click on items and rows, a toggle by click put back by B. The main menu: only the cursor checked
(above); the pad handover there not run.

Labels shortened to fit the name field: «ВЕРТ. СИНХРОНИЗАЦИЯ», «АНИЗОТР. ФИЛЬТРАЦИЯ», «ПРИЦЕЛ ПО ЩЕЛЧКУ».
The value field (`value_txt`, F04 and G08 alike) is 87 wide at x 575.9, right-aligned: made for ВКЛ/ВЫКЛ, it cut
ПОДРОБНО / ОБЫЧНОЕ / СИЛЬНОЕ. `PageMake` widens it 110 to the left (`kValueWiden`); checked in the pause menu.
The SWFs' fields have no NoSelect flag, so a held left button selected their text in every menu (the shop too).
`menu_mouse.cpp` no longer sends the left button to GFx (only moves): the movies have no mouse handlers, the port
makes the clicks. Checked in the pause menu (no selection on a drag); the shop not run.

## Testing notes

- Test window: `python tools/run.py --ao2_start_checkpoint=01_03 --ao2_menu_mouse_debug=true` (the pid goes to
  `work/run/pid`). Input: steps in `work/run/input.script` (`start+ wait400 start- down a b ...`). Screenshot:
  `python tools/winshot.py <pid> <png>`.
- Take a screenshot before pressing A. The pause menu opens on ПРОДОЛЖИТЬ: НАСТРОЙКИ is 5 steps down
  (УДОСТОВЕРЕНИЯ is skipped); after B it returns to ЗАДАЧИ (4 steps). ВЫЙТИ is right below: never press A there.
- Cursor: `--ao2_menu_mouse_test_file=<file>` with `x y clicks wheel held` in 1280x720 frame pixels (a 1920x1080
  screenshot / 1.5); raise the click counter to click.
- Close the test window by its pid (`taskkill /PID`), never `run.py stop`: that ends every ao40recomp.exe.
- On the port's pages A saves to the user's real `port\settings\*.toml`. Leave tests with B only.
- Wait for gameplay by the line `H13_WaitingForPartner` in `work/run/menu_mouse.log`, and only then press start.
