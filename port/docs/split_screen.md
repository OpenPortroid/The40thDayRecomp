# Split-screen (campaign)

## Update 2026-12-18

Player 1's poll checks the join deadline on every screen. After the 700 ms sign-in delay, the campaign
screen has five seconds to trigger the start. A timeout restores all devices to player 1 and leaves player 2
signed in. On normal return to the menu the delay is 200 ms if F13 was seen, otherwise three seconds.

The same poll now reads the top menu and shop owner even when neither player has a keyboard. A missing
shop property is queried again after five seconds. The shop temporarily overrides the underlying menu's
opener for button prompts. Synthetic checks passed. Physical input and in-game prompts still need verification.
See [S1 and S2](open_issues.md#input) for the test matrix.

## Earlier investigation

State on 2026-11-15. Split-screen works through to a level: the device window, the game's own flow without
its "Player 2, press A" prompt, each player on their own device, per-player button pictures in the level.
Two problems are still open (see "Open").

## How it goes

1. Campaign Mode (`AO3Screens.F02_Campaign`): A on the item labelled "Кооператив на одном экране" /
   Split-Screen is kept from the game (`menu_mouse.cpp`: `CampaignSplitPress`, from `OnPadPoll` when player 1
   has the keyboard, from `PlayerOnePoll` when player 1 is on a gamepad). Only player 1's press opens the window;
   player 2's Enter is theirs.
   - The item is found by its label (`ItemLabel`: `text_txt` on the item clip or a depth under it/`moveable`);
     labels are CP1251 bytes on Latin-1 code points. Every A there logs all labels (`split_join: A on Campaign
     Mode item ...`). The group order matches the screen: 0 Solo, 1 split-screen, 2 private online, 3 public online.
2. The window (`split_join.cpp`, port window via `ao2::menu::OpenWindow`): player 1 then player 2 press anything
   on their device. Pads are read with `rex_input_pressed_pads` (runtime); the port's modal block on pads is
   lifted for that read only (`ao2::menu::ReadPadsHere`, `perf_host.cpp`). Esc / B takes the last player out.
3. Both in: `rex_input_split_players(1, keyboard_user, p1_pads, p2_pads)` gives the devices; the runtime signs
   player 2 in (log: `local users signed in: 1 -> 3`).
4. 700 ms later, on player 1's poll with Campaign Mode on top (`PlayerOnePoll` -> `split::StartDue`), the port does
   what the screen's `AssignP2ControllerInputHandler` does on player 2's A, so the screen's `ASSIGN_P2_CONTROLLER`
   state (the join prompt) is never entered:
   - `flash.external.ExternalInterface.call("SetControllerId", 1, 1)` - player index 1, controller id 1. With the
     id left out the game took it for a profile change and went back to the title screen.
   - `_root.screen.mMap.setValue("gameMode", "splitscreen")`
   - `_root.screen.goToScreen("AO3Screens.F13_Save")`
5. Main menu or Campaign Mode on top for 3 s (`split::OnTopScreen`), not while the window is open or the start is
   pending: `rex_input_split_players(2, 0, 0xFFFFFFFF, 0)` - player 1 has the keyboard and every pad, player 2
   stays signed in on the NOP stand-in. Player 2 is never signed out: the front end has
   `SetGoBacktoTitleOnLoginChange(true)` and a sign-out sends it to the title screen ("Вы сменили профиль игрока").
   A brief main menu between Campaign Mode and the save screen did exactly that before the 3 s wait.

The F02 ActionScript was read from the running game: `gfxscan.py <pid> PressAToJoin <dir>` (scan guest memory
for `GFX` headers whose file contains the word) and a small AVM1 disassembler (both were in the session's
scratchpad, not kept; easy to redo with `tools/guestbase.py`). Useful facts from it: button trigger of item 1 calls
`PerformSecondControllerCheck` (only counts controllers, `GetNumConnectedControllers` >= 2), then on Xbox
`GoToState(ASSIGN_P2_CONTROLLER)`; `initGUI` sets `mReceiveInputFromAllControllerIds = true`.

## Button pictures

- In a level (`keyboard_prompts.cpp` `SplitRegions`, renderer `GuestPicture` / dual texture table): a replaced
  picture is drawn twice, scissored to each half - ours (keys) in the keyboard player's half, the guest's own
  texture in the other. The 40th Day splits side by side, player 1 on the left (assumed; matched the screenshot).
  Only while `split::Playing()` and no menu is up (`menumouse::MenuUp`).
- A whole-screen menu in split-screen (pause, shop): the pictures of the player who pressed last when it came up
  (`split::LastPresser`, fixed until the menu goes). Pad presses: button edges on that player's poll
  (`input_script.cpp`). Keyboard presses: the runtime's `rex_input_key_presses` (key / mouse button downs, no
  auto-repeat), because action keys such as the shop's are no pad buttons.
- Live keyboard / gamepad switching outside split-screen already existed (`rex_input_last_input`).

## Mouse

`mouse_aim.cpp` `TakesMouse`: the mouse turns the camera of the player with the keyboard, also player 2
(`ControllerOf(base, KeyboardUser())`). Before, player 2's mouse fell back to the right stick (much slower).

## SDK (rexruntime) additions, in `sdk_changes/files`

- `device_assignment.cpp`: `rex_input_split_players(on, keyboard_user, p1_pads, p2_pads)` (ported from the first
  game, ahead of every other assignment; `on` 2 keeps player 2 on the NOP stand-in).
- `input_system.cpp/.h`: `InputSystem::PressedPads`, `rex_input_pressed_pads`, `g_input_system`;
  `NoteKeyPress` / `rex_input_key_presses`.
- `mnk_input_driver.cpp`: counts key downs (not repeats) and mouse button downs.

Build: `build.cmd` then `build-sdk.cmd` (PowerShell), the game must be closed (the exe is locked).

## Open

1. **Shop pictures** (log 259, 2026-11-16): the choice by the last presser was right for every menu that counted
   as one, but the shop showed the gamepad's pictures for the keyboard player. Taken to be: `MenuUp` is false in the
   shop because the keyboard player's camera goes on turning (`PlayerInControl`), so the halves stayed on. In
   split-screen the shop now counts as a menu whatever the camera does (`menu_mouse.cpp` `OnPadPoll`, log line
   `split_join: menu screens [...]`). Log 260: that alone was not it - the last press before the shop can be the
   other player's (player 1's A 0.9 s before player 2's shop). The shop's player is now read from the game:
   `AO2PlayerController.WeaponCustomizationManager` (+2300) has `CustomizationMovie` (+436) only for the player
   whose shop is up (seen with ue3probe: PC_5 -> LocalPlayer_1, ControllerId 1). `menu_mouse.cpp` `FindShopOwner`,
   used by `keyboard_prompts.cpp` over the last press. Built 2026-11-16, not run yet.
   Before: still the gamepad's even when the keyboard player opens it. Not known why: the shop was not
   opened in the logged run. Suspects: the shop is not `MenuUp` in split-screen (`PlayerInControl` of the other
   player), or the shop opens in one player's half and the halves' scissor path applies, or the key press is not
   counted before the menu comes up.
2. **Gamepad after backing out**: log 259 shows the pad's presses on player 1's poll right after the reset and
   player 1 choosing the pad in the window again - looks fixed, not confirmed. Before: player 1 on the keyboard, player 2 on a pad, back out to Campaign Mode: the pad
   still does not work for player 1, although the reset ran (`split_join: main menu, player 1 has every device
   again`) and the runtime reassigned (`input devices: ...`). The SDK's split mode 2 gives user 0 the keyboard,
   the NOP and every pad, which looks right; whether the pad's buttons reach user 0 is not known.

Diagnostics for both are built (2026-11-16; the committed version did not compile) but **not run yet**:
- `split_join: poll of user U (connected ..): new buttons XXXX, keyboard user K` - every new press per player while
  split-screen is on and for 60 s after the reset;
- `split_join: last press now player N's`;
- `keyboard_prompts: split-screen menu opened, last press player N, keyboard user K: keys|gamepad` and
  `keyboard_prompts: split-screen halves on|off (menu up ..)`.
Next step: build, run once with (1) player 1 keyboard / player 2 pad, back out to Campaign Mode, wait 3-4 s, press
the pad; (2) in a level open the shop as the keyboard player; read `logs/ao40recomp_N.log`.
