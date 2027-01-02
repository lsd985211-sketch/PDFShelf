"""Measure actual page paints on an isolated desktop, from a fling to a pause.

Run without arguments, or supply a 417-page portrait PDF as a stress case.
The default fixture has one search term and a numeric footer on every page.
"""
import sys,tempfile
from pathlib import Path
import pymupdf

if len(sys.argv)==1:
    fixture=tempfile.TemporaryDirectory()
    path=Path(fixture.name)/'motion.pdf'
    with pymupdf.open() as doc:
        for i in range(417):
            page=doc.new_page(width=600,height=800)
            page.insert_text((32,50),f'needle   Chapter {i//10+1}',fontsize=18)
            page.insert_text((32,85),'\n'.join(
                f'{j+1}.  Reader page {i+1}. Sample paragraph with a small illustration.'
                for j in range(36)),fontsize=13,lineheight=1.36)
            page.draw_rect((28,58,565,63),fill=(.1,.25+(i%7)*.08,.5),color=None)
            page.insert_text((290,776),str(i+1),fontsize=12)
        doc.save(path,deflate=True)
    sys.argv.append(str(path))
from desktop_harness import *

p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
clock=time.perf_counter
def sharp():
    wait(lambda:q(h,61) and q(h,159)==q(h,12),'exact sharp frame')
def pointer(msg,y):
    send(h,msg,int(msg!=514),xy(w-6,y))
def sweep(count,delta,interval):
    global y
    widths=[]; tops=[]; ticks=[]
    seq=q(h,60)
    start=clock()
    for i in range(count):
        y+=delta
        pointer(512,y)
        end=start+(i+1)*interval
        while clock()<end:
            new=q(h,60)
            if new!=seq:
                seq=new
                ticks.append(clock())
                widths.append(q(h,65))
                tops.append(q(h,159))
            time.sleep(.002)
    assert q(h,62) and len(ticks)>=3,(len(ticks),q(h,62))
    assert all((b-a)*delta>=0 for a,b in zip(tops,tops[1:])),tops
    width=median(widths[len(widths)//2:])
    print('step',delta,'ms',round(interval*1000),'width',width,'paints',len(ticks),
          'largest gap ms',round(1000*max(b-a for a,b in zip([start]+ticks,ticks+[clock()]))))
    return width
try:
    wait(lambda:q(h,14) and q(h,61))
    assert q(h,10)==417
    _,_,w,ht=g.GetClientRect(h)
    y=round(ht*.12)
    pointer(513,y);sharp()
    anchor=q(h,12)
    unit=max(1,round(ht/1080))
    fast=sweep(48,6*unit,.008)
    medium=sweep(48,unit,.016)
    slow=sweep(21,unit,.049)
    if q(h,64)>=1200 and .7<=ht/1080<=1.4:
        assert fast<medium<=slow,(fast,medium,slow)
    assert q(h,74)
    t=clock();sharp()
    print('pause to sharp ms',round(1000*(clock()-t)))
    assert q(h,62) and q(h,65)==q(h,64)
    sweep(27,-3*unit,.012)
    pointer(514,round(ht*.12))
    sharp()
    time.sleep(.25)
    assert not q(h,62) and q(h,12)==q(h,159)==anchor
    print('PASS speed changes, pause while captured, reverse and precise release')
    assert q(h,214,1)
    y=round(ht*.12)
    pointer(513,y)
    time.sleep(.16)
    width=sweep(16,1,.074)
    assert width<=1120 and not q(h,215)
    send(h,c.WM_KILLFOCUS)
    sharp()
    assert not q(h,62) and q(h,65)==q(h,64)
    print('PASS low-memory mode and capture loss')
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(10)==0
