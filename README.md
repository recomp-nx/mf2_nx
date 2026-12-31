# MF2 NX
Static Recompilation of Mafia II for Nintendo Switch. Game was tested to the beginning of Chapter 3. After that expect heavy stuttering related to runtime shader compilation.

No game files are in this repository. 

## If you are using emulator, build included in zip may not work for you. Use mf2_for_emu.nro then instead of NRO included in zip!

If you want to contribute, you can send me `mf2_variants.txt`, `mf2_uam_paths.txt` and `pipeline_list.txt` from `mf2_nx/shaders` folder after playing some part of game, the best would be if you would send it after finishing whole game.

## Additions over the Xbox 360 release

A settings menu at the first start (smash A button after launching homebrew to show it again), with separate graphics settings for handheld and docked:

- Language: every language your game files have. Required disc may have one of two language sets: `English, German and Italian` or `English, French, Spanish`. Polish, Czech, Russian can be added from other release.
- Frame interval: 1 to 4 display refreshes a frame (2, the default, is 30 FPS; 1 is 60 FPS at 60 Hz)
- Resolution of the 3D scene: 1024x576, 1280x720 (the game's own, the default), 1600x900, 1920x1080
- Dynamic resolution (the default: down to 50% of the resolution)
- Anti-aliasing, one choice for both modes: off, original (the game's own, the default), SMAA or FSR 3.1
- Upscaler, one choice for both modes: bilinear, Lanczos (the default) or FSR 1
- The list of achievements
- Game archives: makes zstd copies of the game's archives for faster decompression, and can delete the originals afterwards (below)

Additional improvements:
- A popup when an achievement is unlocked
- 1920x1080 output when docked on a 1080p TV
- HUD and menus stay at the output's resolution when the 3D scene is drawn at a lower one
- The game's text drawn from TrueType fonts in high resolution, you can replace them with your own (below)
- Larger subtitles, hints, ammo counter, dialogs and loading screen texts
- The Switch's buttons in the game's interface, and a Pro Controller on the Controls screen
- Removed "Downloadable content" from main menu

## Known bugs
- In Chapter 5, when Joe beats and then shoots the guy on the stair -> when you kill the guy before Joe, game crashes https://github.com/recomp-nx/mf2_nx/issues/4#issuecomment-8131662490 (tried personally, crash didn't happen)

## Performance

Bad. OC of CPU is obligatory first of all. In first driving scene game heaviest recorded drop was 27 FPS with 1963/460/1331 profile with archives repacked via boot menu, with GPU overclocked to 768 and RAM to 2133 it was almost locked 30, with few drops to 29 FPS.

## Required game files

The Xbox 360 release with Title ID `545407E6` and Media ID `03DFE3C7` (English, German, Italian or English, French, Spanish - both are compatible), and its Title update 4: the port is made for the updated game and does not work without it.

Skip to "Game data" section if you downloaded NRO from Releases.

## Tools (Windows)
```
    winget install Kitware.CMake
    winget install Ninja-build.Ninja
    winget install Python.Python.3.14
    winget install LLVM.LLVM --version 20.1.0
    winget install Microsoft.VisualStudio.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

Git (`winget install Git.Git`) is needed only by `build_ppc_tests.bat`.

devkitPro is not in winget. Install it with its installer (https://github.com/devkitPro/installer/releases,
"Switch Development"), then in the devkitPro MSYS2 shell:

    pacman -S switch-dev switch-zlib switch-zstd

Set `DEVKITPRO` to devkitPro's folder in Windows `PATH` variables.

## Building

1. Put `default.xex`, `Mafia2LoaderLib.xex` and `Mafia2_ReleaseDLL.xex` from the disc, and the title update's `default.xexp`, `Mafia2LoaderLib.xexp` and `Mafia2_ReleaseDLL.xexp`, into `app/assets/`.
2. Run `build_switch_batched.bat`. The result is the folder `out/mf2_nx`.
3. Copy `mf2_nx` to the SD card's `/switch`.

## Game data

On the SD card, into `/switch/mf2_nx/assets`:

1. Copy the contents of the disc. `default.xex` must be directly in `assets`, next to folders `sds`, `EDIT` and `shaders`. Folder `$SystemUpdate` is not needed. You will get only English language. To get additional languages, copy to `assets` folder:
- German: copy `sds_de`
- French: copy `sds_fr`
- Italian: copy `sds_it`
- Spanish: copy `sds_spa`
  
- For Polish, Czech and Russian:
  - Get release with Media ID `5454087D`, no need for update, unpack it
  - For Polish language copy `sds_pl`
  - For Czech language copy `sds_cz`
  - For Russian, copy from `tools` folder `make_sds_ru.py`, paste it next to folders `sds`, `sds_cz` and `sds_pl` in unpacked disc, run it, then copy generated `sds_ru` to `assets` folder
2. Copy `default.xexp`, `Mafia2LoaderLib.xexp` and `Mafia2_ReleaseDLL.xexp` from the title update.

The first start compiles the game's shaders on the console (~6500 + shader variants, it takes above 20 minutes). Shaders that game needs in addition are compiled while playing and are ready at the next start.

### DLCs

Not obligatory. Copy the extracted folder of each DLC into `/switch/mf2_nx/dlcs`, so that its file `content` is at `/switch/mf2_nx/dlcs/<ID>/content`:

| Name | ID |
| ---- | -- |
| The Betrayal of Jimmy | `A0E2C50D5FB619CF11255EE9415589FB3AE2ECCF54` |
| Jimmy's Vendetta | `26471AA1DC2FEEFF65C1DF2CDA427E7852553D2754` |
| Joe's Adventures | `9FE613DEEC585142474A3A2AA07CC063DD03AAF754` |
| Greaser Pack | `F4AE109F615E7F240BC1D97BAD04C5ACC30C958254` |
| Renegade Pack | `61408E568A04473F48D18E5041340EF216E1ACDA54` |
| Vegas Pack | `2FB11BBF146E8654171C4C5912519AD76876868A54` |
| War Hero Pack | `F29F8510F984A05FE08728CB28611E3FFED39CE654` |
| Made Man Pack | `A33EC174FB2BB1D942274DBC0A060F5EAD35B40554` |

They already support English, German, French, Italian and Spanish.

For Polish, Czech and Russian languages you need to download 3 DLCs for Media ID `5454087D`:
- The Betrayal of Jimmy
- Jimmy's Vendetta
- Joe's Adventures
- Renegade Pack

Unpack them, then copy from tools `make_dlc_languages.py` and paste it next to DLCs folders. Run it and script will put files to `out` folder properly separated to expected folders, then just copy-paste those folders.

### Game archives

"Repack archives" in the settings menu makes a `.zst` copy next to every `.sds` archive of the game and its DLCs. The game then reads the copies, so it doesn't have to unpack anything by itself. It takes at least 10 minutes and needs about 6 GB of free space. Running it again only makes copies that are missing or damaged. "Delete original archives" deletes only archives with a copy that was checked as correct.

### Fonts

`/switch/mf2_nx/mods/hd_fonts` has the fonts used for the game's text: `Oswald-Regular.ttf` (condensed text) and `EBGaramond-Regular.ttf` (serif text). Replace them with other fonts under the same names to change how the game's text looks. Without them the game uses its own low resolution font.

## Best performance

1. Build with `build_switch_batched.bat`, start it on the console and let the shader pre-pass finish.
2. Finish first chapter.
3. Build with `pgo_generate_switch_batched.bat` and start `mf2_nx_pgo.nro` on the console.
4. Play second chapter until you start driving yourself, drive to the designated point and exit game. Skip prerendered videos and every real time cutscene except for first one.
5. Copy the `run_*.fxpg` files from the SD card's `/switch/mf2_nx/pgo` to `pgo/` in the project's root.
6. Build with `pgo_use_switch_o3_lto_batched.bat`. The final NRO is `out/mf2_nx/mf2_nx_o3_lto.nro`.

## Third-party code

- [reNut](https://github.com/masterspike52/reNut): the project this one started from, and its renderer
- [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base): optimization passes, SMAA passes
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) (`sdk/` is a fork of it), itself derived from [Xenia](https://github.com/xenia-project/xenia)
- [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) (reblue's fork): shader translation (modified version is stored in this repository)
- [plume](https://github.com/renderbag/plume): the rendering back end (modified version is stored in this repository)
- [uam](https://github.com/devkitPro/uam), with Mesa's GLSL compiler: the deko3d shader compiler (modified version is stored in this repository)
- AMD FidelityFX Super Resolution 3.1 (modded version) and 1.0
- [SMAA](https://github.com/iryoku/smaa)
- [Oswald](https://github.com/googlefonts/OswaldFont) and [EB Garamond](https://github.com/octaviopardo/EBGaramond12) fonts (SIL Open Font License)
- [Kenney's input prompts](https://kenney.nl/assets/input-prompts) (CC0): the button pictures
- PowerPC instruction tests of [Xenia Canary](https://github.com/xenia-canary/xenia-canary)
- FFmpeg, fmt, spdlog, toml++, inja, nlohmann/json, CLI11, SIMDe, libmspack, o1heap, xxHash, zstd, stb, utfcpp,
  tiny-AES-c, aes_128, smol-v, volk, Vulkan-Headers, VulkanMemoryAllocator
- devkitPro's devkitA64, libnx and deko3d (not in this repository)
- Some parts of code are based on [PhysX](https://github.com/NVIDIA-Omniverse/PhysX)

Each keeps its own licence in its folder.

## Thanks

- [@ChanseyIsTheBest](https://github.com/ChanseyIsTheBest) for renut_nx_ultimate_base
- [@masterspike52](https://github.com/masterspike52) for reNut
- Tom Clay and the ReXGlue contributors
- the [@Xenia](https://github.com/xenia-project/xenia) and [@Xenia Canary](https://github.com/xenia-canary) teams
- [@hedge-dev](https://github.com/hedge-dev) for XenonRecomp and XenosRecomp
- [@renderbag](https://github.com/renderbag) for plume
- [@fincs](https://github.com/fincs) for deko3d and uam
- [@devkitPro](https://github.com/devkitPro) and switchbrew for devkitA64 and libnx
- [@StevenSND](https://github.com/StevensND) for the Horizon layer of the ReXGlue fork
- [MafiaToolkit](https://github.com/Greavesy1899/MafiaToolkit) for documenting the game's archives
- AMD for FidelityFX Super Resolution
- Claude for porting this
