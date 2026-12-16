; Inno Setup script for Landscapize (blurred-sides OFX plugin for VEGAS Pro).
; Build it with build-installer.ps1 in the repo root, which builds the plugin
; first and passes the version. Output: dist\LandscapizeSetup-<version>.exe
;
; Installs:
;   OFX bundle  -> C:\Program Files\Common Files\OFX\Plugins\Landscapize.ofx.bundle
;   Extension   -> C:\ProgramData\VEGAS Pro\Application Extensions\Landscapize.VegasExtension.dll
;   Script      -> <each VEGAS Pro install>\Script Menu\Landscapize Selected Events.cs
;   Uninstaller -> C:\Program Files\Landscapize

#ifndef AppVersion
  #define AppVersion "0.0"
#endif
#define Root AddBackslash(SourcePath) + ".."
#define ScriptName "Landscapize Selected Events.cs"

[Setup]
AppId={{2CA846D6-CB73-4526-804E-EB6621793890}
AppName=Landscapize for VEGAS Pro
AppVersion={#AppVersion}
AppVerName=Landscapize {#AppVersion} for VEGAS Pro
AppPublisher=John Merritt
DefaultDirName={commonpf64}\Landscapize
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Root}\dist
OutputBaseFilename=LandscapizeSetup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayName=Landscapize for VEGAS Pro
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#AppVersion}
VersionInfoDescription=Landscapize for VEGAS Pro setup

[Files]
Source: "{#Root}\build\Landscapize.ofx.bundle\*"; DestDir: "{commoncf64}\OFX\Plugins\Landscapize.ofx.bundle"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Root}\build\extension\Landscapize.VegasExtension.dll"; DestDir: "{commonappdata}\VEGAS Pro\Application Extensions"; Flags: ignoreversion
; Kept here so the code below can copy it into each VEGAS Script Menu.
Source: "{#Root}\scripts\{#ScriptName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Root}\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Messages]
FinishedLabel=Landscapize is installed.%n%nStart VEGAS Pro and find Landscapize under Video FX. If it isn't listed, hold Ctrl+Shift while VEGAS starts and choose "Delete all cached application data".

[Code]
const
  VegasRunningMsg = 'VEGAS Pro is running. Close it, then click Retry.';

function VegasIsRunning(): Boolean;
var
  Locator, Service, Procs: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    { VEGAS executables are named vegas150.exe, vegas230.exe, ... }
    Procs := Service.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name LIKE ''vegas[0-9]%.exe''');
    Result := Procs.Count > 0;
  except
    Result := False;
  end;
end;

function WaitForVegasClosed(): Boolean;
begin
  Result := True;
  while VegasIsRunning() do
    if SuppressibleMsgBox(VegasRunningMsg, mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then
    begin
      Result := False;
      Exit;
    end;
end;

{ Copies (or, when Install is False, deletes) the helper script for every
  "VEGAS Pro *" folder that has a Script Menu. Returns how many were found. }
function ForEachScriptMenu(Install: Boolean): Integer;
var
  Base, Menu: String;
  Rec: TFindRec;
begin
  Result := 0;
  Base := ExpandConstant('{commonpf64}\VEGAS\');
  if FindFirst(Base + 'VEGAS Pro*', Rec) then
  try
    repeat
      if (Rec.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
      begin
        Menu := Base + Rec.Name + '\Script Menu';
        if DirExists(Menu) then
        begin
          Result := Result + 1;
          if Install then
          begin
            if FileCopy(ExpandConstant('{app}\{#ScriptName}'), Menu + '\{#ScriptName}', False) then
              Log('Script installed to ' + Menu)
            else
              Log('Could not copy script to ' + Menu);
          end
          else
            DeleteFile(Menu + '\{#ScriptName}');
        end;
      end;
    until not FindNext(Rec);
  finally
    FindClose(Rec);
  end;
end;

function InitializeSetup(): Boolean;
begin
  Result := WaitForVegasClosed();
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    if ForEachScriptMenu(True) = 0 then
      SuppressibleMsgBox('No VEGAS Pro installation was found in ' + ExpandConstant('{commonpf64}\VEGAS') + '.' + #13#10#13#10 +
        'The Landscapize effect and extension are installed anyway, but the "Landscapize Selected Events" script ' +
        'was not added to Tools > Scripting. Install VEGAS Pro and run this setup again to add it.',
        mbInformation, MB_OK, IDOK);
end;

function InitializeUninstall(): Boolean;
begin
  Result := WaitForVegasClosed();
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
    ForEachScriptMenu(False);
end;
