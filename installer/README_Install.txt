VenomProject - Spider-Man (2000) HD Recomp (v0.3.0)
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
- This is a work-in-progress fan recompilation (v0.3.0). Keep backups of your saves.
- What's new in v0.3.0:
  * Fixed RT64 Fullscreen / In-Game [F2] Display Freeze Deadlock: switching to
    Borderless Fullscreen (or pressing F11) while [F2] is open, or toggling HD
    Remaster Enhancements / MSAA / Resolution Scale / FSR4 / Ray-Tracing in
    fullscreen no longer freezes the displayed frame. Added safe active-bank
    synchronization between RT64's PresentQueue and WorkloadQueue plus <=3x FSR
    upscale clamping on 4K displays at Auto resolution scale.
  * Fixed Controller Pak Save Persistence & Instant CONTINUE After Restart /
    Crash: automatically reloads the most recently saved Spider-Man Controller
    Pak slot (config\saves\spidey_mempak.sav + spidey_mempak.last) at startup
    so "CONTINUE" is immediately ready after relaunching, plus Launcher reload
    of spidey_settings.json after exiting the game.
  * Verified Scorpion Boss Fight (Level 4 — "Spidey vs. Scorpion" / l2a2_t) and
    progression into "Police Chopper Chase" (l3a1_t) in edge-to-edge 16:9 HD at
    180 FPS with active audio.
  * Includes all prior v0.2.x updates: True edge-to-edge 16:9 Widescreen Mode
    with synced Launcher & [F2] toggles, Level 3 ("Hostage Situation") switch
    table fix, FPS-decoupled WASAPI / SDL2 audio, Virtual N64 Controller Pak,
    instant Alt+F4 exit, clean legal screen, and 5-tab ROM Setup launcher.
- Settings can be changed in the launcher or in-game with F2.
- Logs are written to this folder: spidey_bug_report.log, spidey_boot.log, spidey_diag.log.
- Bug reports, updates and community: https://github.com/Satanacore/VenomProject
  and the VenomProject Discord: https://discord.gg/v667BEU7dt

UNINSTALLING
- Use Windows "Apps & features" or the Start Menu uninstall shortcut.
- Your saves in config\saves and any texture packs in textures\packs are left in place.
