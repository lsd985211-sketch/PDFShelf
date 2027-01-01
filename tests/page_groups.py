"""Regression tests for multi-term page grouping and rank navigation."""
import sys,tempfile,hashlib,json
from pathlib import Path
import pymupdf as fitz
lab=tempfile.TemporaryDirectory(prefix='PageGroups-')
fixture=Path(lab.name)/'fixture.pdf'
cached=Path(sys.argv[2]) if len(sys.argv)>2 else None
with fitz.open() as d:
    count=417 if cached else 6
    for i in range(count):
        page=d.new_page(width=600,height=800)
        if not cached:
            lines=[
                ['Alpha first. Beta second. Alpha again. Beta fourth.'],
                ['Alpha only.'],
                ['Alpha first. A short gap. Beta far.'],
                ['Alpha first. '+('long gap '*6)+'. Beta far.'],
                ['Alpha first.', 'Beta after a section break.'],
                ['Beta and Alpha in one sentence.']
            ][i]
            for j,line in enumerate(lines):
                page.insert_text((25,90+100*j),line,fontsize=11)
    d.save(fixture)
out=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else None
sys.argv[1:]=[str(fixture)]
from desktop_harness import *
import win32ui,json
from PIL import Image
def val(i,x=0):return q(h,i,x)
def px(x):return val(144,x)
def click(pt):
    send(h,513,1,pt);send(h,514,0,pt);time.sleep(.12)
def coords(z):return z&65535,(z>>16)&65535
def shot(name):
    dc=g.GetDC(h);s=win32ui.CreateDCFromHandle(dc);m=s.CreateCompatibleDC()
    _,_,w,v=g.GetClientRect(h)
    b=win32ui.CreateBitmap();b.CreateCompatibleBitmap(s,w,v);old=m.SelectObject(b)
    try:
        assert ctypes.windll.user32.PrintWindow(h,m.GetSafeHdc(),3)
        im=Image.frombuffer('RGB',(w,v),b.GetBitmapBits(True),'raw','BGRX',0,1)
        card=im.crop((0,val(33),val(142)+10,min(v,px(615))))
        if out:card.save(out/(name+'.png'))
        assert dict((color,count) for count,color in card.getcolors(1<<20)).get((255,217,118),0)>60
    finally:m.SelectObject(old);g.DeleteObject(b.GetHandle());m.DeleteDC();g.ReleaseDC(h,dc)
def enter(i,text):
    ctrl=g.GetDlgItem(h,i)
    assert ctrl
    g.SendMessage(ctrl,12,0,text)
    time.sleep(.08)
def find(text,n):
    enter(203,text)
    wait(lambda:not val(24),'scan')
    assert val(5)==n,(text,val(5),n)
def scope(mode):
    click(xy(val(142)-px([254,175,96][mode]),val(33)+px(32)))
    wait(lambda:val(165)==mode and not val(24),'scope')

if cached:
    profile=Path(temp.name)/'CellBookViewer'
    profile.mkdir(exist_ok=True)
    digest=hashlib.sha256(fixture.read_bytes()).hexdigest()
    (profile/('find-v3-'+digest+'.json')).write_bytes(cached.read_bytes())
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
try:
    wait(lambda:val(14) and val(9) and val(61),'ready')
    val(25)
    enter(203,'间隙连接 紧密连接' if cached else 'Alpha Beta')
    wait(lambda:not val(24),'scan')
    key(g.GetDlgItem(h,203),c.VK_RETURN)
    click(val(68,20))
    scope(2)
    time.sleep(.25)
    groups=[tuple(val(field,i) for field in (176,177,178,179)) for i in range(val(5))]
    print('rank ranges, context, omission',groups,flush=True)
    shot('page-cache' if cached else 'page-groups')
    if cached:
        assert val(5)==9 and val(172,239)==7 and val(172,256)==2
        assert groups[:2]==[(1,2,1,0),(1,2,1,1)]
        assert groups[2][:2]==(3,4)
        assert groups[7][:2]==(8,8) and groups[8][:2]==(9,9)
        key(h,c.VK_END)
        shot('page-cache-end')
        assert val(139)==8
        for _ in range(8):key(h,c.VK_UP)
        assert val(139)==0
        scope(1)
        assert val(5)==0
    else:
        assert val(5)==11 and val(172,1)==0
        assert groups[0][:2]==(1,2) and groups[3][:2]==(3,4)
        assert groups[4][:2]==(5,6) and groups[5][-1]==1
        assert all(groups[i][:2]==(i+1,i+1) for i in range(6,11))
        wait(lambda:val(169,0),'geometry')
        click(xy(px(70),val(180,1)))
        wait(lambda:val(6)==1,'click second sentence')
        click(val(68,20))
        assert val(139)==1
        key(h,c.VK_DOWN)
        assert val(139)==2
        key(h,c.VK_RETURN)
        wait(lambda:val(6)==2,'keyboard third sentence')
        click(val(68,20))
        scope(1)
        assert val(5)==1 and val(164)==2
        scope(0)
        assert val(5)==12
    print('PASS', 'cache' if cached else 'synthetic')
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
