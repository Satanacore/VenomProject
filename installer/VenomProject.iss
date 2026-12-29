; VenomProject - Spider-Man (2000) HD Recomp
; Inno Setup 6 script. Builds ..\dist\VenomProject_Setup_v2.0.1.exe
; Run from this folder:  ISCC.exe VenomProject.iss

#define MyAppName "VenomProject - Spider-Man (2000) HD Recomp"
#define MyAppVersion "2.0.1"
#define MyAppPublisher "VenomProject"
#define MyAppURL "https://github.com/Satanacore/VenomProject"
#define MyAppExeName "SpideyLauncher.exe"
#define MyAppId "{{B6E3C1F2-7D4A-4F5B-9C2E-1A6D8F0E5B21}"
; Override with ISCC /DReleaseDir=<folder> to package binaries from another build dir.
#ifndef ReleaseDir
  #define ReleaseDir "..\build\Release"
#endif

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\VenomProject
DefaultGroupName=VenomProject
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=VenomProject_Setup_v{#MyAppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
SetupIconFile=..\assets\venom.ico
SetupLogging=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#ReleaseDir}\SpideyLauncher.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\SpideyHDRecomp.exe"; DestDir: "{app}"; Flags: ignoreversion
; App-local Microsoft VC++ runtime (copied from the MSVC redistributable) so the
; game and launcher start on clean Windows 10/11 machines without a VC++ install.
Source: "redist\x64\concrt140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\msvcp140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\msvcp140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\msvcp140_2.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\msvcp140_atomic_wait.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\msvcp140_codecvt_ids.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\vcruntime140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\vcruntime140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "redist\x64\vcruntime140_threads.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\SDL2.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\dxcompiler.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\dxil.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\amd_fidelityfx_loader_dx12.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\amd_fidelityfx_upscaler_dx12.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\amd_fidelityfx_loader_vk.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleaseDir}\amd_fidelityfx_upscaler_vk.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\decompressed_rdram.bin"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\assets\launcher_bg.jpg"; DestDir: "{app}\assets"; Flags: ignoreversion
Source: "..\assets\game_ui\*"; DestDir: "{app}\assets\game_ui"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\config\mods.json"; DestDir: "{app}\config"; Flags: ignoreversion
Source: "README_Install.txt"; DestDir: "{app}"; DestName: "README.txt"; Flags: ignoreversion

[Dirs]
Name: "{app}\textures\packs"
Name: "{app}\config\mods"
Name: "{app}\config\mod_config"
Name: "{app}\config\saves"
Name: "{app}\extras\minigame\roms"
Name: "{app}\extras\minigame\cfg"
Name: "{app}\extras\minigame\nvram"

[Icons]
Name: "{group}\Spidey Launcher"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Spider-Man HD"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,Spidey Launcher}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#MyAppExeName}"; Flags: nowait postinstall; Check: IsAutoUpdate

[Code]
function IsAutoUpdate(): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
  begin
    if CompareText(ParamStr(I), '/AUTOUPDATE') = 0 then
    begin
      Result := True;
      Exit;
    end;
  end;
end;
