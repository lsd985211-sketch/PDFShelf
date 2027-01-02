"""Exercise the Inno runtime checks on an x64 host with a working VC++ installation.

Set PDFSHELF_ISCC to Inno Setup 7 ISCC.exe and run
    python -B tests/runtime_check.py PATH_TO_VERIFIED_VC_REDIST_X64_EXE
See BUILD.md for the matching offline package. The tests run in a temporary
folder, without elevation. Downloads and OS installation are disabled.
"""
from pathlib import Path
import os,hashlib,subprocess,re,tempfile,shutil,sys
scratch=tempfile.TemporaryDirectory(prefix='PDFShelfRuntime-')
root=Path(scratch.name)
source=(Path(__file__).resolve().parents[1]/'packaging/runtime.iss').read_text('utf8')
package=root/'VC_redist.x64.exe'
shutil.copyfile(sys.argv[1],package)
assert hashlib.sha256(package.read_bytes()).hexdigest() == re.search(r"RuntimeHash = '(.*?)'",source)[1]
hdr=r'''[Setup]
AppName=PDFShelfRuntimeTests
AppVersion=1.0
PrivilegesRequired=lowest
Uninstallable=no
CreateAppDir=no
SetupArchitecture=x64
ArchitecturesAllowed=x64compatible
OutputDir=.
OutputBaseFilename=TestRuntime
Compression=none
[Code]
var
  Scenario, Attempts: Integer;
  ReadyAfter: Boolean;
  ActualAction: String;
'''
source=source.replace('function RuntimeReady: Boolean;', 'function RealRuntimeReady: Boolean;')
source=source.replace('function RegisteredRuntime: Int64;', '''function RuntimeReady: Boolean;
begin
  if Scenario=0 then Result := RealRuntimeReady else Result := ReadyAfter;
end;
function RegisteredRuntime: Int64;''')
source=source.replace("  Key := 'SOFTWARE", """  if Scenario=2 then begin Result := PackVersionComponents(14,52,37025,0); Exit; end;
  if Scenario=3 then begin Result := PackVersionComponents(14,60,1,0); Exit; end;
  if Scenario<>0 then Exit;
  Key := 'SOFTWARE""")
source=source[:source.index('var Params: String;')]+'''begin
  Attempts := Attempts + 1;
  ActualAction := Action;
  Result := True; Code := 0;
  case Scenario of
    1,2: ReadyAfter := True;
    4: Code := 3010;
    5: Code := 1641;
    6: Code := 1618;
    7: Code := 1602;
    8: begin Code := 1223; Result := False; end;
    9: begin Code := 1638; ReadyAfter := True; end;
    10: Code := 1638;
    11: Code := 0;
    12: Code := -2147023294;
  end;
end;

'''+source[source.index('function RuntimeAttempt'):]
source=source[:source.index('{ The upgrade process')]
assert source.count('RuntimePage.Download;')==1
source=source.replace('RuntimePage.Download;', "RaiseException('Unexpected download');")
assert 'ShellExec' not in source and "RunRuntime(Installer, Action, Code)" in source
tests=r'''
procedure Check(OK: Boolean; S: String);
begin
 if not OK then RaiseException('TEST FAILED ' + S);
 Log('RTEST PASS ' + S);
end;
function PrepareToInstall(var NeedsRestart: Boolean): String;
var Restart: Boolean; S: String; I: Integer;
begin
  Result := '';
  Scenario:=0;
  Check(RealRuntimeReady,'real x64 DLLs load');
  Check(not RuntimeFileReady('no-such-runtime-test.dll'),'missing file rejected');
  Check(not ValidPackage(ExpandConstant('{srcexe}')),'unverified package rejected');
  Check(RegisteredRuntime>0,'x64 registry');
  for I:=0 to 12 do begin
    Scenario:=I; Attempts:=0; Restart:=False; ReadyAfter:=False; ActualAction:='';
    S:=EnsureRuntime(Restart);
    Log('RTEST scenario ' + IntToStr(I) + ' ' + ActualAction + ' ' + S);
    Check((S='') = ((I=0) or (I=1) or (I=2) or (I=9)),'flow '+IntToStr(I));
    Check(Restart=((I=4) or (I=5)), 'restart '+IntToStr(I));
    if (I=0) or (I=3) then Check(Attempts=0,'no install '+IntToStr(I))
    else begin
      Check(Attempts=1,'one attempt '+IntToStr(I));
      Check((ActualAction='/repair')=(I=2),'repair '+IntToStr(I));
    end;
  end;
  Log('RTEST COMPLETE');
end;
'''
path=root/'test-runtime.iss'
path.write_text(hdr+source+tests,encoding='utf-8-sig')
subprocess.run([os.environ['PDFSHELF_ISCC'],'--quiet',path],check=True)
log=root/'runtime-test.log'
result=subprocess.run([root/'TestRuntime.exe','/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/LOG='+str(log)],timeout=90)
data=log.read_text(encoding='utf-8-sig',errors='replace')
for l in data.splitlines():
    if 'RTEST scenario' in l or 'FAILED' in l:print(l)
print('exit',result.returncode,'checks',data.count('RTEST PASS'))
assert result.returncode==0 and 'RTEST COMPLETE' in data
