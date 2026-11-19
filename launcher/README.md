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
  are read by the launcher itself; Games on Demand and DLC packages (STFS) by `ao2_install.exe` (the first game's port's
  `aot\tools\ao2_install.cpp`, built with rexruntime) next to the game or the launcher. The game is copied to `assets.tmp`
  (without `$SystemUpdate`) and moved to `assets` only after it has been checked; DLC goes to
  `Documents\ao40recomp\0000000000000000\454108D8\00000002\<package>`. A desktop shortcut is created after the
  installation (can be turned off). Later: Settings → Advanced → Game files and DLC. `--install=<log> --src=<path>[;...]`
  installs without the window.
  **Title Update 3 is required**: the build is recompiled from the disc's `default.xex` patched by TU3 (the runtime
  applies `assets\default.xexp` as it loads the executable), and the DLC needs it. The install screen has a row for it:
  the package `TU_12K226O_0000008000000.00000000000O2` (or a `default.xexp` taken out of it, checked by SHA-1). Its
  `.xexp` files go to `assets`; without them Play is replaced by the install screen. Another title update is refused.
- **Updates** (`src\ReleaseCatalog.cs`, `src\Manifest.cs`, `src\Updates.cs`): the launcher reads GitHub Releases and
  `versions.json` off the UI thread. Keep the standalone launcher release (`launcher-v<version>`) marked **Latest**.
  Stable game tags (`v<version>`) supply `ArmyOfTwo40thDay-v<version>.zip` for AVX2 and
  `ArmyOfTwo40thDay-v<version>-avx1.zip` for AVX. Discovered assets use GitHub's SHA-256 digest.
  `versions.json` remains available for fallback and other branches such as Experimental.
  - **The launcher** follows the release marked Latest, with `versions.json` as fallback. When its version differs, it downloads
    `ArmyOfTwo40thDayLauncher.exe` to `update.tmp`, checks the SHA-256, renames itself to `<exe>.old` (removed by the
    next start), puts the new one in place and starts it with `--after-update=<ver>`. A launcher started that way does
    not replace itself again on that start (no restart loop when the file and the build disagree). On a failure:
    RETRY, or LATER to go on with this one.
  - **The game.** The first start picks the branch (`game_branch` in the ini): the installed build's, else the first
    branch the CPU runs that has a version (main with AVX2, avx1 without). The installed build is
    `ao40recomp.version` next to the game (`branch = ...`, `version = ...`). When it is not the latest of the branch, a
    window offers the update; LATER sets `game_update_muted` and the launcher does not ask again until the game is the
    latest of its branch, while the version at the top right keeps `! v0.1 · Main · new: v0.2` (click: the window).
    The first start without `ao40recomp.exe` automatically downloads the newest game build for the CPU, then opens the
    game-file import screen. UPDATE downloads the branch's `.zip`, checks the SHA-256, unpacks it and copies it over the folder: the user's
    `settings\*.toml` and the launcher itself are kept, the disc's game files (`assets`) are not in the archive.
    Settings → Advanced: Game build, Game version (the latest or an older one: going back is the same installation; a
    build chosen older than the latest is not asked about) and INSTALL. A game found elsewhere (`game_path`, the
    repository's build) is left alone.
  - **Releasing**: publish the release as usual, then `python launcher\tools\release_json.py game --branch main
    --version 0.2 --zip <zip> --url <asset url>` (it first writes `ao40recomp.version` into the archive, so upload the
    archive after running it) and, for a new launcher, `release_json.py launcher --version <Updates.Version> --exe
    bin\ArmyOfTwo40thDayLauncher.exe --url <asset url>`; commit and push `versions.json`. `Updates.Version` must be
    the version written for the launcher. Publish launcher updates separately and mark them **Latest**. Publish game releases
    without changing Latest. For a private repository, sign in with `gh auth login` using an account with repository access.
    The launcher uses the active GitHub CLI login if anonymous access is denied. It also accepts an explicit
    `AO40_GITHUB_TOKEN` with repository read access and Contents permission.
  - Debug: `--manifest=<file or url>` (download URLs may be `file:///`), `--pretend-version=<ver>`,
    `--pretend-no-avx2`, `--check-update=<out>` (what the launcher would do), `--update-game=<log> [--branch=]
    [--version=]` (install without the window), `--update-ui=downloading|installing|failed[:<0..1>]` with `--snapshot`.
- **What's new.** The first start after the game was updated (`seen_version` in the launcher's ini differs from the
  installed game version) fetches the description of release `v<version>` from GitHub and shows it in a window; a click
  on the version at the top right shows it again. Debug: `--notes-file=<md>` with `--snapshot` renders the window from
  a file.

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
