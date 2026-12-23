; Inno Setup script for the Windows installer. Run through build-windows.ps1.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
AppId={{6E0D0C52-5B0B-4B51-9C0E-3B8B6C1B7A41}
AppName=geoTools
AppVersion={#AppVersion}
AppPublisher=kuba-guider
AppPublisherURL=https://github.com/kuba-guider/GeoTools
DefaultDirName={autopf}\geoTools
DefaultGroupName=geoTools
DisableProgramGroupPage=yes
; Installs for the current user without administrator rights
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=geoTools-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes
UninstallDisplayIcon={app}\geoTools.exe

[Languages]
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[InstallDelete]
; Old libraries must not stay behind after an update
Type: files; Name: "{app}\*.dll"

[Files]
Source: "..\dist\geoTools\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\geoTools"; Filename: "{app}\geoTools.exe"
Name: "{autodesktop}\geoTools"; Filename: "{app}\geoTools.exe"; Tasks: desktopicon

[Registry]
; Adds geoTools to "Open with" for .dxf files without changing the default program
Root: HKA; Subkey: "Software\Classes\geoTools.dxf"; ValueType: string; ValueData: "DXF"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\geoTools.dxf\shell\open\command"; ValueType: string; ValueData: """{app}\geoTools.exe"" ""%1"""
; Projects open in geoTools
Root: HKA; Subkey: "Software\Classes\geoTools.project"; ValueType: string; ValueData: "Projekt geoTools"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\geoTools.project\DefaultIcon"; ValueType: string; ValueData: "{app}\geoTools.exe,0"
Root: HKA; Subkey: "Software\Classes\geoTools.project\shell\open\command"; ValueType: string; ValueData: """{app}\geoTools.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\.geotools"; ValueType: string; ValueData: "geoTools.project"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.dxf\OpenWithProgids"; ValueType: string; ValueName: "geoTools.dxf"; ValueData: ""; Flags: uninsdeletevalue

[Run]
Filename: "{app}\geoTools.exe"; Description: "{cm:LaunchProgram,geoTools}"; Flags: nowait postinstall skipifsilent
