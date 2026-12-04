# Army of Two: The 40th Day launcher

`bin\ArmyOfTwo40thDayLauncher.exe` is a single file and needs only .NET Framework 4.x (built into Windows 10/11).
Put it next to `ao40recomp.exe` (or set the game path in the launcher itself). Started from `launcher\bin` of this
repository it finds the build in `port\out\build\win-amd64-release` by itself.

It is the first game's port's launcher (ArmyOfTwoRecompilation\launcher) adapted to this game: the same screens,
look and code, with this game's executable, files, settings and art.

- The look (`src\Skin.cs`): the first game's launcher layout (the art behind rounded panels of dark glass, sentence case
  in Segoe UI) in the tones of this game's art — dark red-brown ink, warm grey paper for the main button, a rust accent.
  The art and the logo are baked into cached backdrops, so a repaint takes a few milliseconds (`--bench=<file>` measures
  it per screen).
- Two screens. **Main**: the art over the whole window; the version at the top right (click: the update window when
  there is one, else the patch notes), the logo, then Play with Settings and Exit under it; the time played and the
  achievements (the icons of the latest unlocked, a bar, unlocked / all; click: Achievements) at the left, the network
  switch (OpenPortroid / Steam; a LAN setting left from before becomes OpenPortroid) above the Discord / GitHub links
  at the right. **Settings**: the Graphics,
  Controls, Keyboard, Gamepad, Split-Screen, Network, Advanced and Achievements sections at the left, the rows in the
  middle, the row's
  description at the right; Back returns to the main screen. A section longer than the panel scrolls (wheel, or by
  moving the selection).
- **Graphics**: the launcher's language, display mode, window size, monitor, aspect ratio (`ao2_aspect_ratio`), render
  resolution (`ao2_native_gpu_resolution_scale`), FPS limit (`ao2_fps_target`) and FPS counter (`ao2_fps_overlay`).
  **Controls**: mouse aiming (`ao2_mouse_aim`, `ao2_mouse_sensitivity`, `ao2_mouse_zoom_sensitivity`,
  `ao2_mouse_invert_y`, `ao2_mouse_stick_sensitivity`). **Advanced**: cutscene skipping (`ao2_skip_cutscenes`,
  `ao2_skip_unskippable`), god mode (`ao2_god_mode`), extra arguments, folders, installation, desktop shortcut.
- **Keyboard / Gamepad** (`src\BindPages.cs`, `src\Bindings.cs`): every key of the runtime's `keybind_*` and every gamepad
  button of `padbind_*` (plus the sticks swapped / inverted), with the defaults of `port\settings\mapping.toml`. Enter or
  a click waits for the key or mouse button (with Shift / Ctrl / Alt: a combination; a modifier let go alone binds
  itself), → or + adds one more key, Delete or × clears; a gamepad row takes ←→ or a press on an Xbox controller. All
  bindings go to the game as flags (`none` = nothing bound).
- **Split-Screen**: on/off, both gamertags (`--user_gamertag_2`) and each player's devices (`--input_player1/2`), picked
  from a drop-down list of the keyboard and the gamepads connected now (`src\Devices.cs`). Off, every device is player 1's
  and nobody else signs in (`--max_local_users=1`).
- Game files are not changed: settings go to the game as command line flags, which take precedence over
  `settings\*.toml` (`hardware.toml`, `mapping.toml`, `online.toml`). The launcher keeps its own settings in
  `ArmyOfTwo40thDayLauncher.ini` next to itself (in `%APPDATA%\ArmyOfTwo40thDayLauncher` when that folder is read-only).
  `--dump-args=<file>` writes the command line the launcher would start the game with.
- **Co-op: the role is chosen automatically.** On Play the launcher looks for a host on the local network for about a
  second (UDP broadcast to port 18490, answered by the host's game: `StartDiscoveryResponder` in `port\src\ea_server.cpp`;
  works over Radmin VPN too). If one answers the game starts as the partner (`--ao2_coop_host=<ip>`), otherwise as the
  host (`--ao2_coop_server`). The second player presses Play a few seconds after the first player's game has started,
  then in the game: Campaign → Online Private Co-op (the host invites, the partner accepts with F6) or Online Public
  Co-op (see `port\docs\online_coop.md`). If the host is not found (over the internet, for example), enter its address
  in Network → Host IP. Network → Player name is `--net_gamertag`. The discovery packet is the first game's ("AO2D"), so
  a host of either game answers it.
- **Achievements** (`src\Achievements.cs`): the game's 50 and those of the installed content packages (Chapters of
  Deceit), section by section with the progress of each, in the launcher's language. The names, descriptions and icons
  are the game's: it writes them to `Documents\ao40recomp\cache\achievements` (`catalog.tsv`, `icons\`) when it starts
  (`port\src\achievements.cpp`); the unlocks are `Documents\ao40recomp\achievements\454108D8.toml`. Also: unlock notices
  (`ao2_achievement_notices`) and a reset (the old list is kept as `454108D8.toml.reset_<date>`). A locked achievement
  whose description the game hides (the secret ones) shows the game's teaser; a click on it (or Enter on the row) shows
  the real description, another click hides it again.
- **Time played** (`src\Playtime.cs`): the game does not count it, so Play also starts a tracker (a copy of the launcher
  in `%TEMP%\AO40LauncherTracker`, `--track=<pid>`) that waits for the game and adds its time once a minute to
  `ArmyOfTwo40thDayLauncher.playtime` next to the ini. Only games started from the launcher count.
- One player data folder, the game's usual `Documents\ao40recomp` (`src\UserData.cs`); the launcher has no profiles.
- Controls. Main screen: ←→/↑↓/Tab select, Enter/Space press, Esc quit; gamepad: D-pad/stick, A/Start, B quit.
  Settings: ↑↓ row, ←→ value, Tab/Shift+Tab/PageUp/PageDown/Q/E tabs, Enter/Space select, Esc back;
  gamepad: LB/RB tabs, A select, B back.
- **Installing the game** (`src\Install.cs`, `src\InstallScreen.cs`). A release has no game files: when
  `assets\default.xex` (checked by SHA-1: the disc executable this build is recompiled from, title 454108D8, media
  44388CF4) and `assets\AO3Game\CookedXenon` are not there, Play is replaced by the install screen. The user chooses (or
  drops on the window) their own disc image `.iso`, Games on Demand package or `default.xex` of an extracted folder and,
  optionally, DLC packages; the launcher works out which is which. Disc images (XDVDFS, as `tools\xiso.py`) and folders
  are read by the launcher itself; Games on Demand and DLC packages (STFS) by `ao2_install.exe` next to the game or launcher.
  The port builds the helper from `port/tools/ao2_install.cpp` against rexruntime. The game is copied to `assets.tmp`
  (without `$SystemUpdate`) and moved to `assets` only after it has been checked; DLC goes to
  `Documents\ao40recomp\0000000000000000\454108D8\00000002\<package>`. A desktop shortcut is created after the
  installation (can be turned off). Later: Settings → Advanced → Game files and DLC. `--install=<log> --src=<path>[;...]`
  installs without the window.
  **Title Update 3 is required**: the build is recompiled from the disc's `default.xex` patched by TU3 (the runtime
  applies `assets\default.xexp` as it loads the executable), and the DLC needs it. The install screen has a row for it:
  the retail package `TU_12K226O_0000008000000.00000000000O2` (SHA-256 checked) or its extracted `default.xexp`
  (SHA-1 checked). The launcher reads both directly. The patches go to `assets`. Another title update is refused.
- **Updates** (`src/ReleaseCatalog.cs`, `src/Updates.cs`). The launcher lists GitHub Releases by channel. Open the
  version menu to view release notes or choose a version. Releases package the game for AVX1 and AVX2 and include
  a matching launcher. The launcher verifies the SHA-256 digests before installing both executables. The installed
  version, channel and CPU variant are recorded in `ao40recomp.version`.
  - **Releasing**. Use `python tools/release.py release <tag>` from the repository root. The release tool includes
    `ao2_install.exe` when present in the build output. See [Release tools](../tools/AGENTS.md) for publishing and
    verification commands.
  - **Testing**. Use `--check-update=<file>` to record the update decision and `--pretend-no-avx2` to test AVX1
    selection. For a test repository, use `--repo=owner/test-repo`. Private repositories require
    `AO40_GITHUB_TOKEN` with Contents read access.

- **Mask Creator** opens the bundled editor in a separate window. The editor connects to the selected game's `assets`
  folder automatically. Select a slot and press the save button to write it to the game. This window uses the Microsoft
  Edge WebView2 Runtime. The 3D preview reads the mask geometry and UVs from the installed campaign's `Startup_int.xxx`.

Build with `build.cmd` (Roslyn from Visual Studio / Build Tools, or the csc that ships with Windows). The build embeds
the editor and its dependencies in the launcher EXE. It uses the pinned WebView2 SDK from Visual Studio when available
and restores it from NuGet otherwise. For an offline build, `AO40_WEBVIEW2_SDK` can point to a directory containing the
SDK's Core and WPF assemblies and the x64 `WebView2Loader.dll`.

The pictures in `res\`:
`bg.jpg` / `bg_dim.jpg` by `tools\make_assets.py <art>` (the 1920×620 cover art, cropped at the sides to the main
screen's 2.5:1 art band, and to the window's shape and blurred for Settings), `logo.png` by `tools\cut_logo.py <logo>`
(cuts the black background out; drawn 300 px wide over the buttons, on the dark end of the art's fade), `app.ico` is the port's `port\src\bin_ico.ico`. Debug: `--snapshot=<png>` with
`--screen=settings|install`, `--tab=<n>`, `--sel=<n>` renders a screen to a file.

## Problem reports

Use **Report a problem** on the main screen or Settings → Advanced. Add an optional message and choose whether to include the latest crash and hang dumps; Send report collects recent game and launcher logs and uploads the report to OpenPortroid over HTTPS. Logs and dumps may contain personal data. Large or unreadable files may be skipped or shortened to fit the upload limit; the result reports how many. The report ID can be shared with the support team.

When a game launched from this launcher crashes, a separate watcher offers to send a crash report even if the launcher was closed. If the watcher could not show it, the next launcher start recovers available crash reports. A game launched directly is checked for its crash file at the next launcher start. No report is sent until the player chooses Send report.
