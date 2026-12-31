#define Stage "..\out\windows"
#define Home "https://github.com/DailyXplorer/Bloodflow"
#define Desktop "bin\bloodflow-gui.exe"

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
Type: filesandordirs; Name: "{app}\bin"
Type: filesandordirs; Name: "{app}\assets"

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\Bloodflow"; Filename: "{app}\{#Desktop}"; AppUserModelID: "DailyXplorer.Bloodflow"
Name: "{autodesktop}\Bloodflow"; Filename: "{app}\{#Desktop}"; AppUserModelID: "DailyXplorer.Bloodflow"; Tasks: desktopicon

[Run]
Filename: "{app}\{#Desktop}"; Description: "{cm:LaunchProgram,Bloodflow}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\cmdkey.exe"; Parameters: "/delete:bloodflow/deezer"; Flags: runhidden; RunOnceId: "ForgetSession"

[UninstallDelete]
Type: filesandordirs; Name: "{localappdata}\bloodflow"

[Code]
const
  NothingToClose = 128;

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

procedure CurStepChanged(Step: TSetupStep);
var
  Path: String;
begin
  if Step <> ssPostInstall then exit;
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
  CloseProgram('/IM bloodflow-gui.exe');
  CloseProgram('/F /IM bloodflow.exe');
  SavePath(PathWithout(ExpandConstant('{app}\bin')));
end;
