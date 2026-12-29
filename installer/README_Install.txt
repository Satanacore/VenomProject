VenomProject - Spider-Man (2000) HD Recomp (v2.0.1)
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
- This is a fan recompilation (v2.0.1). Keep backups of your saves.
- What's new in v2.0.1:
  * Bonus: JAKKS Spider-Man Plug & Play Minigame Launcher (Windows & Linux):
    - Added a "Bonus: JAKKS Plug & Play" launch button in SpideyLauncher's
      Home & Play menu and a dedicated card in the Mods & Extras tab.
    - Supports both JAKKS Spider-Man (2004 Plug & Play, jak_spdm.zip) and
      optional Spider-Man 3 (2007 Plug & Play, jak_spd3.zip) via a standalone
      MAME process (with a dual-game selector popup when both ROMs are present).
    - Includes one-click "Browse for mame.exe" / "Browse for mame" and "Browse
      for .zip file" buttons, plus automatic 7-Zip SFX extraction on Windows if
      you select an official MAME Windows self-extracting installer.
    - Full Linux & read-only AppImage support: auto-discovers bundled or system
      $PATH mame (/usr/bin/mame, /usr/games/mame), stores writable cfg/nvram/roms
      in ~/.local/share/VenomProject/minigame/, and spawns MAME cleanly with
      fork()/execvp()/waitpid() (zero zombie processes).
    - Minimizes/hides the launcher and pauses controller polling while MAME
      runs, then automatically restores and refocuses the launcher on exit.
  * Includes all v2.0.0, v1.1.0 & v1.0.0 features: Into the Spider-Verse 3D
    comic-book filter with 2D UI/subtitle exclusion, optional 12 FPS ("on twos")
    stepped character animation, Spider-Noir cinematic B&W filter, Black Suit
    Venom live palette mod, verbatim in-game subtitles with speaker badges,
    180+ FPS interpolation, and AMD FSR 4.1.2 ML.
- Previous v2.0.0 highlights:
  * "Into the Spider-Verse" 3D Comic-Book Visual Filter (Windows & Linux):
    - New toggle in both SpideyLauncher and the in-game [F2] Mods tab (OFF by
      default, live toggleable without restarting) powered by a dedicated RT64
      3D post-processing shader pass (DXIL + SPIR-V, MSAA-aware).
    - Depth + Luminance Sobel India Ink Outlines around Spider-Man, enemies,
      and NYC geometry, 5-band cel-shaded color posterization with boosted
      comic vibrancy, resolution-independent rotated Ben-Day halftone dots in
      shadows, diagonal cross-hatching lines in mid-tones, and subtle edge
      red/cyan comic print chromatic aberration.
    - True UI & Subtitle Exclusion: Runs right after 3D perspective geometry
      and before 2D HUD (Spidey Compass, health/web bars, pause menus, N64
      fonts) and ImGui overlays ([F2] menu & subtitles) so all text stays
      razor-sharp.
  * Optional 12 FPS ("On Twos") Stepped Character Animation:
    - Secondary toggle (spiderverse_choppy_anim, OFF by default) in both the
      Launcher and [F2] Mods tab that quantizes 3D character skeletal animation
      to 12 FPS while keeping the camera, static NYC rooftops, and 2D HUD
      gliding at full interpolated high FPS (60-240 Hz).
  * Spider-Noir Cinematic Black & White Film Filter (Windows & Linux):
    - New toggle in both SpideyLauncher and the in-game [F2] Mods tab (OFF by
      default, live toggleable) transforming all in-game textures, 3D lighting,
      and cutscenes into a 1930s silver-halide film noir look with panchromatic
      monochrome grading, deep chiaroscuro shadows, silver highlights, soft
      cinema vignette, and subtle 35mm film grain.
  * Includes all v1.1.0 & v1.0.0 features: Black Suit Venom live palette mod,
    verbatim in-game subtitles with speaker badges & multi-cue sync, F11 legal
    screen freeze fix, optional auto-update banner with Later button, 180+ FPS
    interpolation, 16:9 frustum culling & live Draw Distance/Fog scaling,
    Spidey Compass fix, background Alt+Tab input blocking, and Studio DSP audio.
- Previous v1.1.0 highlights:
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
