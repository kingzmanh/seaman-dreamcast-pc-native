; Seaman (Dreamcast) - PC native: installer
; Build: ./build.sh, then ISCC installer\seaman.iss -> installer\Output\Seaman-PC-Native-Setup.exe
; The player supplies their own copy of the game: the Seaman (USA) Dreamcast disc image (.gdi or .cue with its track files).
; Setup has the game build its disc folder from that (Seaman.exe --import, src/import.c).
; Silent install: Seaman-PC-Native-Setup.exe /VERYSILENT /GAMECOPY="C:\path\Seaman (USA).gdi"

#define AppName "Seaman - PC native"
#define AppVersion "1.0"

[Setup]
AppId={{5BBDF300-BE4A-4689-B5C0-DDDD205DC85D}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=kingzmanh
DefaultDirName={autopf}\Seaman - PC native
DefaultGroupName=Seaman - PC native
; the game keeps its saves in its own folder, so it is installed for the current user (a folder it can write to)
PrivilegesRequired=lowest
; a disc image behind a folder junction must be readable (setup runs without administrator rights)
RedirectionGuard=no
OutputBaseFilename=Seaman-PC-Native-Setup
SetupIconFile=..\icon\seaman.ico
UninstallDisplayIcon={app}\Seaman.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
; the disc is copied into the game folder
ExtraDiskSpaceRequired=1041936672

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "..\build\Seaman.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\SDL3.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Seaman"; Filename: "{app}\Seaman.exe"
Name: "{group}\Read me"; Filename: "{app}\README.md"
Name: "{group}\Uninstall"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Seaman"; Filename: "{app}\Seaman.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Seaman.exe"; Description: "Play Seaman now"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; built from your disc; the save folder ({app}\save) is the player's and stays
Type: filesandordirs; Name: "{app}\disc"
Type: files; Name: "{app}\seaman.log"

[Code]
var
  CopyPage: TInputFileWizardPage;

function InitializeSetup: Boolean;
begin
  Result := True;
  { a silent install must be told where the game is, or it stops here }
  if WizardSilent and not FileExists(ExpandConstant('{param:GAMECOPY|}')) then begin
    Log('Silent install needs /GAMECOPY= (the Seaman disc image).');
    Result := False;
  end;
end;

procedure InitializeWizard;
begin
  CopyPage := CreateInputFilePage(wpSelectDir,
    'Your copy of the game',
    'The game runs from your own Seaman Dreamcast disc.',
    'Pick the disc image of Seaman (USA): the .gdi or the .cue, with its track files next to it.' + #13#10 +
    'Setup copies it into the game folder (about 1 GB), so the image is never needed again.');
  CopyPage.Add('Disc image:', 'Seaman Dreamcast disc (*.gdi;*.cue)|*.gdi;*.cue|All files|*.*', '.gdi');
  CopyPage.Values[0] := ExpandConstant('{param:GAMECOPY|}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = CopyPage.ID) and not FileExists(CopyPage.Values[0]) then begin
    MsgBox('Please pick your Seaman (USA) Dreamcast disc image (.gdi or .cue).', mbError, MB_OK);
    Result := False;
  end;
end;

function ImportError(Code: Integer): String;
begin
  case Code of
    2: Result := 'That file could not be read as a Dreamcast disc image.';
    3: Result := 'That is not the Dreamcast disc of Seaman (USA).';
    4: Result := 'The game folder could not be written (is the disk full?).';
    5: Result := 'One of the image''s track files is missing. Keep the .gdi or .cue together with its track files.';
  else
    Result := 'The game could not be copied (error ' + IntToStr(Code) + ').';
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App: String;
begin
  if CurStep = ssPostInstall then begin
    App := ExpandConstant('{app}');
    Log('Game copy: [' + CopyPage.Values[0] + ']');
    WizardForm.StatusLabel.Caption := 'Building the game folder from your disc...';
    if not Exec(App + '\Seaman.exe', '--import "' + CopyPage.Values[0] + '"',
                App, SW_HIDE, ewWaitUntilTerminated, Code) then
      Code := -1;
    Log('Import result: ' + IntToStr(Code));
    if Code <> 0 then
      SuppressibleMsgBox(ImportError(Code) + #13#10 + '(details in seaman.log)' + #13#10 +
             'The game will ask for your disc again when it starts.', mbError, MB_OK, IDOK);
  end;
end;
