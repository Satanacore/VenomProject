VenomProject - Spider-Man (2000) HD Recomp (v0.2.6)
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
- This is a work-in-progress fan recompilation (v0.2.6). Keep backups of your saves.
- What's new in v0.2.6: Fixed true edge-to-edge 16:9 Widescreen Expand across
  all 3D gameplay and cutscenes (eliminating the 4:3 pillarbox caused by the
  N64 game's 8px CRT safe-area scissor/viewport margin while keeping 2D menus,
  comics, and HUD icons unstretched) and added synced 16:9 Widescreen toggles
  to both SpideyLauncher and the in-game [F2] menu.
  Includes v0.2.5 Level 2 -> Level 3 ("Hostage Situation" / Bank Interior)
  transition fix (34-case FUN_80045cd0 switch table), Level 1 rooftop/world
  geometry fix, FPS-decoupled Windows WASAPI audio via hardware AI FIFO pacing
  + lock-free Studio DSP with Bluetooth A2DP/HFP failover & hot-swap, Virtual
  N64 Controller Pak saving & loading (config\saves\spidey_mempak.sav),
  instant Alt+F4 exit, clean legal screen, F2 menu stability fix, and
  streamlined 5-tab ROM Setup launcher.
- Settings can be changed in the launcher or in-game with F2.
- Logs are written to this folder: spidey_bug_report.log, spidey_boot.log, spidey_diag.log.
- Bug reports, updates and community: https://github.com/Satanacore/VenomProject
  and the VenomProject Discord: https://discord.gg/v667BEU7dt

UNINSTALLING
- Use Windows "Apps & features" or the Start Menu uninstall shortcut.
- Your saves in config\saves and any texture packs in textures\packs are left in place.
