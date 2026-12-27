VenomProject - Spider-Man (2000) HD Recomp (v0.3.1)
=====================================================

REQUIREMENTS
- Windows 10 or Windows 11 (64-bit)
- A Vulkan- or Direct3D 12-capable graphics card
- Your own legally obtained copy of the original Spider-Man (USA) N64 ROM
- No compiler, CMake, Python or Visual C++ Redistributable install is needed:
  the prebuilt game executable and all required runtime DLLs are included.

HOW TO PLAY
1. Start SpideyLauncher.exe.
2. Provide your ROM in either of these ways:
   - Place your ROM in this folder and name it "Spider-Man (USA).z64", or
   - In SpideyLauncher.exe, open the "ROM SETUP" tab, click "Select ROM..."
     and choose your .z64, .v64 or .n64 file, then press
     "COPY ROM & PLAY SPIDER-MAN" (or return to "HOME & PLAY" and press
     "PLAY SPIDER-MAN"). The launcher copies and normalizes the ROM into this
     folder automatically.
3. No compile/build step is required.

FILES IN THIS FOLDER
- SpideyLauncher.exe       : Studio launcher (settings, controller, graphics, Play button)
- SpideyHDRecomp.exe       : Prebuilt game executable (recompiled Spider-Man 2000 + RT64 renderer)
- decompressed_rdram.bin   : Runtime boot image required by the game - do NOT delete or rename
- SDL2.dll, dxcompiler.dll, dxil.dll, amd_fidelityfx_*.dll,
  msvcp140*.dll, vcruntime140*.dll, concrt140.dll : Runtime dependencies
- assets\                   : Launcher background and in-game UI fonts/sprites
- config\                   : Saves, mods and default configuration
- textures\packs\           : Put HD texture packs (.rtz, .zip or folders) here

NOTES
- This is a work-in-progress fan recompilation (v0.3.1). Keep backups of your saves.
- What's new in v0.3.1:
  * Built-In One-Click Auto-Updater in SpideyLauncher (Windows & Linux):
    - Automatically checks GitHub Releases on startup (toggleable) and keeps a
      persistent status bar pinned at the top of the launcher showing
      "Your launcher and game version are current" when up to date, or
      expanding into a glowing "UPDATE AVAILABLE" banner with a scrollable
      Release Notes viewer, live download progress bar, and one-click
      "UPDATE NOW" button whenever a newer release ships.
    - Verifies every update with built-in SHA-256 checksum validation before
      installing (Windows silent in-place Inno Setup update + auto-relaunch;
      Linux atomic AppImage swap + relaunch), leaving your ROM, saves,
      settings, and HD texture packs completely untouched.
  * Includes all v0.3.0 & v0.2.x updates: RT64 Fullscreen / [F2] display freeze
    deadlock fix, <=3x FSR upscale clamping on 4K displays, Controller Pak
    auto-load for instant CONTINUE after restart/crash, Scorpion Boss (l2a2_t)
    & Police Chopper Chase (l3a1_t) verified, True 16:9 Widescreen Expand,
    Level 3 transition fix, FPS-decoupled WASAPI / SDL2 audio, instant Alt+F4
    exit, and streamlined 5-tab ROM Setup launcher.
- Settings can be changed in the launcher or in-game with F2.
- Logs are written to this folder: spidey_bug_report.log, spidey_boot.log, spidey_diag.log.
- Bug reports, updates and community: https://github.com/Satanacore/VenomProject
  and the VenomProject Discord: https://discord.gg/v667BEU7dt

UNINSTALLING
- Use Windows "Apps & features" or the Start Menu uninstall shortcut.
- Your saves in config\saves and any texture packs in textures\packs are left in place.
