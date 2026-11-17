# Title Update 3 and the DLC

The port recompiles the game as patched by **Title Update 3** ("Army of Two The 40th Day Title Update #3", title
454108D8, version 0.0.0.2 -> 0.0.3.2) instead of the disc executable. TU3 is needed for the downloadable content:
the game looks for `SP-TU3.DLC` in a content package, which the DLC **Chapters of Deceit** has; the disc executable
looks for `SP.DLC` and does not take it.

## Files

- `assets\default.xex` - the disc executable, unchanged (SHA-1 `ae7fe046...`).
- `assets\default.xexp` - from the TU3 package `TU_12K226O_0000008000000.00000000000O2` (STFS, LIVE, content type
  000B0000; SHA-1 `4de5c80b...`). ReXGlue applies a sibling `.xexp` when it loads the executable, in codegen and in
  the game ("XEX patch applied successfully ... new version: 0.0.3.2"), so the recompiled code and the guest image
  both are TU3. The game does not run without it: the code is TU3's.
- `assets\AO3MPGame-XeReleaseLTCG.xexp` - the package's other file, the multiplayer executable's patch; not used.
- DLC: each package extracted to `<user data>\0000000000000000\454108D8\00000002\<package file name>\` (the launcher
  does it; the runtime lists folders there, it does not mount STFS files). The game mounts it as `DLC0:`. Chapters of
  Deceit (`A7BCA783A617B312AE4752355B17C31A047B023A45`, 490 MB): checkpoints 08_xx and 09_xx, maps 09_map_* and
  10_map_*, its `Ini\0910DLC__*.ini` add the checkpoints to `CheckpointsList`.

Saves and the profile stay where they were (`Documents\ao40recomp`).

## What changed in the executable

TU3 rebuilt the engine: `.text` grew by 0x10B70 bytes, every section after `.rdata` moved (+0x1600 for `.pdata`,
+0x10000 for `.data` and on, by differing amounts inside), the image grew to 0x18C0000 bytes, the entry point is
0x82E98210. Of 68742 `.pdata` functions 65621 are the same in place, 500 more moved unchanged; about 1750 changed.

## Moving guest addresses: tools\tumap.py

Every guest address in `port\src`, `midasm_hooks.toml`, `default_functions.toml` and `tools\*.py` was moved by
`tools\tumap.py` (the two images from `tools\xexpatch.py`, which needs `tools\lzxdelta\lzxdelta.exe`, built from the
SDK's lzxd.c - the build line is in the source):

```
python tools/xexpatch.py port/assets/default.xex port/assets/default.xexp tools/image_tu3.bin tools/image_base.bin
python tools/tumap.py build
python tools/tumap.py apply [--write] port/src ...     # dry run without --write
python tools/tumap.py map 82EB04F0                       # one address
python tools/tumap.py diff 829F1D20                      # what TU3 changed in a function
```

- code: by the function it is in, when TU3 has it unchanged (`.pdata` lists aligned by code with lis/low-part
  address pairs and outside branch targets masked); a changed function by the calls that unchanged functions make
  to it (the `bl` at the same place); else by a unique match of the instructions around the address;
- data: by the code that refers to it (the images keep no relocation table: the lis / low-part pairs are found by
  following the lis registers through each function), else with its nearest neighbours.

`tools\image.bin` is now the TU3 image (the old memory dump of the disc version is `tools\image_disc_dump.bin`,
its function index `tools\fnindex_disc.pkl`).

By hand:

- `coop_checksum.cpp`: the bl Cast<PlayerController> in UWorld::Tick's hash loop and its return, 0x82A023E0 /
  0x82A023E4 (TU3 put a check before it, so the call moved within the changed function);
- `console_cmd.cpp`: the FString destructor, 0x82A9BD70 (the disc's 0x824028B0 is now another function);
- `d3d_packets.cpp`: the four `AO2_D3D_PACKETS(...)` addresses have no `0x` / `sub_` prefix;
- `game_constants.h`: image and code ends;
- `default_functions.toml`: entries without a TU3 counterpart dropped, then `tools\scan_missing_funcs.py --data`
  on the TU3 image added what it finds; it now also takes the `addi r3,r3,-N; b X` thunks of vtables that codegen
  joins to the thunk before them (a level of the DLC called one: "Call to invalid or unregistered function").

Hooked functions that TU3 changed, to keep in mind: the game thread loop (sub_82770FF8), UGameEngine::Tick
(sub_829B3D48), UWorld::Tick (sub_82A01888), the world's pause check, Cast<PlayerController>, the cutscene matinee
skip functions, the reload, and a few that only changed field offsets elsewhere (paired by shape).

Script-visible field offsets (Controller.Pawn, Camera.CameraCache, WorldInfo.TimeSeconds, ...) cannot change: the
script packages are the disc's. Native-only structures may have.

## movie_free.cpp

The rendering thread's FreeInternal of a deleted UCodecMovieBink crashed loading DLC levels (2 of 4 loads: write at
guest 0 in the allocator, the rendering thread in Free <- FreeInternal Execute). The fix from the stash
`autopilot-chapter1: movie_free fix WIP` is in, with TU3 addresses.

## Not done

- A full playthrough of the DLC chapters, co-op in the DLC (both players need TU3 and the same DLC).

## The DLC's text and subtitles

A package has loose copies of the disc's text (`Localization\INT\*.int`) and files of its own (`INT\AO2DLC.int`,
`Localization\DLC__*.int`); the game reads them over `Coalesced.int`, so with the package installed the Russian text
was English again. `game_language.cpp` (RussianContent) writes each with the Russian of `localization\rus\<name>` and
of `localization\rus\dlc\<file name>` (the strings only the package has) to `cache\localization\content\<package>`,
which the SDK mounts in place of the package's own files (`content_overlay_root`).

The chapters' voice lines (`VO_SCENE_9_*`, `VO_SCENE_10_*`, 299 of them) are in `port\subtitles\*.tsv`, made as the
disc's were (`tools\subs`, the master table `12_dlc.tsv`). The package's two movies have no speech.
