VenomProject - Spider-Man (2000) HD Recomp (v1.1.0)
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
- This is a fan recompilation (v1.1.0). Keep backups of your saves.
- What's new in v1.1.0:
  * New "Mods" Tab in SpideyLauncher & In-Game [F2] Menu (Windows & Linux):
    - Added a dedicated Mods tab to both SpideyLauncher (with live palette
      swatch preview & Venom portrait) and the in-game [F2] overlay, fully
      synchronized via spidey_settings.json with mouse, keyboard, and gamepad
      navigation.
  * "Black Suit Venom" Mod (Restore Venom's Vibrant Black):
    - New toggle (OFF by default) lets players switch live between classic N64
      dark blue Venom and comic-accurate glossy obsidian black Venom with cool
      blue-slate muscular highlights while preserving his white spider emblem,
      eyes, teeth, and mouth.
    - Updates Venom's gameplay model, cutscene model, and boss HUD portraits
      instantly mid-game or mid-cutscene with zero reload required.
  * In-Game Subtitles with Speaker Name Labels & Multi-Cue Sync:
    - Full verbatim closed captions for all 486 spoken N64 voice lines across
      gameplay quips, Black Cat tips, boss banter, and comic-book cutscenes
      (remapped via the exact N64 libmus BFX wave table and synced to
      MusHandleStop so skipped cutscenes clear immediately).
    - Long monologues and multi-speaker scenes (Stan Lee's opening narration,
      Lizard's sewer directions, and Mary Jane / Spider-Man / Venom) advance
      live with timed cues and color-coded Speaker Name badges.
    - Enabled by default and toggleable ON/OFF anytime from both the Launcher
      Mods tab and the in-game [F2] Mods tab.
  * Fixed F11 Fullscreen Freeze on the Startup Legal Screen:
    - Fixed a D3D12 auto-reset fence deadlock inside RT64's FSR 4.1.2 upscaler
      when switching from Windowed mode to Fullscreen (F11 / Alt+Enter) on the
      startup legal screen or expanding the game window.
  * Fully Automatic Launcher Update Checking:
    - SpideyLauncher now automatically searches GitHub Releases on launch,
      periodically in the background, and after closing the game without
      requiring users to press a "Check for Updates" button.
  * Includes all v1.0.0 & earlier updates: Silky-smooth 180+ FPS interpolation
    with zero vanishing flashes, 16:9 frustum culling & live Draw Distance/Fog
    scaling, Black Cat cutscene crash fix, Spidey Compass arrow fix, background
    Alt+Tab input blocking, built-in SHA-256 auto-updater, Controller Pak auto-
    load, and FPS-decoupled WASAPI / SDL2 audio.
- Settings can be changed in the launcher or in-game with F2.
- Logs are written to this folder: spidey_bug_report.log, spidey_boot.log, spidey_diag.log.
- Bug reports, updates and community: https://github.com/Satanacore/VenomProject
  and the VenomProject Discord: https://discord.gg/v667BEU7dt

UNINSTALLING
- Use Windows "Apps & features" or the Start Menu uninstall shortcut.
- Your saves in config\saves and any texture packs in textures\packs are left in place.
