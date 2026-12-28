; Inno Setup script for the Windows installer. Run through build-windows.ps1.
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif

[Setup]
; Never change it: this is how a new version replaces the old one
AppId={{6E0D0C52-5B0B-4B51-9C0E-3B8B6C1B7A41}
AppName=GeoSzkic
AppVersion={#AppVersion}
AppPublisher=kuba-guider
AppPublisherURL=https://github.com/kuba-guider/GeoSzkic
DefaultDirName={autopf}\GeoSzkic
DefaultGroupName=GeoSzkic
DisableProgramGroupPage=yes
; Installs for the current user without administrator rights
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=..\dist
OutputBaseFilename=GeoSzkic-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes
SetupIconFile=icon\GeoSzkic.ico
UninstallDisplayIcon={app}\GeoSzkic.exe

[Languages]
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[InstallDelete]
; Old libraries must not stay behind after an update
Type: files; Name: "{app}\*.dll"
; The program was called geoTools up to version 0.2.0
Type: files; Name: "{app}\geoTools.exe"
Type: files; Name: "{autoprograms}\geoTools.lnk"
Type: files; Name: "{autodesktop}\geoTools.lnk"

[Files]
Source: "..\dist\GeoSzkic\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\GeoSzkic"; Filename: "{app}\GeoSzkic.exe"
Name: "{autodesktop}\GeoSzkic"; Filename: "{app}\GeoSzkic.exe"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\geoTools.dxf"; ValueType: none; Flags: deletekey dontcreatekey
Root: HKA; Subkey: "Software\Classes\.dxf\OpenWithProgids"; ValueType: none; ValueName: "geoTools.dxf"; Flags: deletevalue dontcreatekey
; Adds GeoSzkic to "Open with" for .dxf files without changing the default program
Root: HKA; Subkey: "Software\Classes\GeoSzkic.dxf"; ValueType: string; ValueData: "DXF"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\GeoSzkic.dxf\shell\open\command"; ValueType: string; ValueData: """{app}\GeoSzkic.exe"" ""%1"""
; Projects open in GeoSzkic
Root: HKA; Subkey: "Software\Classes\GeoSzkic.project"; ValueType: string; ValueData: "Projekt GeoSzkic"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\GeoSzkic.project\DefaultIcon"; ValueType: string; ValueData: "{app}\GeoSzkic.exe,0"
Root: HKA; Subkey: "Software\Classes\GeoSzkic.project\shell\open\command"; ValueType: string; ValueData: """{app}\GeoSzkic.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\.geoszkic"; ValueType: string; ValueData: "GeoSzkic.project"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.dxf\OpenWithProgids"; ValueType: string; ValueName: "GeoSzkic.dxf"; ValueData: ""; Flags: uninsdeletevalue

[Run]
Filename: "{app}\GeoSzkic.exe"; Description: "{cm:LaunchProgram,GeoSzkic}"; Flags: nowait postinstall skipifsilent

[Code]
// [InstallDelete] tries only once. Another program, e.g. an antivirus, can hold the old
// file for a moment, so it is tried again here for up to 10 seconds.
procedure CurStepChanged(CurStep: TSetupStep);
var
  Old: String;
  I: Integer;
begin
  if CurStep <> ssPostInstall then
    Exit;
  Old := ExpandConstant('{app}\geoTools.exe');
  for I := 1 to 20 do
  begin
    if not FileExists(Old) then
      Break;
    if DeleteFile(Old) then
      Break;
    Sleep(500);
  end;
end;
