"""Turn-by-turn recovery, cold/warm search and accumulated wheel tests on a private desktop."""
import sys, os, tempfile, hashlib, json, time
from pathlib import Path
import pymupdf, win32file
fx = tempfile.TemporaryDirectory()
doc = Path(fx.name)/'lesson.pdf'
terms = ['10^3','103','10³','10^-3','10⁻³','H₂O','5 μm','5 µm','Βeta','βeta','Café','Cafe\u0301']
with pymupdf.open() as pdf:
    for s in terms:
        page=pdf.new_page()
        page.insert_text((50,90),s,fontname='SegoeLocal',fontfile=str(Path(os.environ['WINDIR'])/'Fonts/segoeui.ttf'))
    pdf.save(doc)
sys.argv.insert(1,str(doc))
from desktop_harness import *
profile=Path(temp.name)/'CellBookViewer'
profile.mkdir()
digest=hashlib.sha256(doc.read_bytes()).hexdigest()
pos=profile/f'position-v2-{digest}.json'
bak=pos.with_suffix('.bak')
def record(p):
    return json.dumps(dict(version=2,book=digest,position=p,view=dict(z=100,u=.5)))
def start():
    global h,proc
    proc=run('--pdf',book)
    h=wait(lambda:window('PDFShelf.Reader'))
    wait(lambda:q(h,14) and q(h,61))
def close():
    g.PostMessage(h,c.WM_CLOSE,0,0)
    assert proc.wait(10)==0
def hold(path):
    return win32file.CreateFile(str(path),win32file.GENERIC_READ,0,None,win32file.OPEN_EXISTING,0,None)
for duration,move in [(.05,False),(.5,True),(3,False)]:
    pos.write_text(record(7.22),'utf8')
    bak.write_text(record(4.33),'utf8')
    lock=hold(pos)
    try:
        start()
        assert q(h,212)
        if move:q(h,55,9)
        time.sleep(duration)
    finally:lock.Close()
    wait(lambda:not q(h,212))
    assert q(h,1)==(9 if move else 7),q(h,1)
    q(h,55,8)
    close()
    assert int(json.loads(pos.read_text())['position'])==8
    print('PASS progress wait, save after unlock',duration,move)
for phase in ['cold','warm']:
    start()
    try:
        for n,delta,expect in [(1,120,110),(4,30,110),(12,10,110),(1,240,120),(2,120,120)]:
            for sign,z in [(1,expect),(-1,100)]:
                for _ in range(n):
                    send(h,c.WM_MOUSEWHEEL,(((sign*delta)&65535)<<16)|8,xy(*g.ClientToScreen(h,(450,350))))
                wait(lambda:q(h,11)==z)
                time.sleep(.09)
        q(h,25)
        ed=g.GetDlgItem(h,203)
        for word,expect in [('10^3',[1,3]),('103',[2]),('10³',[1,3]),('10^-3',[4,5]),('H2O',[6]),('5μm',[7,8]),('βeta',[9,10]),('Café',[11,12])]:
            g.SendMessage(ed,12,0,word)
            time.sleep(.15)
            wait(lambda:not q(h,24))
            result=[i+1 for i in range(12) if q(h,172,i)]
            assert result==expect,(word,result,expect)
        print('PASS zoom and scientific terms',phase)
    finally:
        send(h,256,27);time.sleep(.2);close()
