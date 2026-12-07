; Inno Setup script for the Lumex Launcher Windows installer.
; Built by CI:  ISCC /DAppVersion=0.1.5 /DSourceDir=build\Release /DOutDir=installer windows\installer.iss
; Installs per user (no administrator rights needed), which also lets the launcher update itself in place.
; The launcher's data (instances, accounts) lives in %APPDATA% and is never touched by install or uninstall.

#ifndef AppVersion
  #define AppVersion "0.1.5"
#endif
#ifndef SourceDir
  #define SourceDir "..\build\Release"
#endif
#ifndef OutDir
  #define OutDir "..\installer"
#endif

#define AppName "Lumex Launcher"
#define AppExe "lumlauncher.exe"

[Setup]
AppId={{6B0E5C1A-3D74-4F0B-9A7C-4C2A1E7D5B90}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=FourTimeStudio
AppPublisherURL=https://github.com/FourTimeStudio/LumexLauncher
AppSupportURL=https://github.com/FourTimeStudio/LumexLauncher/issues
AppUpdatesURL=https://github.com/FourTimeStudio/LumexLauncher/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir={#OutDir}
OutputBaseFilename=Lumex-Launcher-Setup-x64
SetupIconFile=..\windows\lumex.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}
VersionInfoCompany=FourTimeStudio

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
#ifexist "compiler:Languages\Ukrainian.isl"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"
#endif

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; Everything the build produced next to the exe (DLLs, lang, assets); debug symbols are left out.
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "*.pdb,*.ilk,*.exp,*.lib,*.old"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; files the launcher's self-updater leaves behind
Type: files; Name: "{app}\*.old"
