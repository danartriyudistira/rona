; RONA Windows installer (Inno Setup 6).
; Built by scripts\package-release.ps1:
;   ISCC.exe /DAppVersion=0.2.12 /DSourceDir=<stage> /DOutputDir=<out>
;            /DOutputBaseFilename=Rona-v0.2.12-win64-setup installer\windows\Rona.iss
;
; Per-user install in %LOCALAPPDATA%\Programs\RONA (no admin prompt) so the in-app
; updater can replace the app folder without UAC. User projects/settings live in
; %APPDATA%\rona and are never touched by install or uninstall.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #error SourceDir must be defined (staged application folder)
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif
#ifndef OutputBaseFilename
  #define OutputBaseFilename "Rona-v" + AppVersion + "-win64-setup"
#endif

[Setup]
; Stable AppId: upgrades and uninstall detect the same installation.
AppId={{8E2E7A5C-3C7B-4A83-9D5E-6B6F4B0A2C71}
AppName=RONA
AppVersion={#AppVersion}
AppVerName=RONA {#AppVersion}
AppPublisher=RONA
AppPublisherURL=https://github.com/danartriyudistira/rona
AppSupportURL=https://github.com/danartriyudistira/rona/issues
AppUpdatesURL=https://github.com/danartriyudistira/rona/releases
DefaultDirName={localappdata}\Programs\RONA
DefaultGroupName=RONA
DisableProgramGroupPage=yes
DisableReadyPage=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseFilename}
SetupIconFile={#SourceDir}\resources\branding\icon.ico
UninstallDisplayIcon={app}\rona.exe
UninstallDisplayName=RONA {#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupLogging=yes
CloseApplications=yes
RestartApplications=no
MinVersion=10.0
; File version resource is verified by the in-app updater (GetFileVersionInfo).
VersionInfoVersion={#AppVersion}.0
VersionInfoProductVersion={#AppVersion}
VersionInfoProductName=RONA
VersionInfoDescription=RONA {#AppVersion} Setup
VersionInfoCompany=RONA
VersionInfoCopyright=GPL-3.0

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\RONA"; Filename: "{app}\rona.exe"; WorkingDir: "{app}"
Name: "{group}\Rona Stage Mapping"; Filename: "{app}\rona-stage-mapping.exe"; WorkingDir: "{app}"
Name: "{group}\Uninstall RONA"; Filename: "{uninstallexe}"
Name: "{autodesktop}\RONA"; Filename: "{app}\rona.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\rona.exe"; Description: "{cm:LaunchProgram,RONA}"; Flags: nowait postinstall skipifsilent

; No [UninstallDelete] for user data: settings (%APPDATA%\rona) and projects are kept.
