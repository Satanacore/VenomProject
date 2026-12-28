VenomProject - Spider-Man (2000) HD Recomp (v1.0.0)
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
- This is a fan recompilation (v1.0.0). Keep backups of your saves.
- What's new in v1.0.0:
  * Silky-Smooth 180+ FPS Interpolation & Stutter Elimination:
    - Fixed full-level / "New York" sign vanishing flashes in RT64's view-proj
      matrix decomposition and rigid-body interpolation during camera turns and
      opening cutscenes.
    - Unlocked opening cutscene & gameplay interpolation so buildings glide
      smoothly with zero 30Hz hitching.
  * True 16:9 Widescreen Culling & Draw Distance / Fog Scaling:
    - Widened both the 3D frustum plane culler and the 2D XZ convex-hull world
      chunk culler so far-right rooftop ledges and neighboring buildings never
      pop in/out when turning the camera in 16:9 widescreen.
    - Added live-toggleable Draw Distance & Fog scaling (1.0x - 2.5x) in both
      SpideyLauncher and the [F2] in-game menu, and removed the distorted FOV
      override for clean authentic framing.
  * Cutscene & HUD Reliability Fixes:
    - Fixed Black Cat / tip-item cutscene crash (0xC0000005 in RT64 buffer
      uploader) via bounds-checked transform indexing and guarded matrix reads.
    - Fixed the Spidey Compass arrow intermittently disappearing by clearing
      inherited backface-culling / alpha-compare / prim-depth / cycle-type
      state, clamping its ortho depth to z=0, and assigning a dedicated stable
      RT64 transform ID.
  * Safe Background / Alt+Tab Input Blocking (Windows & Linux):
    - Completely ignores keyboard, controller, chord, hotkey, and rumble inputs
      whenever the game window loses focus (Alt+Tab, minimized, or typing in
      another window), preventing accidental menu actions or save overwrites.
  * Includes all v0.3.x & v0.2.x features: Built-in one-click auto-updater with
    SHA-256 verification, Controller Pak auto-load for instant CONTINUE, 16:9
    widescreen, FPS-decoupled WASAPI / SDL2 audio, and instant Alt+F4 exit.
- Settings can be changed in the launcher or in-game with F2.
- Logs are written to this folder: spidey_bug_report.log, spidey_boot.log, spidey_diag.log.
- Bug reports, updates and community: https://github.com/Satanacore/VenomProject
  and the VenomProject Discord: https://discord.gg/v667BEU7dt

UNINSTALLING
- Use Windows "Apps & features" or the Start Menu uninstall shortcut.
- Your saves in config\saves and any texture packs in textures\packs are left in place.
