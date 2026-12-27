; Inno Setup script for SyncPlay. Build it with packaging\build_installer.ps1, which stages the
; files first and passes MyAppVersion and StageDir.
;
; SyncPlay's own updater starts it with /SILENT /RELAUNCH=1: wait for the app to close, show only
; the progress, start the new version.

#ifndef MyAppVersion
  #error Build this with packaging\build_installer.ps1
#endif
#ifndef StageDir
  #define StageDir "stage"
#endif

#define MyAppName "SyncPlay"
#define MyAppPublisher "Amir Salar Saberi"
#define MyAppURL "https://github.com/AMIRSRAD/SyncPlay"
#define MyAppExeName "SyncPlay.exe"

[Setup]
; The same AppId since 1.0, so this upgrades 1.x in place.
AppId={{8B5D2C1A-4F3E-4A9B-9C7D-1E2F3A4B5C6D}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
VersionInfoVersion={#MyAppVersion}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#MyAppExeName}
SetupIconFile=..\assets\SyncPlay.ico
; Qt 6 needs Windows 10 1809.
MinVersion=10.0.17763
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
; A running SyncPlay may be in the middle of a film with friends: ask, never close it ourselves.
CloseApplications=no
; The registry entries and settings below belong to the person who uses SyncPlay.
UsedUserAreasWarning=no
OutputDir=dist
OutputBaseFilename=SyncPlay-Setup-{#MyAppVersion}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[InstallDelete]
; What an earlier version put here and this one may no longer use. Only our own names: somebody
; may have chosen a folder with other things in it.
Type: filesandordirs; Name: "{app}\assets"
Type: filesandordirs; Name: "{app}\qml"
Type: filesandordirs; Name: "{app}\plugins"
Type: filesandordirs; Name: "{app}\licenses"
Type: files; Name: "{app}\Qt6*.dll"
Type: files; Name: "{app}\datachannel.dll"
Type: files; Name: "{app}\juice.dll"
Type: files; Name: "{app}\legacy.dll"
Type: files; Name: "{app}\libcrypto-3-x64.dll"
Type: files; Name: "{app}\libssl-3-x64.dll"
Type: files; Name: "{app}\miniupnpc.dll"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Registry]
; syncplay:// invite links open the app, which asks before joining.
Root: HKA; Subkey: "Software\Classes\syncplay"; ValueType: string; ValueData: "URL:SyncPlay Session Link"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\syncplay"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\syncplay\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

[UninstallDelete]
; Compiled shaders, nothing of the user's.
Type: filesandordirs; Name: "{localappdata}\SyncPlay2\cache"
Type: dirifempty; Name: "{localappdata}\SyncPlay2"

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
; After an update from inside the app. As the user, not as administrator: otherwise Explorer could
; not drop files on it.
Filename: "{app}\{#MyAppExeName}"; Flags: nowait runasoriginaluser; Check: IsUpdate

[Code]
const
  RunningMutex = 'Local\SyncPlay_SingleInstance'; { held by every running 1.x and 2.x }

function IsUpdate: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:RELAUNCH|0}') = '1');
end;

{ True once no SyncPlay runs. Asks as often as needed; the person closes it, not we. }
function AskToClose(const What: String): Boolean;
begin
  Result := True;
  while Result and CheckForMutexes(RunningMutex) do
    Result := SuppressibleMsgBox('SyncPlay is open. Close all its windows, then choose OK to ' + What + '.',
                                 mbInformation, MB_OKCANCEL, IDCANCEL) = IDOK;
end;

function InitializeSetup: Boolean;
var
  Waited: Integer;
begin
  { The updater starts us while the app is still saying goodbye to the room. }
  Waited := 0;
  if ExpandConstant('{param:RELAUNCH|0}') = '1' then
    while CheckForMutexes(RunningMutex) and (Waited < 20000) do
    begin
      Sleep(200);
      Waited := Waited + 200;
    end;
  Result := AskToClose('install');
end;

function InitializeUninstall: Boolean;
begin
  Result := AskToClose('uninstall');
end;

{ The app writes these itself, for the person who uses it. Another copy of SyncPlay may have
  taken them over; then they stay. }
procedure RemoveOwnKeys;
var
  Extensions: TArrayOfString;
  Command, Base: String;
  I: Integer;
begin
  Base := 'Software\Classes\';
  if RegQueryStringValue(HKCU, Base + 'SyncPlay.Video\shell\open\command', '', Command)
     and (Pos(Lowercase(ExpandConstant('{app}\')), Lowercase(Command)) > 0) then
  begin
    Extensions := ['.mp4', '.mkv', '.mov', '.avi', '.webm', '.m4v', '.ts', '.m2ts', '.wmv', '.flv', '.mpg', '.mpeg'];
    for I := 0 to GetArrayLength(Extensions) - 1 do
      RegDeleteValue(HKCU, Base + Extensions[I] + '\OpenWithProgids', 'SyncPlay.Video');
    RegDeleteKeyIncludingSubkeys(HKCU, Base + 'SyncPlay.Video');
    RegDeleteKeyIncludingSubkeys(HKCU, Base + 'Applications\{#MyAppExeName}');
  end;
  if RegQueryStringValue(HKCU, Base + 'syncplay\shell\open\command', '', Command)
     and (Pos(Lowercase(ExpandConstant('{app}\')), Lowercase(Command)) > 0) then
    RegDeleteKeyIncludingSubkeys(HKCU, Base + 'syncplay');
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Data: String;
begin
  if Step <> usPostUninstall then
    exit;
  RemoveOwnKeys;
  Data := ExpandConstant('{userappdata}\SyncPlay2');
  if DirExists(Data)
     and (SuppressibleMsgBox('Also delete your SyncPlay settings, the list of films you watched and your chats?',
                             mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES) then
    DelTree(Data, True, True, True);
end;
