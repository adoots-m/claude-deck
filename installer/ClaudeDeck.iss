; Inno Setup script for the Claude Deck helper  (https://jrsoftware.org/isinfo.php)
; Build the app first (helper\build_exe.bat), then:  ISCC.exe ClaudeDeck.iss
; CI passes /DAppVersion=x.y.z

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{6E2D8F0B-4C1A-4B7E-9D51-3A8C2F7E91D4}
AppName=Claude Deck
AppVersion={#AppVersion}
AppPublisher=Claude Deck (community project)
AppPublisherURL=https://github.com/adoots-m/claude-deck
AppSupportURL=https://github.com/adoots-m/claude-deck/issues
DefaultDirName={localappdata}\Programs\ClaudeDeck
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputBaseFilename=ClaudeDeck-Setup
OutputDir=Output
SetupIconFile=..\helper\assets\claude_deck.ico
UninstallDisplayIcon={app}\ClaudeDeck.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
AppMutex=ClaudeDeckHelperV1
CloseApplications=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
LicenseFile=..\LICENSE

[Tasks]
Name: "autostart"; Description: "Start Claude Deck when I sign in to Windows"
Name: "claudecode"; Description: "Connect Claude Code (adds hooks to %USERPROFILE%\.claude\settings.json, with a backup)"; Flags: unchecked
Name: "desktopicon"; Description: "Desktop shortcut"; Flags: unchecked

[Files]
Source: "..\helper\dist\ClaudeDeck\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\Claude Deck"; Filename: "{app}\ClaudeDeck.exe"
Name: "{userdesktop}\Claude Deck"; Filename: "{app}\ClaudeDeck.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "ClaudeDeck"; ValueData: """{app}\ClaudeDeck.exe"""; Tasks: autostart; Flags: uninsdeletevalue

[Run]
Filename: "{app}\ClaudeDeck.exe"; Parameters: "--install-hooks --quiet"; Tasks: claudecode; Flags: runhidden waituntilterminated
Filename: "{app}\ClaudeDeck.exe"; Description: "Start Claude Deck now"; Flags: postinstall nowait skipifsilent

[UninstallRun]
Filename: "{cmd}"; Parameters: "/c taskkill /im ClaudeDeck.exe /f"; Flags: runhidden; RunOnceId: "StopApp"
Filename: "{app}\ClaudeDeck.exe"; Parameters: "--uninstall-hooks --quiet"; Flags: runhidden waituntilterminated; RunOnceId: "RemoveHooks"
Filename: "{cmd}"; Parameters: "/c reg delete HKCU\Software\Microsoft\Windows\CurrentVersion\Run /v ClaudeDeck /f"; Flags: runhidden; RunOnceId: "RemoveAutostart"
