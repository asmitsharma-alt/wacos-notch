[Setup]
AppId={{E450E04C-E929-45A5-8BD0-406A7AB6370D}
AppName=WacOS Notch
AppVersion=1.2.7
AppPublisher=WacOS Notch contributors
AppPublisherURL=https://wacos-notch.pages.dev
AppMutex=Local\StandaloneWacOSNotch
AppSupportURL=https://github.com/asmitsharma-alt/wacos-notch/issues
AppUpdatesURL=https://github.com/asmitsharma-alt/wacos-notch/releases
DefaultDirName={localappdata}\Programs\WacOS Notch
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
UninstallDisplayIcon={app}\WacOSNotch.exe
LicenseFile=..\LICENSE
OutputDir=..\out\installer
OutputBaseFilename=WacOSNotch-Setup-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\out\Release\WacOSNotch.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"

[Icons]
Name: "{autoprograms}\WacOS Notch"; Filename: "{app}\WacOSNotch.exe"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "WacOSNotch"; Flags: uninsdeletevalue

[Run]
Filename: "{app}\WacOSNotch.exe"; Description: "Launch WacOS Notch"; Flags: nowait postinstall skipifsilent
