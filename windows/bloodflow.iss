#define Stage "..\out\windows"
#define Home "https://github.com/DailyXplorer/Bloodflow"
#define Desktop "bin\bloodflow-gui.exe"
#define Alone "BloodflowSetup"

[Setup]
AppId={{6E1C2B0A-8C0B-4D52-9E0F-5B1B7D1F4A57}
AppName=Bloodflow
AppVersion={#Version}
AppVerName=Bloodflow {#Version}
AppPublisher=DailyXplorer
AppPublisherURL={#Home}
AppSupportURL={#Home}/issues
AppUpdatesURL={#Home}/releases/latest
VersionInfoVersion={#Version}
DefaultDirName={autopf}\Bloodflow
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
CloseApplications=yes
RestartApplications=no
SetupMutex={#Alone}
ChangesEnvironment=yes
WizardStyle=modern
SetupIconFile=..\packages\gui\windows\bloodflow.ico
UninstallDisplayIcon={app}\{#Desktop}
UninstallDisplayName=Bloodflow
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\out
OutputBaseFilename=Bloodflow-setup

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"
Name: "de"; MessagesFile: "compiler:Languages\German.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "it"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "pt"; MessagesFile: "compiler:Languages\Portuguese.isl"

[CustomMessages]
en.AddToPath=Add the bloodflow command to the terminal
fr.AddToPath=Ajouter la commande bloodflow au terminal
de.AddToPath=Den Befehl bloodflow im Terminal verfügbar machen
es.AddToPath=Añadir el comando bloodflow al terminal
it.AddToPath=Aggiungere il comando bloodflow al terminale
pt.AddToPath=Adicionar o comando bloodflow ao terminal

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked
Name: "path"; Description: "{cm:AddToPath}"

[InstallDelete]
Type: filesandordirs; Name: "{app}\bin"; Check: not IsUpdate
Type: filesandordirs; Name: "{app}\assets"; Check: not IsUpdate

; An update lands beside the version in use. The last file to land starts the exchange, where an error still undoes the installation.
[Files]
Source: "{#Stage}\*"; Excludes: "\version"; DestDir: "{code:Landing}"; Flags: ignoreversion recursesubdirs
Source: "{#Stage}\version"; DestDir: "{code:Landing}"; Flags: ignoreversion; AfterInstall: TakePlace

[Icons]
Name: "{autoprograms}\Bloodflow"; Filename: "{app}\{#Desktop}"; AppUserModelID: "DailyXplorer.Bloodflow"
Name: "{autodesktop}\Bloodflow"; Filename: "{app}\{#Desktop}"; AppUserModelID: "DailyXplorer.Bloodflow"; Tasks: desktopicon

[Run]
Filename: "{app}\{#Desktop}"; Description: "{cm:LaunchProgram,Bloodflow}"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#Desktop}"; Flags: nowait; Check: ReopensApp

[UninstallRun]
Filename: "{sys}\cmdkey.exe"; Parameters: "/delete:bloodflow/deezer"; Flags: runhidden; RunOnceId: "ForgetSession"

[UninstallDelete]
Type: filesandordirs; Name: "{localappdata}\bloodflow"
; Setup remembers the files of an update where they landed, not where they are now.
Type: filesandordirs; Name: "{app}\bin"
Type: filesandordirs; Name: "{app}\assets"
Type: filesandordirs; Name: "{app}\licenses"
Type: files; Name: "{app}\version"
Type: filesandordirs; Name: "{app}\next"
Type: filesandordirs; Name: "{app}\old"

[Code]
const
  NothingToClose = 128;
  PartCount = 4;

var
  Home: String;
  HasMoved, IsFinished: Boolean;

function UserPath(): String;
begin
  if not RegQueryStringValue(HKCU, 'Environment', 'Path', Result) then Result := '';
end;

function PathWithout(Folder: String): String;
var
  Spot: Integer;
begin
  Result := ';' + UserPath() + ';';
  Spot := Pos(';' + Lowercase(Folder) + ';', Lowercase(Result));
  if Spot > 0 then Delete(Result, Spot, Length(Folder) + 1);
  Result := Copy(Result, 2, Length(Result) - 2);
end;

procedure SavePath(Path: String);
begin
  if Path <> UserPath() then RegWriteExpandStringValue(HKCU, 'Environment', 'Path', Path);
end;

function IsAsked(Name: String): Boolean;
begin
  Result := ExpandConstant('{param:' + Name + '|0}') = '1';
end;

function ReopensApp(): Boolean;
begin
  Result := IsAsked('REOPEN');
end;

function IsUpdate(): Boolean;
begin
  Result := IsAsked('UPDATE');
end;

function Landing(Param: String): String;
begin
  Result := ExpandConstant('{app}');
  if IsUpdate() then Result := Result + '\next';
end;

function Part(Number: Integer): String;
begin
  case Number of
    0: Result := '\bin';
    1: Result := '\assets';
    2: Result := '\licenses';
  else
    Result := '\version';
  end;
end;

// Windows renames the folder of a program that runs, but never opens that program for writing.
function IsFree(Name: String): Boolean;
var
  Stream: TFileStream;
begin
  Result := True;
  if not FileExists(Name) then exit;
  try
    Stream := TFileStream.Create(Name, fmOpenReadWrite or fmShareDenyNone);
    Stream.Free;
  except
    Result := False;
  end;
end;

function IsClosed(): Boolean;
begin
  Result := IsFree(Home + '\{#Desktop}') and IsFree(Home + '\bin\bloodflow.exe');
end;

function MovePart(Name, Source, Target: String): Boolean;
begin
  Result := not FileExists(Home + Source + Name) and not DirExists(Home + Source + Name);
  if not Result then Result := RenameFile(Home + Source + Name, Home + Target + Name);
end;

// Moves every part or none.
function MoveParts(Source, Target: String): Boolean;
var
  Moved: Integer;
begin
  Moved := 0;
  while (Moved < PartCount) and MovePart(Part(Moved), Source, Target) do Moved := Moved + 1;
  Result := Moved = PartCount;
  if Result then exit;
  while Moved > 0 do begin
    Moved := Moved - 1;
    MovePart(Part(Moved), Target, Source);
  end;
end;

procedure DropSides();
begin
  DelTree(Home + '\next', True, True, True);
  DelTree(Home + '\old', True, True, True);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  Home := ExpandConstant('{app}');
  MoveParts('\old', '');
  DropSides();
  if IsUpdate() then ForceDirectories(Home + '\old');
end;

procedure TakePlace();
var
  Tries: Integer;
begin
  if not IsUpdate() then exit;
  for Tries := 1 to 60 do begin
    HasMoved := IsClosed() and MoveParts('', '\old') and MoveParts('\next', '');
    if HasMoved then exit;
    MoveParts('\old', '');
    Sleep(250);
  end;
  RaiseException('Bloodflow is still open, or a file of it is in use.');
end;

procedure DeinitializeSetup();
var
  Answer: Integer;
begin
  if (Home = '') or IsFinished then exit;
  if not HasMoved and MoveParts('\old', '') then DropSides();
  if ReopensApp() and IsClosed() then Exec(Home + '\{#Desktop}', '', '', SW_SHOWNORMAL, ewNoWait, Answer);
end;

procedure CurStepChanged(Step: TSetupStep);
var
  Path: String;
begin
  if Step <> ssPostInstall then exit;
  IsFinished := True;
  DropSides();
  Path := PathWithout(ExpandConstant('{app}\bin'));
  if WizardIsTaskSelected('path') then begin
    if (Path <> '') and (Path[Length(Path)] <> ';') then Path := Path + ';';
    Path := Path + ExpandConstant('{app}\bin');
  end;
  SavePath(Path);
end;

procedure CloseProgram(Order: String);
var
  Tries, Answer: Integer;
begin
  for Tries := 1 to 20 do begin
    Exec(ExpandConstant('{sys}\taskkill.exe'), Order, '', SW_HIDE, ewWaitUntilTerminated, Answer);
    if Answer = NothingToClose then exit;
    Sleep(250);
  end;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
begin
  if Step <> usUninstall then exit;
  // Closing the app installs an update that waits, which would bring back what goes away here.
  CreateMutex('{#Alone}');
  CloseProgram('/IM bloodflow-gui.exe');
  CloseProgram('/F /IM bloodflow.exe');
  SavePath(PathWithout(ExpandConstant('{app}\bin')));
end;
