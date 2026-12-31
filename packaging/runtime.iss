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

function RuntimeFileReady(Name: String): Boolean;
var
  MS, LS: Cardinal;
begin
  Result := GetVersionNumbers(ExpandConstant('{sys}\') + Name, MS, LS);
  if Result then
    Result := ((MS shr 16) = 14) and
      (((MS and $FFFF) > 51) or (((MS and $FFFF) = 51) and ((LS shr 16) >= 36247)));
end;

function RuntimeReady: Boolean;
begin
  Result := RuntimeFileReady('msvcp140.dll') and RuntimeFileReady('vcruntime140.dll')
    and RuntimeFileReady('vcruntime140_1.dll');
end;

function FetchRuntime: String;
begin
  Result := '';
  RuntimePage.Clear;
  RuntimePage.Add(RuntimeURL, RuntimeFile, RuntimeHash);
  RuntimePage.Show;
  try
    try
      RuntimePage.Download;
    except
      if RuntimePage.AbortedByUser then
        Result := '已取消运行库下载，PDF 书架尚未安装。'
      else
        Result := '运行库下载或校验失败。' + GetExceptionMessage + #13#10 + RuntimeHelp;
    end;
  finally
    RuntimePage.Hide;
  end;
end;

function EnsureRuntime(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Params, Installer: String;
begin
  Result := '';
  if RuntimeReady then begin
    Log('VC++ x64 runtime present. No download required.');
    Exit;
  end;
  Result := FetchRuntime;
  if Result <> '' then Exit;
  Installer := ExpandConstant('{tmp}\') + RuntimeFile;
  if CompareText(GetSHA256OfFile(Installer), RuntimeHash) <> 0 then begin
    Result := '微软运行库校验失败，已停止安装。';
    Exit;
  end;
  Params := '/install /passive /norestart';
  if WizardSilent then Params := '/install /quiet /norestart';
  if not ShellExec('runas', Installer, Params, ExpandConstant('{tmp}'), SW_SHOWNORMAL,
                   ewWaitUntilTerminated, Code) then begin
    Result := '运行库安装已取消或无法启动。' + RuntimeHelp;
    Exit;
  end;
  Log(Format('VC++ setup exit code %d', [Code]));
  if Code = 3010 then begin
    NeedsRestart := True;
    Result := '请重启 Windows 后再次安装 PDF 书架。';
    Exit;
  end;
  if not RuntimeReady then
    Result := Format('未检测到可用的 x64 运行库（安装返回码 %d）。', [Code]) + RuntimeHelp;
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
