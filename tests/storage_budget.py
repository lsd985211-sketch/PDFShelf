"""Real reader on a private desktop. Optional argument selects a release exe."""
import hashlib,sys,tempfile,os,time
from pathlib import Path
import pymupdf
fx=tempfile.TemporaryDirectory()
doc=Path(fx.name)/'book.pdf'
with pymupdf.open() as pdf:
    pdf.new_page().insert_text((50,90),'Reading progress')
    pdf.save(doc)
sys.argv.insert(1,str(doc))
import desktop_harness as lab
from desktop_harness import *
if len(sys.argv)>2: lab.exe=Path(sys.argv[2]).resolve(strict=True)
profile=Path(temp.name)/'CellBookViewer'
profile.mkdir()
ident=hashlib.sha256(doc.read_bytes()).hexdigest()
M=1024**2
def index(name,i):
    path=profile/('find-v3-'+name+'.json')
    with path.open('wb') as f:
        f.write(b'["')
        for j in range(8): f.write(b'x'*M)
        f.write(b'"]')
    t=time.time()-3600+i
    os.utime(path,(t,t))
    return path
current=index(ident,-4)
locked=index('b'*64,-3)
fake=profile/('find-v3-'+'c'*64+'.json')
fake.write_text('{"keep":true}')
other=profile/'page-cache-v2-user.bin'
other.write_bytes(b'keep')
items=[index('%064x'%i,i) for i in range(31)]
def size():
    return sum(p.stat().st_size for p in profile.glob('find-v3-*.json') if p.exists())
def read():
    p=run('--pdf',book)
    h=wait(lambda:window('PDFShelf.Reader'))
    return p,h
def close(p,h):
    g.PostMessage(h,16,0,0)
    assert p.wait(15)==0
with locked.open('rb'):
    before=size()
    assert before>256*M
    p,h=read()
    try:
        wait(lambda:size()<=230*M,'bounded cache',20)
    finally: close(p,h)
    after=size()
    assert 222*M<after<=230*M and current.exists() and locked.exists() and fake.exists() and other.exists()
    assert not items[0].exists() and items[-1].exists()
p,h=read()
close(p,h)
assert size()==after
print('PASS private reader %.1f -> %.1f MiB, active/locked/non-cache preserved, stable second open'%(before/M,after/M))
