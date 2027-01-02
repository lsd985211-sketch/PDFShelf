{ App-local VC++ DLLs from an older version must not mask a missing system runtime. }
const
  RuntimeURL = 'https://download.visualstudio.microsoft.com/download/pr/c5d455ba-0384-409f-a5c4-c8faba4b0205/7ACA0477C32519E54D888102ECF02495C8C05F83D61858A73BF75958DDC29835/VC_redist.x64.exe';
  RuntimeHash = '7aca0477c32519e54d888102ecf02495c8c05f83d61858a73bf75958ddc29835';
  RuntimeFile = 'VC_redist.x64.exe';
  RuntimeHelp = '也可从 https://aka.ms/vc14/vc_redist.x64.exe 安装或修复 x64 运行库，之后再重试。';
var
  RuntimePage: TDownloadWizardPage;

procedure InitializeWizard;
begin
  RuntimePage := CreateDownloadPage('正在准备 Microsoft Visual C++ 运行库',
    '将从微软下载并校验 x64 运行库。安装时 Windows 可能会请求管理员权限。', nil);
  RuntimePage.ShowBaseNameInsteadOfUrl := True;
end;

{ The setup process is x64. Probe System32 explicitly: a stale DLL beside
  a previous installation or a leftover registry entry is not proof. }
function LoadSystemDLL(Path: String; FileHandle: THandle; Flags: Cardinal): THandle;
  external 'LoadLibraryExW@kernel32.dll stdcall';
function ReleaseSystemDLL(Module: THandle): Boolean;
  external 'FreeLibrary@kernel32.dll stdcall';

function RuntimeFileReady(Name: String): Boolean;
var Path: String; Version: Int64; Module: THandle;
begin
  Result := False;
  Path := ExpandConstant('{sys}\') + Name;
  if not GetPackedVersion(Path, Version) then begin
    Log('VC++ x64: missing or unreadable ' + Name);
    Exit;
  end;
  if (Version < PackVersionComponents(14,51,36247,0)) or
     (Version >= PackVersionComponents(15,0,0,0)) then begin
    Log('VC++ x64: incompatible version of ' + Name);
    Exit;
  end;
  Module := LoadSystemDLL(Path, 0, $800); { LOAD_LIBRARY_SEARCH_SYSTEM32 }
  if Module = 0 then begin
    Log('VC++ x64: unable to load ' + Name);
    Exit;
  end;
  ReleaseSystemDLL(Module);
  Result := True;
end;

function RuntimeReady: Boolean;
begin
  Result := RuntimeFileReady('msvcp140.dll') and RuntimeFileReady('vcruntime140.dll')
    and RuntimeFileReady('vcruntime140_1.dll');
end;

function RegisteredRuntime: Int64;
var Key: String; Installed, Major, Minor, Bld, Rbld: Cardinal;
begin
  Result := 0;
  Key := 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64';
  if not RegQueryDWordValue(HKLM64, Key, 'Installed', Installed) or (Installed <> 1) then Exit;
  if not RegQueryDWordValue(HKLM64, Key, 'Major', Major) or
     not RegQueryDWordValue(HKLM64, Key, 'Minor', Minor) or
     not RegQueryDWordValue(HKLM64, Key, 'Bld', Bld) then Exit;
  if not RegQueryDWordValue(HKLM64, Key, 'Rbld', Rbld) then Rbld := 0;
  if (Major = 14) and (Minor <= 65535) and (Bld <= 65535) and (Rbld <= 65535) then
    Result := PackVersionComponents(Major, Minor, Bld, Rbld);
end;

function ValidPackage(Name: String): Boolean;
begin
  Result := False;
  try
    if FileExists(Name) then Result := CompareText(GetSHA256OfFile(Name), RuntimeHash) = 0;
  except
    Log('Cannot verify VC++ package: ' + GetExceptionMessage);
  end;
end;

function FetchRuntime(Installer: String; var Cancelled: Boolean): String;
var Local: String;
begin
  Result := '';
  if ValidPackage(Installer) then Exit;
  Local := ExpandConstant('{src}\') + RuntimeFile;
  if ValidPackage(Local) and CopyFile(Local, Installer, False) and ValidPackage(Installer) then begin
    Log('Using verified local VC++ package');
    Exit;
  end;
  RuntimePage.Clear;
  RuntimePage.Add(RuntimeURL, RuntimeFile, RuntimeHash);
  RuntimePage.Show;
  try
    try
      RuntimePage.Download;
    except
      Cancelled := RuntimePage.AbortedByUser;
      if Cancelled then Result := '已取消下载，原程序和阅读数据未改动。'
      else Result := '未能下载或校验微软运行库。请检查网络后重试。' + #13#10 + GetExceptionMessage;
    end;
  finally
    RuntimePage.Hide;
  end;
end;

function RunRuntime(Installer, Action: String; var Code: Integer): Boolean;
var Params: String;
begin
  Params := Action + ' /passive /norestart';
  if WizardSilent then Params := Action + ' /quiet /norestart';
  Result := ShellExec('runas', Installer, Params, ExpandConstant('{tmp}'), SW_SHOWNORMAL,
                      ewWaitUntilTerminated, Code);
end;

function RuntimeAttempt(var NeedsRestart, Cancelled: Boolean): String;
var Code: Integer; Installer, Action: String; Installed, Package: Int64;
begin
  Installer := ExpandConstant('{tmp}\') + RuntimeFile;
  Result := FetchRuntime(Installer, Cancelled);
  if Result <> '' then Exit;
  if not ValidPackage(Installer) or not GetPackedVersion(Installer, Package) then begin
    Result := '未能验证微软运行库安装包，未运行该文件。';
    Exit;
  end;
  if RuntimeReady then Exit;
  Installed := RegisteredRuntime;
  if Installed > Package then begin
    Result := '系统已登记较新版本，但组件无法加载。请在 Windows 的“已安装的应用”里修复 Microsoft Visual C++ x64，再重新检测。不会安装较旧版本。';
    Exit;
  end;
  if Installed = Package then Action := '/repair' else Action := '/install';
  Log('VC++ x64 action ' + Action);
  Code := 0;
  if not RunRuntime(Installer, Action, Code) then begin
    Cancelled := Code = 1223;
    if Cancelled then Result := '已取消管理员授权，原程序和阅读数据未改动。'
    else Result := Format('未能启动微软安装程序（%d）。', [Code]);
    Exit;
  end;
  Log(Format('VC++ setup exit code %d', [Code]));
  if (Code = 3010) or (Code = 1641) then begin
    NeedsRestart := True;
    Result := '运行库更新需要重启。请保存工作，重启 Windows 后再次运行安装包。';
    Exit;
  end;
  { A concurrent installer may have satisfied the dependency, even on 1638. }
  if RuntimeReady then Exit;
  case Code and $FFFF of
    1602, 1223: begin
      Cancelled := True;
      Result := '已取消运行库安装，原程序和阅读数据未改动。';
    end;
    1618: Result := '另一个安装程序正在运行。请等待它完成后重试。';
    1638: Result := '已有其他版本，但组件仍不可用。请修复已安装的 Microsoft Visual C++ x64 后重新检测。';
  else
    Result := Format('运行库仍未通过加载检查（微软安装程序返回 %d）。', [Code]);
  end;
end;

function EnsureRuntime(var NeedsRestart: Boolean): String;
var Cancelled: Boolean;
begin
  Result := '';
  if RuntimeReady then begin
    Log('VC++ x64 runtime present. No download required.');
    Exit;
  end;
  if not WizardSilent then
    if TaskDialogMsgBox('需要补齐 Microsoft Visual C++ x64 运行库',
      '检测到组件缺失、版本过低或无法加载。是否自动安装或修复？' + #13#10 +
      '将优先使用安装包旁已校验的运行库，否则从微软下载。Windows 可能会请求管理员授权。',
      mbConfirmation, MB_YESNO, ['自动补齐并继续', '暂不安装'], 0) <> IDYES then begin
      Result := '已暂停安装，原程序和阅读数据未改动。';
      Exit;
    end;
  repeat
    Cancelled := False;
    if RuntimeReady then begin Result := ''; Exit; end;
    Result := RuntimeAttempt(NeedsRestart, Cancelled);
    if (Result = '') or Cancelled or NeedsRestart then Exit;
    Result := Result + #13#10 + RuntimeHelp;
    if WizardSilent then Exit;
    if TaskDialogMsgBox('运行库尚未就绪', Result, mbInformation,
       MB_RETRYCANCEL, ['重新检测并重试', '暂不安装'], 0) <> IDRETRY then Exit;
  until False;
end;


{ The upgrade process itself can still have the previous DLLs loaded. }
procedure RetireOldDLL(Name, OldDigest: String);
var P: String;
begin
  P := ExpandConstant('{app}\') + Name;
  if not FileExists(P) then Exit;
  try
    if CompareText(GetSHA256OfFile(P), OldDigest) = 0 then
      if not DeleteFile(P) then Log('Kept in-use runtime ' + Name);
  except
    Log('Kept unreadable runtime ' + Name);
  end;
end;

procedure RetireBundledRuntime;
begin
  if not RuntimeReady then Exit;
  RetireOldDLL('msvcp140.dll', '7c26614e1d733892c2deac7e245ce115504b1d80592dd0a01b08e3e5a55f89ca');
  RetireOldDLL('vcruntime140.dll', 'd1f4225df2cd877dbf130d5668a021dce3f94118455ff5ec952061c30afc9ce7');
  RetireOldDLL('vcruntime140_1.dll', 'a7146c08f89fe5b04541ab507cdb59ff7b44534d4ba3c668a426c6450a03434e');
end;
