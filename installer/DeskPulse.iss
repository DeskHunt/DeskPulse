; DeskPulse installer script for Inno Setup 6.7+
; Build with build_installer.bat (run from the project root) or:
;   ISCC.exe /DAppVersion=1.2.5 installer\DeskPulse.iss

#ifndef AppVersion
  #define AppVersion "1.2.5"
#endif
#ifndef StageDir
  #define StageDir "..\build\installer-stage"
#endif

[Setup]
AppId={{4F47E8AF-8D03-4810-A056-93DBEBB56A41}
AppName=DeskPulse
AppVersion={#AppVersion}
AppVerName=DeskPulse {#AppVersion}
AppPublisher=DeskHunt
AppComments=Панель виджетов для рабочего стола Windows
AppCopyright=Copyright (C) 2026 DeskHunt
VersionInfoVersion={#AppVersion}.0
VersionInfoCompany=DeskHunt
VersionInfoDescription=DeskPulse Setup
VersionInfoProductName=DeskPulse
VersionInfoProductVersion={#AppVersion}
DefaultDirName={localappdata}\Programs\DeskPulse
DefaultGroupName=DeskPulse
DisableProgramGroupPage=yes
DisableDirPage=no
DisableWelcomePage=no
UsePreviousAppDir=yes
UsePreviousTasks=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
WizardStyle=modern dynamic
WizardImageFile=branding\wizard-image.png
WizardSmallImageFile=branding\wizard-small.png
SetupIconFile=..\resources\DeskPulse.ico
UninstallDisplayIcon={app}\DeskPulse.exe
UninstallDisplayName=DeskPulse
OutputDir=..\dist
OutputBaseFilename=DeskPulse_Setup
Compression=lzma2/max
SolidCompression=yes
SetupLogging=yes
CloseApplications=yes
RestartApplications=no
ChangesAssociations=no

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"

[CustomMessages]
russian.TasksGroup=Дополнительные задачи:
russian.CreateDesktopIcon=Создать ярлык на рабочем столе
russian.AutostartTask=Запускать DeskPulse при входе в Windows
russian.LaunchDeskPulse=Запустить DeskPulse

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:TasksGroup}"
Name: "autostart"; Description: "{cm:AutostartTask}"; GroupDescription: "{cm:TasksGroup}"

[Files]
Source: "{#StageDir}\DeskPulse.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\THIRD-PARTY-NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\DeskPulse\DeskPulse"; Filename: "{app}\DeskPulse.exe"; WorkingDir: "{app}"; IconFilename: "{app}\DeskPulse.exe"; IconIndex: 0; Comment: "DeskPulse"
Name: "{userprograms}\DeskPulse\Удалить DeskPulse"; Filename: "{uninstallexe}"; IconFilename: "{app}\DeskPulse.exe"; IconIndex: 0; Comment: "Удалить DeskPulse"
Name: "{userdesktop}\DeskPulse"; Filename: "{app}\DeskPulse.exe"; WorkingDir: "{app}"; IconFilename: "{app}\DeskPulse.exe"; IconIndex: 0; Comment: "DeskPulse"; Tasks: desktopicon

[Run]
Filename: "{app}\DeskPulse.exe"; Description: "{cm:LaunchDeskPulse}"; Flags: nowait postinstall skipifsilent

[Code]
const
  RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  LegacyUninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\DeskPulse';
  DeskPulseKey = 'Software\DeskPulse';

var
  DeleteUserData: Boolean;

function NormalizePath(const P: string): string;
var
  S: string;
begin
  S := Trim(P);
  while (Length(S) > 1) and (S[Length(S)] = '\') do
    Delete(S, Length(S), 1);
  Result := LowerCase(S);
end;

function IsSameOrUnder(const Path, Folder: string): Boolean;
var
  P, F: string;
begin
  P := NormalizePath(Path);
  F := NormalizePath(Folder);
  Result := (F <> '') and ((P = F) or (Copy(P, 1, Length(F) + 1) = F + '\'));
end;

function JoinPath(const Dir, Name: string): string;
begin
  Result := Dir;
  while (Length(Result) > 0) and (Result[Length(Result)] = '\') do
    Delete(Result, Length(Result), 1);
  if Result <> '' then
    Result := Result + '\';
  Result := Result + Name;
end;

function GetDownloadsDir: string;
var
  S: string;
begin
  S := '';
  RegQueryStringValue(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders',
    '{374DE290-123F-4565-9164-39C4925E467B}', S);
  if (S = '') or (Pos('%', S) > 0) then
    RegQueryStringValue(HKCU,
      'Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders',
      '{374DE290-123F-4565-9164-39C4925E467B}', S);
  if (S = '') or (Pos('%', S) > 0) then
    S := GetEnv('USERPROFILE') + '\Downloads';
  Result := S;
end;

function CheckInstallPath(const Dir: string; var ErrorMsg: string): Boolean;
begin
  Result := True;
  ErrorMsg := '';

  if Trim(Dir) = '' then begin
    ErrorMsg := 'Укажите папку для установки DeskPulse.';
    Result := False;
    Exit;
  end;

  if IsSameOrUnder(Dir, GetDownloadsDir) or
     IsSameOrUnder(Dir, GetEnv('USERPROFILE') + '\Downloads') then begin
    ErrorMsg := 'Нельзя устанавливать DeskPulse в папку загрузок. Выберите другую папку, например внутри %LOCALAPPDATA%\Programs\DeskPulse.';
    Result := False;
    Exit;
  end;

  if IsSameOrUnder(Dir, GetEnv('TEMP')) or
     IsSameOrUnder(Dir, GetEnv('TMP')) or
     IsSameOrUnder(Dir, ExpandConstant('{tmp}')) then begin
    ErrorMsg := 'Нельзя устанавливать DeskPulse во временную папку. Выберите постоянную папку, например внутри %LOCALAPPDATA%\Programs\DeskPulse.';
    Result := False;
    Exit;
  end;

  if IsSameOrUnder(Dir, ExpandConstant('{win}')) or
     IsSameOrUnder(Dir, ExpandConstant('{commonpf}')) or
     IsSameOrUnder(Dir, ExpandConstant('{commonpf32}')) or
     IsSameOrUnder(Dir, ExpandConstant('{commonappdata}')) then begin
    ErrorMsg := 'Эта папка защищена Windows. Установите DeskPulse в папку профиля пользователя (по умолчанию — %LOCALAPPDATA%\Programs\DeskPulse).';
    Result := False;
    Exit;
  end;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ErrorMsg: string;
begin
  Result := True;
  if CurPageID = wpSelectDir then begin
    if not CheckInstallPath(WizardForm.DirEdit.Text, ErrorMsg) then begin
      if not WizardSilent then
        MsgBox(ErrorMsg, mbError, MB_OK);
      Result := False;
    end;
  end;
end;

procedure StopDeskPulse;
var
  ResultCode: Integer;
begin
  Exec(ExpandConstant('{win}\System32\taskkill.exe'), '/F /IM DeskPulse.exe', '',
       SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(500);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  OldDir, AppDir, ErrorMsg: string;
begin
  Result := '';
  NeedsRestart := False;

  // Enforce the install-location rules for unattended installs as well
  // (/DIR=...): never into Downloads or a temporary folder.
  if not CheckInstallPath(ExpandConstant('{app}'), ErrorMsg) then begin
    Result := ErrorMsg;
    Exit;
  end;

  StopDeskPulse;

  // Remove the legacy (pre-Inno) C# installer registration and its artifacts
  // so Settings > Apps shows only one DeskPulse entry. User data in %APPDATA%
  // is deliberately left untouched here.
  if RegKeyExists(HKCU, LegacyUninstallKey) then begin
    OldDir := '';
    RegQueryStringValue(HKCU, LegacyUninstallKey, 'InstallLocation', OldDir);
    DeleteFile(ExpandConstant('{userdesktop}\DeskPulse.lnk'));
    DeleteFile(ExpandConstant('{userprograms}\DeskPulse.lnk'));
    if OldDir <> '' then begin
      DeleteFile(JoinPath(OldDir, 'uninstall.exe'));
      AppDir := ExpandConstant('{app}');
      if NormalizePath(OldDir) <> NormalizePath(AppDir) then begin
        DeleteFile(JoinPath(OldDir, 'DeskPulse.exe'));
        RemoveDir(OldDir);
      end;
    end;
    RegDeleteKeyIncludingSubkeys(HKCU, LegacyUninstallKey);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ExeQuoted: string;
begin
  if CurStep = ssPostInstall then begin
    ExeQuoted := '"' + ExpandConstant('{app}\DeskPulse.exe') + '"';
    if WizardIsTaskSelected('autostart') then begin
      RegWriteStringValue(HKCU, RunKey, 'DeskPulse', ExeQuoted);
      RegDeleteValue(HKCU, RunKey, 'DynamicIsland');
      RegWriteDWordValue(HKCU, DeskPulseKey, 'AutostartChoice', 1);
    end else begin
      RegDeleteValue(HKCU, RunKey, 'DeskPulse');
      RegDeleteValue(HKCU, RunKey, 'DynamicIsland');
      RegWriteDWordValue(HKCU, DeskPulseKey, 'AutostartChoice', 0);
    end;
  end;
end;

function InitializeUninstall(): Boolean;
var
  Answer: Integer;
  ClearParam: string;
begin
  Result := True;
  DeleteUserData := False;

  if UninstallSilent then begin
    // Silent uninstall keeps user data unless /CLEARDATA=1 was passed.
    ClearParam := ExpandConstant('{param:CLEARDATA|0}');
    DeleteUserData := (ClearParam <> '') and (ClearParam <> '0');
  end else begin
    Answer := MsgBox(
      'Удалить также пользовательские настройки и данные DeskPulse?' + #13#10 + #13#10 +
      'Да — будут удалены папки:' + #13#10 +
      '  %APPDATA%\DeskPulse' + #13#10 +
      '  %APPDATA%\DynamicIsland (устаревшая папка)' + #13#10 + #13#10 +
      'Нет — будут удалены только программа, ярлыки и записи реестра.' + #13#10 +
      'Настройки и данные сохранятся.',
      mbConfirmation, MB_YESNO or MB_DEFBUTTON2);
    DeleteUserData := (Answer = IDYES);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    StopDeskPulse;
  end else if CurUninstallStep = usPostUninstall then begin
    RegDeleteValue(HKCU, RunKey, 'DeskPulse');
    RegDeleteValue(HKCU, RunKey, 'DynamicIsland');
    RegDeleteValue(HKCU, DeskPulseKey, 'AutostartChoice');
    RegDeleteKeyIfEmpty(HKCU, DeskPulseKey);
    RegDeleteKeyIncludingSubkeys(HKCU, LegacyUninstallKey);
    if DeleteUserData then begin
      DelTree(ExpandConstant('{userappdata}\DeskPulse'), True, True, True);
      DelTree(ExpandConstant('{userappdata}\DynamicIsland'), True, True, True);
    end;
  end;
end;
