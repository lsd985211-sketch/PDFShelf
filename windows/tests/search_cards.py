"""Run on a private desktop, using the synthetic fixture created below."""
import sys,tempfile,fitz
from pathlib import Path
lab=tempfile.TemporaryDirectory(prefix='SearchCards-')
fixture=Path(lab.name)/'fixture.pdf'
with fitz.open() as d:
    for i in range(45):
        p=d.new_page(width=600,height=800)
        p.insert_text((45,100),'needle  Text selection fixture for moving the toolbar. '+str(i+1),fontsize=14)
        if i==0:
            p.insert_text((45,165),'Before. Alpha links 3.14 units to BETA, with Alpha again. After.',fontsize=14)
            p.insert_text((45,215),'细胞膜上有多种蛋白质。下一句没有它们。',fontname='china-s',fontsize=15)
            p.insert_text((45,260),'蛋白质的转运涉及膜的结构，实际研究中需要注意',fontname='china-s',fontsize=15)
            p.insert_text((45,281),'这些结构的变化以及其中的细胞膜。',fontname='china-s',fontsize=15)
        if i==1:p.insert_text((45,140),'Only Alpha. BETA is separate.',fontsize=14)
        if i==2:p.insert_text((45,140),'BETA alone.',fontsize=14)
    d.set_toc([[1,'Zebra Main unit',1],[1,'Unit second',2]])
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
for turn in range(2):
    p=run('--pdf',book)
    h=wait(lambda:window('PDFShelf.Reader'))
    try:
        wait(lambda:val(14) and val(9) and val(61),'ready')
        orig=val(12)
        val(25)
        find('  BETA　 ALPHA  beta ',4)
        assert val(165)==0 and val(173)==2
        key(g.GetDlgItem(h,203),c.VK_RETURN)
        assert val(12)==orig
        click(val(68,20))
        wait(lambda:val(164)==3 and val(169,0)==3,'marks')
        shot('english')
        scope(2)
        assert val(5)==3,val(5)
        shot('samepage')
        scope(1)
        assert val(5)==1
        scope(0)
        assert val(5)==4
        scope(1)
        find('蛋白质 细胞膜',2)
        assert val(164)==2 and val(163)>=1
        shot('chinese')
        find('细胞膜 蛋白质',2)
        find('Alpha',3)
        assert val(164)==2
        assert val(165)==0 and val(173)==1
        click(xy(val(142)-px(96),val(33)+px(32)))
        assert val(165)==0
        for sep in [' ', '  ', '\u00a0','\u2009','\u3000','\u202f','\t','\u200b']:
            find('After'+sep+'Alpha',3)
            assert val(173)==2
        find('Alpha missing-term',2)
        find('After Alpha',3)
        scope(1)
        assert val(5)==0
        scope(2)
        assert val(5)==2
        scope(1)
        find('needle',45)
        key(h,c.VK_END)
        assert val(139)==44
        key(h,c.VK_HOME)
        assert val(139)==0
        key(h,c.VK_NEXT)
        assert val(139)>0 and val(161)>=val(128)
        key(h,c.VK_HOME)
        assert val(139)==0
        for _ in range(32):send(h,256,c.VK_DOWN)
        time.sleep(.2)
        assert val(139)==32 and val(128)>0
        assert val(161)>=val(128) and val(161)+val(162)-val(128)<=val(133)-(val(132)>>16)
        key(h,c.VK_RETURN)
        wait(lambda:val(6)==32,'jump')
        key(h,c.VK_ESCAPE)
        wait(lambda:val(12)==orig and val(61) and val(9),'restore')
        raw=json.loads(next((Path(temp.name)/'CellBookViewer').glob('find-v3-*.json')).read_text('utf8'))
        assert 'Alpha links 3.14 units to BETA' in raw[0]
        key(h,c.VK_F12);wait(lambda:val(21)==2,'outline')
        enter(301,'unit Zebra');assert val(166)==1
        enter(301,'Zebra second');assert val(166)==0
        key(h,27);key(h,27)
        if turn==0:
            press(h,44)
            prompt=wait(lambda:window('PDFShelf.Prompt'))
            ed=g.GetDlgItem(prompt,100)
            g.SendMessage(ed,12,0,'Zebra Unit test')
            g.PostMessage(ed,256,c.VK_RETURN,1)
            wait(lambda:not g.IsWindow(prompt))
            val(43);enter(302,'unit Zebra');assert val(167)==1
            enter(302,'Zebra second');assert val(167)==0
            key(h,27);key(h,27)
        val(47);enter(303,'2 1');assert val(168)==2
        key(h,27);key(h,27)
        x0,pw=val(50),val(51)
        def point(x,y):return xy(x0+int(x*pw/600),int(y*pw/600))
        for area in (False,True):
            if area:val(27)
            send(h,513,1,point(68,94))
            send(h,512,1,point(170,125 if area else 94))
            wait(lambda:val(170) and val(7),'live palette')
            a,b=coords(val(170));r,t=coords(val(171))
            mx,my=(a+r)//2,(b+t)//2
            send(h,512,1,xy(mx,my));time.sleep(.12)
            l,u=coords(val(170));rr,v=coords(val(171))
            assert val(170) and not(l<=mx<=rr and u<=my<=v) and not val(118,23),(a,b,r,t,l,u,rr,v)
            send(h,514,0,xy(mx,my))
            z=wait(lambda:val(118,23),'copy')
            send(h,512,0,z);time.sleep(.08)
            assert val(118,23)==z
            key(h,27)
        if turn:
            val(27)
            height=g.GetClientRect(h)[3]
            start=val(12)
            send(h,513,1,xy(350,height-120))
            end=time.perf_counter()+.6
            j=0
            while time.perf_counter()<end:
                send(h,512,1,xy(550+j%3,height-8))
                j+=1
                time.sleep(.003)
            moved=val(12)-start
            send(h,514,0,xy(550,height-8))
            assert moved>0,'pointer traffic starved edge scrolling'
            key(h,27)
        print('PASS', 'warm' if turn else 'cold','cards, terms, scope, rank, navigation, text and area palette')
    finally:
        if val(2):key(h,27)
        if val(157):key(h,27)
        g.PostMessage(h,16,0,0)
        assert p.wait(8)==0

books=[]
for title in ('医学细胞生物学','医学影像学'):
    target=fixture.with_name(title+'.pdf')
    with fitz.open() as doc:
        doc.new_page().insert_text((40,70),str(len(books)))
        doc.save(target)
    books.append(str(target))
(Path(temp.name)/'CellBookViewer'/'shelf-v1.json').write_text(json.dumps(books),encoding='utf8')
p=run()
h=wait(lambda:window('PDFShelf.NativeShelf'))
try:
    wait(lambda:val(2)==2)
    for t,n in [('生物　医学',1),('细胞 影像',0),('医学',2)]:
        enter(101,t);assert val(2)==n,(t,val(2))
    print('PASS shelf query')
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
