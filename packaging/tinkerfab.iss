; Inno Setup script. Build with:
;   ISCC /DAppDir=<bundle folder> /DOutDir=<output folder> packaging\tinkerfab.iss
[Setup]
AppId={{7C1B5B0E-5F0A-4E55-9E2D-7B6A3B1F4C21}
AppName=TinkerFab
AppVersion=0.1.0
DefaultDirName={autopf}\TinkerFab
DefaultGroupName=TinkerFab
DisableProgramGroupPage=yes
; Installs for the current user, so no administrator password is needed.
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=TinkerFab-0.1.0-windows-x64-setup
Compression=lzma2
SolidCompression=yes
UninstallDisplayIcon={app}\tinkerfab.exe
SetupIconFile=icon\tinkerfab.ico

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"

[Files]
Source: "{#AppDir}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{group}\TinkerFab"; Filename: "{app}\tinkerfab.exe"
Name: "{autodesktop}\TinkerFab"; Filename: "{app}\tinkerfab.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\tinkerfab.exe"; Description: "Start TinkerFab"; Flags: nowait postinstall skipifsilent
