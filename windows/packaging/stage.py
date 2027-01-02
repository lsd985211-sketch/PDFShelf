"""Stage the Windows application, write release.json and optionally build the installer.

Usage: python packaging/stage.py [--no-build] [--no-installer]
Build output: build/release-root/{dist/PdfShelf, out/PDFShelf-Setup-2.5.0-win-x64.exe}
"""
import hashlib, json, os, shutil, subprocess, sys
from pathlib import Path

here = Path(__file__).resolve().parent
ws = here.parent
build = ws / 'build'
root = build / 'release-root'
dist = root / 'dist' / 'PdfShelf'

if '--no-build' not in sys.argv:
    subprocess.run(['pwsh', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(build / 'build.ps1')], cwd=ws, check=True)

if root.exists():
    shutil.rmtree(root)
(dist / 'assets').mkdir(parents=True)
(dist / 'Notices').mkdir(parents=True)

def copy(src, rel):
    dst = dist / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)

copy(build / 'release' / 'PdfShelf.exe', 'PdfShelf.exe')
copy(ws / 'third_party/bin/mupdfcpp64.dll', 'mupdfcpp64.dll')
copy(ws / 'LICENSE' if (ws / 'LICENSE').exists() else ws.parent / 'LICENSE', 'LICENSE.txt')
copy(ws / 'BUILD.md', 'Notices/BUILD.md')
shutil.copytree(ws / 'notices', dist / 'Notices/MuPDF')
for ico in ('pdf-shelf.ico', 'pdf-reader.ico'):
    copy(ws / 'assets' / ico, Path('assets') / ico)
copy(ws / 'third_party' / 'licenses' / 'MuPDF-COPYING.txt', Path('Notices') / 'MuPDF-COPYING.txt')

copy(ws / 'deps/pdfium.dll', 'pdfium.dll')
shutil.copytree(ws / 'deps/pdfium-notices', dist / 'Notices/PDFium')
copy(here / '使用说明.txt', '使用说明.txt')

files = {}
for p in sorted(dist.rglob('*')):
    if p.is_file() and p.name != 'release.json':
        files[str(p.relative_to(dist))] = hashlib.sha256(p.read_bytes()).hexdigest()
(dist / 'release.json').write_text(json.dumps(dict(version='2.5.0', files=files), ensure_ascii=False, indent=2), encoding='utf8')
print('staged', len(files) + 1, 'files ->', dist)

if '--no-installer' not in sys.argv:
    iscc = Path(os.environ.get('PDFSHELF_ISCC', str(Path(os.environ['LOCALAPPDATA']) / 'Programs' / 'Inno Setup 7' / 'ISCC.exe')))
    if not iscc.is_file():
        raise SystemExit('ISCC.exe not found: ' + str(iscc))
    subprocess.run([str(iscc), '--quiet', '--define=ReleaseRoot=' + str(root), str(here / 'setup.iss')], check=True)
    out = root / 'out' / 'PDFShelf-Setup-2.5.0-win-x64.exe'
    print('installer ->', out, out.stat().st_size)
