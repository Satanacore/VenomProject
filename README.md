# VenomProject — Spider-Man 64 Recomp

A static recompilation project bringing the classic **Spider-Man (2000)** Nintendo 64 game natively to PC.

## Project Status: Work in Progress 🚧

This entire recompilation was built from the ground up over the course of a single week, and it is currently in active development. Please bear with me as I continue ironing out remaining bugs, rendering quirks, and stability issues. 

Your patience and feedback are hugely appreciated while the project is being polished for a full public release!

## Community, Updates & Bug Reports

Want to follow progress, test upcoming builds, or report issues you encounter? Join the official Discord server:

👉 **[Join the VenomProject Discord Server](https://discord.gg/v667BEU7dt)**

When submitting a bug report in the Discord, please include:
* A brief description of what happened
* Where in the game the issue occurred (e.g., Title Screen, specific level, menu)
* Screenshots, video clips, or crash logs if available

## Download & Install (v2.0.1)

Prebuilt Windows x64 installers and portable Linux x86_64 `.AppImage` builds are published on the **Releases** page of this repository.

* The installer includes `SpideyLauncher.exe`, `SpideyHDRecomp.exe`, the required runtime DLLs (including the Microsoft VC++ runtime), UI assets and default config folders.
* **You must supply your own legally obtained *Spider-Man* (USA) N64 ROM** (`.z64`, `.v64` or `.n64`).
* Place the ROM in the install folder as `Spider-Man (USA).z64`, or pick it once in the launcher's **ROM SETUP → Select ROM...** tab and press **COPY ROM & PLAY SPIDER-MAN** (or return to **HOME & PLAY** and press **PLAY SPIDER-MAN**). The launcher copies/normalizes it next to the game executable and launches the game. No compiler, CMake, Python or separate runtime install is needed.

### What's New in v2.0.1

* **Bonus: JAKKS Spider-Man Plug & Play Minigame Launcher (Windows & Linux):**
  * Added a **`Bonus: JAKKS Plug & Play`** button in **Home & Play** and a dedicated setup card in **Mods & Extras** that spawns a standalone MAME process directly into **JAKKS Spider-Man (2004 Plug & Play, `jak_spdm.zip`)** and optionally **Spider-Man 3 (2007 Plug & Play, `jak_spd3.zip`)** via a selector popup when both ROMs are present.
  * **One-Click Setup Browsers:** Includes **`Browse for mame.exe`** / **`Browse for mame`** and **`Browse for .zip file`** buttons—automatically detects and silently extracts official Windows MAME 7-Zip self-extracting installers (`mame028x_64bit.exe`) without self-overwrite errors.
  * **Linux & Read-Only AppImage Support:** Auto-discovers local `extras/minigame/mame` or system `$PATH` `mame` (`/usr/bin/mame`, `/usr/games/mame`), stores writable config, NVRAM, and ROMs in `~/.local/share/VenomProject/minigame/`, combines bundled + user ROM paths via `;`, and spawns cleanly with `fork()` / `execvp()` / `waitpid()`.
  * **Seamless Window & Gamepad Hand-Off:** Minimizes/hides the launcher and pauses controller polling while MAME runs, then automatically restores and refocuses the launcher when you exit MAME.

### Previous v2.0.0 Highlights

* **"Into the Spider-Verse" 3D Comic-Book Visual Filter (Windows & Linux):**
  * Dedicated RT64 3D post-processing shader pass (`SpiderVersePS.hlsl`, DXIL + SPIR-V, non-MSAA & MSAA variants) toggleable live from both **SpideyLauncher → Mods** and the in-game **`[F2]` → Mods** tab (`spiderverse_filter = false` by default, zero restart required).
  * **Crisp Black India Ink Outlines:** Linearized depth-buffer silhouette edge detection combined with luminance Sobel crease detection around Spider-Man, enemies, and NYC geometry.
  * **Halftone / Ben-Day Dots & Cross-Hatching:** Resolution-independent rotated Ben-Day dot screens in shadows, diagonal ink cross-hatching lines in mid-tones, and highlight pop dots.
  * **Cel Posterization, Vibrancy & Edge Chromatic Aberration:** 5-band comic cel-shading, boosted saturation with violet-indigo shadows and warm highlights, and subtle radial red/cyan print misregistration toward screen edges.
  * **True 2D UI & Subtitle Exclusion:** Executes immediately after 3D perspective geometry and before 2D HUD (Spidey Compass, health/web bars, mission banners, pause menus, N64 fonts) and ImGui overlays (`[F2]` menu & subtitles) so all text remains razor-sharp. Pure 2D screens (comic cutscenes, title screens) remain untouched.
* **Optional 12 FPS ("On Twos") Stepped Character Animation:**
  * Secondary sub-toggle (`spiderverse_choppy_anim = false` by default) in both **SpideyLauncher → Mods** and **`[F2]` → Mods** that quantizes dynamic 3D character skeletal animations to **12 FPS** while keeping camera movement, static city rooftops, and 2D HUD gliding at full interpolated high FPS (60–240 Hz).
* **Spider-Noir Cinematic Black & White Film Filter (Windows & Linux):**
  * Toggleable live from both **SpideyLauncher → Mods** and **`[F2]` → Mods** (`noir_filter = false` by default). Transforms all in-game textures, 3D lighting, and cutscenes into a 1930s film noir look with panchromatic silver-halide grading, deep chiaroscuro shadows, silver highlights, soft cinema vignette, and subtle 35mm film grain.
* **Includes All v1.1.0 & v1.0.0 Features:** Black Suit Venom live palette mod, verbatim in-game subtitles with speaker badges & multi-cue sync, F11 legal screen freeze fix, optional auto-update banner with Later button, 180+ FPS interpolation, 16:9 frustum culling & live Draw Distance/Fog scaling, Spidey Compass fix, background Alt+Tab input protection, built-in SHA-256 auto-updater, Controller Pak auto-load, and Studio DSP audio.

### Previous v1.1.0 Highlights

* **New `Mods` Tab in `SpideyLauncher` & In-Game `[F2]` Menu (Windows & Linux):**
  * Added a dedicated **Mods** tab to both `SpideyLauncher` and the in-game `[F2]` overlay, kept live-synchronized via `spidey_settings.json` with mouse, keyboard, and gamepad navigation.
* **`Black Suit Venom` Mod — Restore Venom's Vibrant Black:**
  * Toggleable mod (OFF by default) lets players switch live between classic N64 dark blue Venom and comic-accurate glossy obsidian black Venom with cool blue-slate muscular highlights while preserving his stark white spider emblem, eyes, teeth, and mouth.
  * Updates Venom's gameplay model (`venom.psx`), cutscene model (`venom2.psx`), and boss HUD portraits instantly mid-game or mid-cutscene with zero reload required.
* **In-Game Subtitles with Speaker Name Labels & Multi-Cue Sync:**
  * Full verbatim closed captions for all **486 spoken N64 voice lines** (506 timed cues) across gameplay quips, Black Cat tips, boss banter, and comic-book cutscenes, mapped through N64 `libmus`'s exact BFX wave-remap table and hooked directly to `MusHandleStop` so skipped cutscenes clear immediately.
  * Long monologues and multi-speaker scenes (Stan Lee's opening narration, Lizard's sewer directions, and Mary Jane / Spider-Man / Venom) advance in real time with color-coded **Speaker Name Badges** (`SPIDER-MAN`, `STAN LEE`, `VENOM`, `BLACK CAT`, `DOC OCK`, `SCORPION`, `RHINO`, `MYSTERIO`, `CARNAGE`, `MONSTER-OCK`, `J. JONAH JAMESON`, `MARY JANE`, `LIZARD`, `HUMAN TORCH`, `POLICE`, `THUG`, `HOSTAGE`, and `ANNOUNCER`).
  * Enabled by default and toggleable ON/OFF anytime from both **SpideyLauncher → Mods** and the in-game **`[F2]` → Mods** tab.
* **Fixed F11 Fullscreen Freeze on the Startup Legal Screen:**
  * Resolved a D3D12 auto-reset fence deadlock inside RT64's FSR 4.1.2 upscaler when toggling Fullscreen (`F11` / `Alt+Enter`) from windowed mode on the legal screen or enlarging the window.
* **Fully Automatic Launcher Update Checking:**
  * `SpideyLauncher` now automatically searches GitHub Releases on launch, periodically in the background, and after exiting a game session — no manual "Check for Updates" button required.
* **Includes All v1.0.0 Fixes & Features:** Silky-smooth 180+ FPS interpolation with zero vanishing flashes, 16:9 far-edge frustum culling & live Draw Distance / Fog scaling (`1.0×`–`2.5×`), Black Cat cutscene crash fix, Spidey Compass arrow fix, background / Alt+Tab input protection, built-in SHA-256 auto-updater, Controller Pak auto-load, and FPS-decoupled WASAPI / SDL2 audio.

Requirements: Windows 10/11 x64 and a Vulkan- or Direct3D 12-capable GPU. All required runtime DLLs are bundled in the installer.

## Source Layout

| Path | Description |
| --- | --- |
| `src/` | C++ source for the launcher (`launcher.cpp`), game harness (`main.cpp`) and Spidey hooks/UI/input/audio (`spidey_*.cpp/.h`) |
| `CMakeLists.txt` | Builds `SpideyHDRecomp` and `SpideyLauncher`; resolves dependencies from `VENOM_DEPS_DIR` (defaults to the folder containing this repo) |
| `assets/launcher_bg.jpg` | Launcher background artwork |
| `auto_map_symbols.py` | Helper that maps known N64 libultra/boot symbols before running N64Recomp |
| `recomp/spidey_launcher.toml` | Reference N64Recomp configuration (adjust paths to your checkout before using) |
| `patches/` | Patches against the upstream `rt64`, `N64ModernRuntime` and `N64Recomp` checkouts required to build this project |

### What is intentionally NOT in this repository

* **ROMs** (`Spider-Man (USA).z64`, `Spider-Man_Uncompressed.z64`, `config/spidey_usa.z64`)
* **Recompiled game code** (`N64Recomp-src/RecompiledFuncs/`) — generated from the ROM with N64Recomp
* **Extracted game UI art/fonts** (`assets/game_ui/`)
* **ROM-derived decompressed boot image** (`decompressed_rdram.bin`)
* Build outputs, logs, crash dumps, screenshots and local backup files

Excluding `RecompiledFuncs` does **not** affect players: the prebuilt `SpideyHDRecomp.exe` in the release installer already contains the compiled game code. It only means that anyone rebuilding from source must regenerate `RecompiledFuncs` from their own ROM using N64Recomp.

## Building from Source

Prerequisites: CMake 3.20+, Visual Studio 2022 (Desktop C++ x64 toolset), Git, Python 3, and a Vulkan/D3D12-capable GPU.

### 1. Directory layout

The build expects three dependency checkouts next to this repository (the same layout as `C:\VenomProject`):

```
C:\VenomProject\
├── VenomProject\          <- this repository
├── rt64\
├── N64ModernRuntime\
└── N64Recomp-src\
```

### 2. Fetch and patch the dependencies

```powershell
$repo = "C:\VenomProject\VenomProject"

# rt64 (with submodules)
git clone https://github.com/rt64/rt64 C:\VenomProject\rt64
git -C C:\VenomProject\rt64 checkout d9817c68ffd7328cd0af383af124971489366e18
git -C C:\VenomProject\rt64 submodule update --init --recursive
git -C C:\VenomProject\rt64 apply "$repo\patches\rt64.patch"
git -C C:\VenomProject\rt64\src\contrib\plume apply "$repo\patches\rt64_plume_submodule.patch"

# N64ModernRuntime (with submodules, including its pinned N64Recomp)
git clone https://github.com/N64Recomp/N64ModernRuntime C:\VenomProject\N64ModernRuntime
git -C C:\VenomProject\N64ModernRuntime checkout e4342ae030a9d94aa97a81aafd3368ed7daa74df
git -C C:\VenomProject\N64ModernRuntime submodule update --init --recursive
git -C C:\VenomProject\N64ModernRuntime apply "$repo\patches\N64ModernRuntime.patch"
git -C C:\VenomProject\N64ModernRuntime\N64Recomp apply "$repo\patches\N64ModernRuntime_N64Recomp_recomp_h.patch"

# N64Recomp-src (hosts the generated RecompiledFuncs folder)
git clone https://github.com/N64Recomp/N64Recomp C:\VenomProject\N64Recomp-src
git -C C:\VenomProject\N64Recomp-src checkout 598ce2080004a5672d604dceadbda436045307b7
git -C C:\VenomProject\N64Recomp-src submodule update --init --recursive
```

`patches/rt64.patch` adds the FSR 4.1.2 / AI-upscale sources and headers; the signed `amd_fidelityfx_*.dll` binaries live in `rt64/src/contrib/fidelityfx_sdk_v24/signedbin/` (not tracked by the patch). Copy them there from a release build or the AMD FidelityFX SDK 2.4 so the CMake post-build step can copy them next to `SpideyHDRecomp.exe`.

### 3. Generate the recompiled functions

`RecompiledFuncs` is generated from your own ROM. Use `recomp/spidey_launcher.toml` as a starting point, point its paths at your checkout, run `auto_map_symbols.py` on your symbol file if needed, and run N64Recomp to produce `C:\VenomProject\N64Recomp-src\RecompiledFuncs\`.

> Note: full recompilation of the project is performed from the command line using the patched N64Recomp/N64ModernRuntime checkouts above.

### 4. Configure and build

```powershell
cd C:\VenomProject\VenomProject
cmake -S . -B build -DVENOM_DEPS_DIR="C:/VenomProject"
cmake --build build --config Release --target SpideyHDRecomp SpideyLauncher -- /m
```

Outputs are in `build\Release\SpideyHDRecomp.exe` and `build\Release\SpideyLauncher.exe`. Both executables resolve their assets, settings, ROM and logs relative to their own location (or two levels up when run from `build\Release`), so the same binaries work in the build tree and in a portable/installed folder.

### 5. Runtime note

`SpideyHDRecomp.exe` expects `decompressed_rdram.bin` (the decompressed boot image derived from the ROM) next to the executable at runtime. It is included in the prebuilt release installer but is not part of this repository. Put your ROM at the repository root as `Spider-Man (USA).z64` (or run the launcher and select it) before launching.

## Disclaimer

This project is an independent, fan-made static recompilation and requires a legally obtained copy of the original *Spider-Man* (2000) N64 ROM. No copyrighted game assets or ROM files are distributed in this repository.
