#ifndef ReleaseRoot
  #error ReleaseRoot is required
#endif
#define Exe "PdfShelf.exe"
[Setup]
AppId={{40BC776B-38A7-4EB9-978A-476CE38C63E8}
AppName=PDF 书架
AppVersion=2.4.3
VersionInfoVersion=2.4.3.0
DefaultDirName={localappdata}\Programs\PDFShelf
DefaultGroupName=PDF 书架
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=lowest
SetupArchitecture=x64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\assets\pdf-shelf.ico
UninstallDisplayIcon={app}\{#Exe}
OutputDir={#ReleaseRoot}\out
OutputBaseFilename=PDFShelf-Setup-2.4.3-win-x64
ChangesAssociations=yes
CloseApplications=no
RestartApplications=no
SetupMutex=Local\PdfShelf.Setup.40BC776B38A74EB9978A476CE38C63E8
UsePreviousTasks=yes
CreateUninstallRegKey=not ExistingFilesUpdate
Uninstallable=not ExistingFilesUpdate
[Languages]
Name: "zhcn"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
[Tasks]
Name: "desktopicon"; Description: "在当前用户的桌面创建快捷方式"; GroupDescription: "快捷方式"
[Files]
Source: "{#ReleaseRoot}\dist\PdfShelf\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Check: not AssociationsOnly
[Registry]
; Register a PDF handler without changing the default or Explorer's user-managed MRU.
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF"; ValueType: string; ValueName: ""; ValueData: "PDF 文档"; Flags: uninsdeletekey; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "PDF 文档"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF\Application"; ValueType: string; ValueName: "ApplicationName"; ValueData: "PDF 书架"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF\Application"; ValueType: string; ValueName: "ApplicationIcon"; ValueData: """{app}\{#Exe}"",0"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\assets\pdf-reader.ico"",0"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\PDFShelf.PDF\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#Exe}"" --pdf ""%1"""; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\Applications\{#Exe}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "PDF 书架"; Flags: uninsdeletekey; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\Applications\{#Exe}\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\Applications\{#Exe}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#Exe}"" --pdf ""%1"""; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "PDFShelf.PDF"; ValueData: ""; Flags: uninsdeletevalue; Check: WriteAssociations
Root: HKCU; Subkey: "Software\PDFShelf\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "PDF 书架"; Flags: uninsdeletekey; Check: WriteAssociations
Root: HKCU; Subkey: "Software\PDFShelf\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "阅读、搜索和批注本地 PDF 文档"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\PDFShelf\Capabilities"; ValueType: string; ValueName: "ApplicationIcon"; ValueData: """{app}\{#Exe}"",0"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\PDFShelf\Capabilities\FileAssociations"; ValueType: string; ValueName: ".pdf"; ValueData: "PDFShelf.PDF"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "PDFShelf"; ValueData: "Software\PDFShelf\Capabilities"; Flags: uninsdeletevalue; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\PDFShelf.Read"; ValueType: string; ValueName: ""; ValueData: "用 PDF 书架阅读"; Flags: uninsdeletekey; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\PDFShelf.Read"; ValueType: string; ValueName: "Icon"; ValueData: """{app}\assets\pdf-reader.ico"""; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\PDFShelf.Read"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Single"; Check: WriteAssociations
Root: HKCU; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\PDFShelf.Read\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#Exe}"" --pdf ""%1"""; Check: WriteAssociations
[Icons]
Name: "{group}\PDF 书架"; Filename: "{app}\{#Exe}"; WorkingDir: "{app}"; Check: not ExistingFilesUpdate
Name: "{userdesktop}\PDF 书架"; Filename: "{app}\{#Exe}"; Tasks: desktopicon; WorkingDir: "{app}"; Check: NoOtherLink
[Run]
Filename: "{app}\{#Exe}"; Description: "打开 PDF 书架"; Flags: nowait postinstall skipifsilent
[Code]
#include "runtime.iss"

function AssociationsOnly: Boolean;
begin
  Result := WizardSilent and (ExpandConstant('{param:ASSOCIATIONSONLY|0}') = '1');
end;

function WriteAssociations: Boolean;
begin
  Result := AssociationsOnly or not (WizardSilent and (ExpandConstant('{param:FILESUPDATE|0}') = '1'));
end;

function ExistingFilesUpdate: Boolean;
begin
  Result := AssociationsOnly or (WizardSilent and (ExpandConstant('{param:FILESUPDATE|0}') = '1'));
end;

var
  UpdateGuard: THandle;
function NewGuard(Attributes: NativeInt; Manual, Initial: Boolean; Name: String): THandle;
  external 'CreateEventW@kernel32.dll stdcall';
function DropGuard(EventHandle: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';
procedure ReleaseGuard;
begin
  if UpdateGuard <> 0 then begin
    DropGuard(UpdateGuard);
    UpdateGuard := 0;
  end;
end;
function PrepareToInstall(var NeedsRestart: Boolean): String;
var Code, Choice: Integer; Staged, Action, Detail: String; Lines: TArrayOfString;
    CanClose: Boolean;
    GuardName: String;
begin
  Result := '';
  if ExistingFilesUpdate and (not FileExists(ExpandConstant('{app}\PdfShelf.exe')) or not FileExists(ExpandConstant('{app}\unins000.dat'))) then begin
    Result := '仅支持更新已安装的 PDF 书架。';
    Exit;
  end;
  Result := EnsureRuntime(NeedsRestart);
  if Result <> '' then Exit;
  if AssociationsOnly then begin
    { Leave running windows intact when repairing the exact same installed release. }
    Result := '仅可为已安装的同一版本修复打开方式。';
    if CompareText(GetSHA256OfFile(ExpandConstant('{app}\PdfShelf.exe')), '{#GetSHA256OfFile(ReleaseRoot + "\dist\PdfShelf\PdfShelf.exe")}') <> 0 then Exit;
    if CompareText(GetSHA256OfFile(ExpandConstant('{app}\release.json')), '{#GetSHA256OfFile(ReleaseRoot + "\dist\PdfShelf\release.json")}') <> 0 then Exit;
    if Exec(ExpandConstant('{app}\PdfShelf.exe'), '--verify-only', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code) and (Code = 0) then Result := '';
    Exit;
  end;
  if FileExists(ExpandConstant('{app}\PdfShelf.exe')) then begin
    ReleaseGuard;
    GuardName := Lowercase(ExpandConstant('{app}'));
    StringChangeEx(GuardName, '\', '|', True);
    UpdateGuard := NewGuard(0, True, True, 'Local\PDFShelf.Update.' + GuardName);
    if UpdateGuard = 0 then begin Result := '无法保护正在升级的应用，请重试。'; Exit; end;
    try
    Staged := ExpandConstant('{tmp}\') + '{app}';
    try
      ExtractTemporaryFiles('{app}\*');
      Action := '--preflight';
      CanClose := WizardSilent and (ExpandConstant('{param:CLOSEPDFSHELF|0}') = '1');
      repeat
        Result := '新版程序校验失败或无法启动，原安装未被覆盖。请检查安装包。';
        if not Exec(Staged + '\PdfShelf.exe', Action + ' "' + ExpandConstant('{app}') + '"', Staged, SW_HIDE, ewWaitUntilTerminated, Code) then Exit;
        Log(Format('PDFShelf %s returned %d', [Action, Code]));
        if Code = 0 then begin Result := ''; Exit; end;
        if (Code < 20) or (Code > 25) then Exit;
        if not LoadStringsFromFile(Staged + '\preflight.txt', Lines) then Exit;
        if GetArrayLength(Lines) = 0 then Exit;
        Detail := Lines[0];
        Result := Detail;
        if Code >= 23 then Exit;
        Action := '--preflight';
        if WizardSilent then begin
          if (Code <> 20) or not CanClose then Exit;
          CanClose := False;
          Action := '--preflight-close';
        end else if Code = 20 then begin
          Choice := TaskDialogMsgBox('PDF 书架正在使用中', Detail, mbConfirmation,
            MB_YESNOCANCEL, ['保存并关闭，继续升级', '我已手动关闭，重新检测', '暂不升级'], 0);
          if Choice = IDYES then Action := '--preflight-close'
          else if Choice <> IDNO then begin Result := '已暂停升级，原程序和阅读数据未被覆盖。'; Exit; end;
        end else begin
          if TaskDialogMsgBox('请先处理程序占用', Detail, mbInformation,
              MB_RETRYCANCEL, ['重新检测', '暂不升级'], 0) <> IDRETRY then Exit;
        end;
      until False;
    except
      Log(GetExceptionMessage);
      Result := '无法解压升级检查文件，请检查安装包、临时目录和磁盘空间。';
    end;
    finally
      if Result <> '' then ReleaseGuard;
    end;
  end;
end;

var
  UpgradeFailed: Boolean;
function GetCustomSetupExitCode: Integer;
begin
  if UpgradeFailed then Result := 12 else Result := 0;
end;

procedure CurStepChanged(Step: TSetupStep);
var Code: Integer; Verify: String;
begin
  if Step = ssPostInstall then begin
    Verify := '--upgrade';
    if ExistingFilesUpdate then Verify := '--finish-files';
    if AssociationsOnly then Verify := '--verify-only';
    if not Exec(ExpandConstant('{app}\PdfShelf.exe'), Verify, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code) or (Code <> 0) then begin
      UpgradeFailed := True;
      Log('PDF Shelf upgrade verification or maintenance incomplete');
      SuppressibleMsgBox('升级核验或入口维护未完成。请核对安装文件，或从书架管理菜单重试入口更新。',mbError,MB_OK,IDOK);
    end else if not AssociationsOnly then RetireBundledRuntime;
    ReleaseGuard;
  end;
end;

procedure DeinitializeSetup;
begin
  ReleaseGuard;
end;

function NoOtherLink: Boolean;
begin
  Result := (not ExistingFilesUpdate) and not FileExists(ExpandConstant('{userdesktop}\PDF 书架.lnk'));
end;
