"""Inspect the signed APK and verify its assets and native libraries."""
from pathlib import Path
from zipfile import ZipFile
import hashlib,subprocess,os,sys,struct
root=Path(__file__).resolve().parents[1]
apk=Path(sys.argv[1]) if len(sys.argv)>1 else root/'build'/'PDFShelf-Android-1.1.0.apk'
bt=Path(os.environ['ANDROID_HOME'])/'build-tools'/os.environ.get('BUILD_TOOLS','36.1.0')
suffix='.exe' if os.name=='nt' else ''
def check(*args):
    return subprocess.check_output(args).decode('utf-8')
check('java','-jar',bt/'lib/apksigner.jar','verify','--verbose',apk)
check(bt/('zipalign'+suffix),'-c','4',apk)
manifest=check(bt/('aapt2'+suffix),'dump','badging',apk)
assert "name='cn.pdfshelf.reader.Main'" in manifest and "minSdkVersion:'26'" in manifest
assert "versionCode='7'" in manifest and "versionName='1.1.0'" in manifest
assert 'uses-permission:' not in manifest
src=root/'src/cn/pdfshelf/reader'
import re
codes=re.findall(r'\b(?:IMPORT|BACKUP|RESTORE|PDF|MD|PHOTO|FOLDER|SAVE_IMAGE)=(\d+)',(src/'Main.java').read_text(encoding='utf8')+(src/'PictureDialog.java').read_text(encoding='utf8'))
assert len(codes)==len(set(codes))==8, 'file picker request code collision'
for action in ['SEND','SEND_MULTIPLE','VIEW']:
    assert 'android.intent.action.'+action+'"' in (root/'AndroidManifest.xml').read_text()
aarpath=Path(os.environ.get('FITZ_AAR',root/'vendor'/'fitz-1.28.5.aar'))
if not aarpath.is_file():aarpath=root/'build'/'fitz-1.28.5.aar'
with ZipFile(apk) as z,ZipFile(aarpath) as aar:
    assert z.testzip() is None and len(z.namelist())==len(set(z.namelist()))
    for f in (root/'assets').rglob('*'):
        if f.is_file():assert z.read(f.relative_to(root).as_posix())==f.read_bytes()
    for abi in ['arm64-v8a','armeabi-v7a','x86','x86_64']:
        assert z.read('lib/'+abi+'/libmupdf_java.so')==aar.read('jni/'+abi+'/libmupdf_java.so')
        so=z.read('lib/'+abi+'/libmupdf_java.so')
        wide=abi in ('arm64-v8a','x86_64')
        assert so[:5]==b'\x7fELF'+bytes([2 if wide else 1])
        machine={'arm64-v8a':183,'armeabi-v7a':40,'x86':3,'x86_64':62}[abi]
        assert struct.unpack_from('<H',so,18)[0]==machine
        base=struct.unpack_from('<Q' if wide else '<I',so,32 if wide else 28)[0]
        size,num=struct.unpack_from('<HH',so,54 if wide else 42)
        loads=[]
        for index in range(num):
            hdr=struct.unpack_from('<IIQQQQQQ' if wide else '<8I',so,base+index*size)
            if hdr[0]==1:
                offset,addr=hdr[2:4] if wide else hdr[1:3]
                alignment=16384 if wide else 4096
                assert hdr[-1]>=alignment and offset%alignment==addr%alignment
                loads.append(hdr[-1])
        assert loads
        print(abi,'ELF LOAD alignment',min(loads))
    dex=z.read('classes.dex')
    for cls in ('Main','ChapterTree','Rail','Paging','PreviewWorker','Engine','Reader','Library','PageIndex','Search','Selection','Figure','PictureDialog','ImageClip','PageNumbers','JumpDialog'):
        assert ('Lcn/pdfshelf/reader/'+cls+';').encode() in dex
    assert b'sample.pdf' in dex
    assert not any(n.endswith(('.p12','.keystore','password')) for n in z.namelist())
print("Package checks passed",hashlib.sha256(apk.read_bytes()).hexdigest())
