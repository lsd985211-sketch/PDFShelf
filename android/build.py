"""Standalone Android SDK build. No Gradle daemon or global SDK writes."""
import os, sys, shutil, subprocess, hashlib, zipfile, urllib.request, secrets
from pathlib import Path
ROOT=Path(__file__).resolve().parent
os.chdir(ROOT)
sdk=Path(os.environ.get('ANDROID_HOME',os.environ.get('ANDROID_SDK_ROOT','sdk')))
bt=sdk/'build-tools'/os.environ.get('BUILD_TOOLS','36.1.0')
android=sdk/'platforms'/'android-36'/'android.jar'
build=ROOT/'build'
build.mkdir(exist_ok=True)
def run(*args):
    subprocess.run([str(x) for x in args],check=True)
def tool(name):
    return bt/(name+('.exe' if os.name=='nt' else ''))
bundled=ROOT/'vendor'/'fitz-1.28.5.aar'
aar=Path(os.environ.get('FITZ_AAR',bundled if bundled.is_file() else build/bundled.name))
if not aar.exists():
    urllib.request.urlretrieve("https://maven.ghostscript.com/com/artifex/mupdf/fitz/1.28.5/fitz-1.28.5.aar",aar)
if hashlib.sha256(aar.read_bytes()).hexdigest()!='e6887a242882cdd2dce062430bb46b6727513e3eb94e222255cc1a37db7a7d8e':
    sys.exit('MuPDF SHA-256 mismatch')
with zipfile.ZipFile(aar) as z: z.extract('classes.jar',build)
out=build/'obj'
if out.exists():
    if out.resolve()!=ROOT/'build'/'obj': sys.exit('Unexpected build path')
    shutil.rmtree(out)
out.mkdir()
run(tool('aapt2'),'compile','--dir','res','-o',build/'res.zip')
run(tool('aapt2'),'link','-o',build/'base.apk','-I',android,'--manifest','AndroidManifest.xml','--java',out,'-A','assets',build/'res.zip')
run('javac','-encoding','UTF-8','-J-Duser.language=en','--release','8','-classpath',str(android)+os.pathsep+str(build/'classes.jar'),'-d',out,*Path('src').rglob('*.java'),*out.rglob('*.java'))
run('jar','cf',build/'app.jar','-C',out,'.')
run('java','-Xmx768m','-cp',bt/'lib/d8.jar','com.android.tools.r8.D8','--min-api','26','--lib',android,'--output',build,build/'app.jar',build/'classes.jar')
with zipfile.ZipFile(build/'base.apk') as base, zipfile.ZipFile(build/'packed.apk','w',zipfile.ZIP_DEFLATED) as apk,zipfile.ZipFile(aar) as z:
    def put(name,body,method=zipfile.ZIP_DEFLATED):
        apk.writestr(zipfile.ZipInfo(name,(2009,1,1,0,0,0)),body,compress_type=method)
    for info in sorted(base.infolist(),key=lambda item:item.filename):
        put(info.filename,base.read(info),info.compress_type)
    put('classes.dex',(build/'classes.dex').read_bytes())
    for name in z.namelist():
        if name.startswith('jni/') and name.endswith('.so'):
            put('lib/'+name[4:],z.read(name))
run(tool('zipalign'),'-f','4',build/'packed.apk',build/'aligned.apk')
key=Path(os.environ.get('PDFSHELF_KEY',ROOT/'.signing'))
key.mkdir(exist_ok=True)
store=key/'android.p12'
pw=key/'password'
if not store.exists() and not pw.exists():
    pw.write_text(secrets.token_hex(32),encoding='ascii')
    run('keytool','-genkeypair','-keystore',store,'-storetype','PKCS12','-storepass:file',pw,'-alias','pdfshelf','-keyalg','RSA','-keysize','3072','-validity','12000','-dname','CN=PDFShelf Android Local')
apk=build/'PDFShelf-Android-1.0.0.apk'
sign=['java','-jar',bt/'lib/apksigner.jar']
run(*sign,'sign','--v1-signing-enabled','false','--ks',store,'--ks-pass','file:'+str(pw),'--v4-signing-enabled','false','--out',apk,build/'aligned.apk')
run(*sign,'verify','--verbose','--print-certs',apk)
run(tool('zipalign'),'-c','4',apk)
print(apk,hashlib.sha256(apk.read_bytes()).hexdigest())

