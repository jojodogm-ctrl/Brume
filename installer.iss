#define Version GetStringFileInfo("dist\Brume.exe", "ProductVersion")
#define Bootstrapper "MicrosoftEdgeWebview2Setup.exe"

[Setup]
AppId=Brume.Browser
AppName=Brume
AppVersion={#Version}
AppVerName=Brume {#Version}
VersionInfoVersion={#GetVersionNumbersString("dist\Brume.exe")}
VersionInfoDescription=Installation de Brume
DefaultDirName={localappdata}\Programs\Brume
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
AppMutex=Local\Brume.Browser
ChangesAssociations=yes
Uninstallable=not PortableUpdate
CreateUninstallRegKey=not PortableUpdate
SetupMutex=Local\Brume.Setup
UninstallDisplayIcon={app}\Brume.exe
SetupIconFile=src\brume.ico
WizardStyle=modern dynamic windows11
WizardSmallImageFile=.deps\installer\logo.png
WizardImageFile=.deps\installer\alpine.png
OutputDir=.deps\installer
OutputBaseFilename=Brume-Setup-x64
Compression=lzma2
SolidCompression=yes

[Languages]
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"

[Messages]
FinishedLabel=Brume est prêt.%n%nRetrouve les extensions et les mises à jour dans les paramètres de Brume.

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Check: CanCreateShortcut

[Files]
Source: ".deps\installer\{#Bootstrapper}"; Flags: dontcopy
#include ".deps\installer\payload.iss"

[Icons]
Name: "{userprograms}\Brume"; Filename: "{app}\Brume.exe"; WorkingDir: "{app}"; Check: FirstInstall
Name: "{userdesktop}\Brume"; Filename: "{app}\Brume.exe"; WorkingDir: "{app}"; Tasks: desktopicon; Check: CanCreateShortcut

[Run]
Filename: "{app}\Brume.exe"; Parameters: "--register-browser"; Flags: runhidden waituntilterminated; Check: not PortableUpdate
Filename: "{app}\Brume.exe"; Description: "Ouvrir Brume"; Flags: postinstall nowait skipifsilent

[UninstallRun]
Filename: "{app}\Brume.exe"; Parameters: "--unregister-browser"; Flags: runhidden waituntilterminated; RunOnceId: "BrumeBrowser"

[Code]
var
  Existing, Repair: Boolean;
  Heading, Description, Button: String;
  Unchanged: TStringList;

function PortableUpdate: Boolean;
begin
  Result := ExpandConstant('{param:PORTABLE|0}') = '1';
end;

function FirstInstall: Boolean;
begin
  Result := not Existing and not PortableUpdate;
end;

function CanCreateShortcut: Boolean;
begin
  Result := FirstInstall and not FileExists(ExpandConstant('{userdesktop}\Brume.lnk'));
end;

procedure InitializeWizard;
var
  Exe, Previous: String;
  Installed, Target: Int64;
begin
  Exe := AddBackslash(WizardDirValue) + 'Brume.exe';
  Existing := FileExists(Exe) or FileExists(AddBackslash(WizardDirValue) + 'unins000.dat');
  if not Existing then begin
    Log('Brume: fresh install');
    exit;
  end;
  Repair := not GetPackedVersion(Exe, Installed);
  if not Repair then begin
    Previous := VersionToStr(Installed);
    if Copy(Previous, Length(Previous) - 1, 2) = '.0' then Delete(Previous, Length(Previous) - 1, 2);
    if not StrToVersion('{#Version}', Target) then exit;
    if ComparePackedVersion(Installed, Target) > 0 then exit;
    Repair := SamePackedVersion(Installed, Target);
  end;
  if Repair then begin
    Heading := 'Réparation de Brume';
    Description := 'Vérifier et réparer Brume {#Version}';
    Button := '&Réparer';
    Log('Brume: repair {#Version}');
  end else begin
    Heading := 'Mise à jour de Brume';
    Description := 'Brume ' + Previous + ' → {#Version}';
    Button := 'Mettre à &jour';
    Log('Brume: update ' + Previous + ' to {#Version}');
  end;
  WizardForm.Caption := Heading;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if Heading = '' then exit;
  if (CurPageID = wpReady) or (CurPageID = wpInstalling) then begin
    WizardForm.PageNameLabel.Caption := Heading;
    WizardForm.PageDescriptionLabel.Caption := Description;
  end;
  if CurPageID = wpReady then begin
    WizardForm.ReadyLabel.Caption := 'Seuls les fichiers modifiés ou manquants seront remplacés.'#13#10 +
      'Tes favoris, tes connexions et tes réglages sont conservés.';
    WizardForm.NextButton.Caption := Button;
  end;
  if CurPageID = wpFinished then begin
    if Repair then WizardForm.FinishedHeadingLabel.Caption := 'Réparation terminée'
    else WizardForm.FinishedHeadingLabel.Caption := 'Mise à jour terminée';
    WizardForm.FinishedLabel.Caption := 'Brume {#Version} est prêt.';
  end;
end;

function NeedsFile(Hash: String): Boolean;
var
  Path: String;
begin
  Result := True;
  Path := ExpandConstant(CurrentFilename);
  if not FileExists(Path) then exit;
  if Unchanged = nil then begin
    Unchanged := TStringList.Create;
    Unchanged.Sorted := True;
  end;
  if Unchanged.IndexOf(Path) >= 0 then begin
    Result := False;
    exit;
  end;
  try
    Result := CompareText(GetSHA256OfFile(Path), Hash) <> 0;
    if not Result then Unchanged.Add(Path);
  except
    Log('Could not compare ' + Path);
  end;
end;

procedure DeinitializeSetup;
begin
  if Unchanged <> nil then Unchanged.Free;
end;

function HasRuntime(Root: Integer): Boolean;
var
  Version: String;
begin
  Result := RegQueryStringValue(Root,
    'Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', 'pv', Version)
    and (Version <> '') and (Version <> '0.0.0.0');
end;

function WebViewInstalled: Boolean;
begin
  Result := HasRuntime(HKLM32) or HasRuntime(HKCU);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Installed, Target: Int64;
  Page: TOutputMarqueeProgressWizardPage;
begin
  Result := '';
  if GetPackedVersion(ExpandConstant('{app}\Brume.exe'), Installed) and
     StrToVersion('{#Version}', Target) and (ComparePackedVersion(Installed, Target) > 0) then begin
    Log('Brume: blocked downgrade from ' + VersionToStr(Installed) + ' to {#Version}');
    Result := 'Une version plus récente de Brume est déjà installée. Les fichiers sont conservés.';
    exit;
  end;
  if WebViewInstalled then exit;
  Page := CreateOutputMarqueeProgressPage('Installation de Microsoft Edge WebView2',
    'Brume utilise ce moteur pour afficher les pages web.');
  Page.SetText('Téléchargement depuis Microsoft…', '');
  Page.Show;
  try
    Page.Animate;
    ExtractTemporaryFile('{#Bootstrapper}');
    if not Exec(ExpandConstant('{tmp}\{#Bootstrapper}'), '/silent /install', '', SW_SHOWNORMAL,
                ewWaitUntilTerminated, Code) or not WebViewInstalled then
      Result := 'Impossible d’installer WebView2. Vérifie ta connexion Internet et réessaie.'#13#10 +
        'https://developer.microsoft.com/microsoft-edge/webview2/';
  finally
    Page.Hide;
  end;
end;
