"""Private desktop. Cover in-page distance, batch boundaries and manual navigation."""
import sys, tempfile
from pathlib import Path
import pymupdf as fitz

lab = tempfile.TemporaryDirectory(prefix='ResultsFollow-')
fixture = Path(lab.name)/'fixture.pdf'
with fitz.open() as doc:
    for i in range(110):
        page = doc.new_page(width=600,height=900)
        for j,line in enumerate((135,450,765)):
            page.insert_text((65,line),f'Needle {i*3+j+1} and reference.',fontsize=15)
        if i in (42,44):
            page.insert_text((70,855 if i==42 else 45),'Sparse rank.',fontsize=15)
    doc.save(fixture)
sys.argv[1:] = [str(fixture)]
from desktop_harness import *

p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
def val(i,x=0): return q(h,i,x)
def click(pt):
    send(h,513,1,pt)
    send(h,514,0,pt)
    time.sleep(.12)
def query(s,total):
    g.SendMessage(g.GetDlgItem(h,203),12,0,s)
    key(g.GetDlgItem(h,203),c.VK_RETURN)
    wait(lambda:not val(24) and val(5)==total,'scan')
def center(rank):
    def check():
        a,b=val(185,rank),val(186,rank)
        return val(139)==rank and a>=0 and abs(a+b-(val(133)-(val(132)>>16)))<=2
    time.sleep(.24)
    print('target',rank+1,'selected',val(139)+1,'batch',val(140)+1,'card',val(185,rank),val(186,rank),'height',val(133)-(val(132)>>16),flush=True)
    assert check()
def point(pg,f):
    val(103,round((pg+f-.32*height/page_h)*10000))
    time.sleep(.2)
def wheel(x,delta):
    send(h,c.WM_MOUSEWHEEL,xy(0,delta),xy(*g.ClientToScreen(h,(x,height//2))))
    time.sleep(.45)
try:
    wait(lambda:val(14) and val(61) and val(9),'ready')
    width,height=g.GetClientRect(h)[2:]
    page_h=val(51)*1.5
    point(53,.50)
    orig=val(12)
    val(25)
    query('needle',330)
    click(val(68,20))
    center(160)
    assert val(12)==orig and ctypes.c_ssize_t(val(6)).value==-1
    assert val(176,159) and val(176,161)
    # The partial leading group and both adjacent groups must be contiguous.
    left=val(144,60)
    right=val(142)-left
    bottom=val(133)+val(144,18)
    click(xy(left,bottom))
    assert val(140)==0 and val(176,79) and not val(176,80)
    key(h,c.VK_END)
    assert val(139)==79
    key(h,c.VK_DOWN)
    assert val(139)==80 and val(140)==80
    click(xy(right,bottom))
    assert val(140)==240 and val(139)==240
    key(h,c.VK_UP)
    assert val(139)==239 and val(140)==80
    key(h,c.VK_ESCAPE)
    click(val(68,20))
    center(160)
    key(h,c.VK_UP)
    assert val(139)==159 and val(12)==orig
    wheel(100,-1200)
    manual=(val(139),val(128))
    time.sleep(.4)
    assert manual==(val(139),val(128)) and val(12)==orig
    key(h,c.VK_ESCAPE)
    click(val(68,20))
    center(160)
    wheel(width-100,-round(page_h*.35*120/min(150,height*.18)))
    center(161)
    wheel(width-100,round(page_h*.70*120/min(150,height*.18)))
    center(159)
    assert ctypes.c_ssize_t(val(6)).value==-1
    key(h,c.VK_RETURN)
    wait(lambda:val(6)==159,'rank jump')
    click(val(68,20))
    center(159)
    key(h,c.VK_ESCAPE)
    point(90,.5)
    click(val(68,20))
    center(271)
    assert val(6)==159
    point(43,.2)
    query('sparse',2)
    wait(lambda:val(139)==0,'closer previous page')
    point(43,.8)
    wait(lambda:val(139)==1,'closer following page')
    query('needle reference',330)
    center(131)
    point(0,.15)
    assert val(139)==0 and val(128)==0
    point(109,.85)
    assert val(139)==329 and val(128)==val(129)
    key(h,c.VK_ESCAPE)
    key(h,c.VK_ESCAPE)
    wait(lambda:abs(val(12)-orig)<=1,'restore')
    print('PASS opening, wheel, same page, sparse gap, manual override, jump, reopen, ends and restore')
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
