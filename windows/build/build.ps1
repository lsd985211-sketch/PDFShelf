param([switch]$TestBuild, [switch]$DebugBuild)
$ErrorActionPreference = 'Stop'
$ws = Split-Path -Parent $PSScriptRoot
Set-Location $ws
$zig = $env:ZIG_EXE
if (!$zig) { $zig = (Get-Command zig.exe -ErrorAction Stop).Source }
if ((& $zig version) -ne '0.14.1') { throw 'Set ZIG_EXE to Zig 0.14.1' }
$flavor = if ($TestBuild) {'test'} else {'release'}
$bin = Join-Path $PSScriptRoot $flavor
New-Item -ItemType Directory -Force $bin | Out-Null
python build\gen_def.py "$bin\mupdf.def"
if ($LASTEXITCODE) { throw 'Export scan failed' }
& $zig dlltool -m i386:x86-64 -d "$bin\mupdf.def" -l "$bin\mupdf.lib"
if ($LASTEXITCODE) { throw 'Import library failed' }
& $zig rc /fo "$bin\app.res" build\app.rc
if ($LASTEXITCODE) { throw 'Resource compilation failed' }
$srcs = Get-ChildItem (Join-Path $ws 'src\*.cpp') | ForEach-Object { $_.FullName }
$out = Join-Path $bin 'PdfShelf.exe'
$opt = if ($DebugBuild) {'-O0'} else {'-O2'}
$extra = @()
if ($TestBuild) { $extra += '-DPDFSHELF_TEST' }
if (!$DebugBuild) { $extra += '-s' }
& $zig c++ -target x86_64-windows-gnu -std=c++20 $opt -DUNICODE -D_UNICODE -municode '-Wl,--subsystem,windows' @extra -I (Join-Path $ws 'src') -I (Join-Path $ws 'third_party\mupdf\include') @srcs -o $out "$bin\mupdf.lib" "$bin\app.res" -lole32 -loleaut32 -luuid -lwindowscodecs -lgdi32 -luser32 -lshell32 -lshlwapi -lversion -lbcrypt -lcomctl32 -lmsimg32 -ldwmapi -ladvapi32 -lcomdlg32 -loleacc
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
foreach ($dll in 'mupdfcpp64.dll') {
    Copy-Item (Join-Path $ws "third_party\bin\$dll") (Join-Path $bin $dll) -Force
}
New-Item -ItemType Directory -Force -Path (Join-Path $bin 'assets') | Out-Null
Copy-Item (Join-Path $ws 'assets\*') (Join-Path $bin 'assets') -Force
Copy-Item (Join-Path $ws 'deps\pdfium.dll') (Join-Path $bin 'pdfium.dll') -Force
"built $out"
