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
Source: "dist\Brume.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\WebView2Loader.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\GUIDE.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\lz4-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\yyjson-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\WebView2-LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\WebView2-NOTICE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "dist\Extensions\*"; DestDir: "{app}\Extensions"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{userprograms}\Brume"; Filename: "{app}\Brume.exe"; WorkingDir: "{app}"; Check: not PortableUpdate
Name: "{userdesktop}\Brume"; Filename: "{app}\Brume.exe"; WorkingDir: "{app}"; Tasks: desktopicon; Check: CanCreateShortcut

[Run]
Filename: "{app}\Brume.exe"; Parameters: "--register-browser"; Flags: runhidden waituntilterminated
Filename: "{app}\Brume.exe"; Description: "Ouvrir Brume"; Flags: postinstall nowait skipifsilent

[UninstallRun]
Filename: "{app}\Brume.exe"; Parameters: "--unregister-browser"; Flags: runhidden waituntilterminated; RunOnceId: "BrumeBrowser"

[Code]
function PortableUpdate: Boolean;
begin
  Result := ExpandConstant('{param:PORTABLE|0}') = '1';
end;

function CanCreateShortcut: Boolean;
begin
  Result := not PortableUpdate and not FileExists(ExpandConstant('{userdesktop}\Brume.lnk'));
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
  Page: TOutputMarqueeProgressWizardPage;
begin
  Result := '';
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
