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

## Download & Install (v0.2.3)

Prebuilt Windows installers are published on the **Releases** page of this repository.

* The installer includes `SpideyLauncher.exe`, `SpideyHDRecomp.exe`, the required runtime DLLs (including the Microsoft VC++ runtime), UI assets and default config folders.
* **You must supply your own legally obtained *Spider-Man* (USA) N64 ROM** (`.z64`, `.v64` or `.n64`).
* Place the ROM in the install folder as `Spider-Man (USA).z64`, or pick it once in the launcher's **ROM SETUP → Select ROM...** tab and press **COPY ROM & PLAY SPIDER-MAN** (or return to **HOME & PLAY** and press **PLAY SPIDER-MAN**). The launcher copies/normalizes it next to the game executable and launches the game. No compiler, CMake, Python or separate runtime install is needed.

### What's New in v0.2.3

* **Native Virtual N64 Controller Pak Saving & Loading:** Implemented a full 32 KB virtual Controller Pak (`osPfs*` in `src/spidey_mempak.cpp`) persisted atomically to `config/saves/spidey_mempak.sav`. Native in-game **Save Game**, **Load Game**, **Continue**, unlocked levels in Level Select, costumes, comics, and records all save and persist across restarts automatically—and are preserved when upgrading or uninstalling.
* **Instant Clean `Alt+F4` / Window Close:** Fixed `Alt+F4` and window-close hanging on N64/RT64 teardown—the game now hides the window immediately, saves settings, shuts down WASAPI audio cleanly, flushes logs, and exits immediately with code `0` (even when `[F2]` is open).
* **Clean Startup Legal Screen:** Suppressed Spider-Man's premature 3D limb from peeking into the bottom-left of the startup legal copyright screen while keeping the Marvel/Activision/Neversoft splash and title screens untouched.
* **In-Game F2 Settings Crash Fixed:** Fixed RT64's overlay lifecycle so closing `[F2]` no longer destroys live D3D12/Vulkan ImGui resources while the GPU command list is still in flight (which previously caused `DXGI_ERROR_DEVICE_REMOVED` and a `BufferUploader` crash after 3–4 open/close cycles), preserved the Spider-Man UI theme across reopens, and added a null-map guard in `BufferUploader::threadUpload`.
* **Level 1 → Level 2 Progression Fixed:** Fixed `.trg` switch-target stub hijacks and guarded MIPS tail-call dispatch so Level 1 transitions cleanly through the *"TOWER: ROGER, EAGLE-ONE."* comic cutscene into Level 2 (*Bank Approach*) at 60 FPS without black-screening.
* **Audio & Text Stability:** Restored missing audio FX functions (`FUN_800e13b0`–`FUN_800e1cd0`), resolved audio task stack corruption (`FUN_800e0060`), and restored font glyph lookup (`FUN_800d887c`) plus truncated game functions for crisp menus, comic intro, HUD text, and clean 48 kHz WASAPI audio.
* **Streamlined 5-Tab Player Launcher:** Removed the developer Build Studio tab in favor of a clean 5-tab launcher (**HOME & PLAY**, **FSR 4.1.2 + 16X**, **CONTROLS**, **ROM SETUP**, **HOTKEYS & BG**) styled with in-game sprites/fonts and one-click **COPY ROM & PLAY SPIDER-MAN**.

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
