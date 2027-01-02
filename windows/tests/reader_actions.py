"""Private desktop. Text and area menu actions, page-boundary badges and paper preference."""
import sys,tempfile,json,sqlite3,hashlib
from pathlib import Path
import pymupdf,win32ui
from PIL import Image
fixture=tempfile.TemporaryDirectory()
pdf=Path(fixture.name)/'test.pdf'
with pymupdf.open() as doc:
    for i in range(3):
        page=doc.new_page(width=600,height=800)
        for j in range(24):
            page.insert_text((55,100+25*j),'Sample passage for text selection. Line number %d.'%j,fontsize=14)
    doc.save(pdf)
sys.argv.insert(1,str(pdf))
from desktop_harness import *
ident=hashlib.sha256(book.read_bytes()).hexdigest()
profile=Path(temp.name)/'CellBookViewer'
profile.mkdir()
with sqlite3.connect(profile/('annotations-v1-'+ident+'.sqlite3')) as db:
    db.executescript("""CREATE TABLE identity(book TEXT PRIMARY KEY);
    CREATE TABLE notes(id TEXT PRIMARY KEY,rev TEXT,kind TEXT,color TEXT,quote TEXT,note TEXT,prefix TEXT,suffix TEXT,first INTEGER,last INTEGER,x REAL,y REAL,created REAL,updated REAL);
    CREATE TABLE parts(id TEXT REFERENCES notes(id) ON DELETE CASCADE,page INTEGER,boxes TEXT,PRIMARY KEY(page,id));
    CREATE TABLE note_stars(id TEXT PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE);""")
    db.execute('insert into identity values(?)',(ident,))
    uid='a'*32
    db.execute("insert into notes values(?,?,'highlight','gold','Sample','','','',1,2,.2,.94,1,1)",(uid,uid))
    for pg,top in [(1,.94),(2,.04)]:
        db.execute('insert into parts values(?,?,?)',(uid,pg,json.dumps([[.2,top,.5,top+.025]])))
    db.execute('insert into note_stars values(?)',(uid,))
db.close()
def snapshot():
    dc=g.GetDC(h);src=win32ui.CreateDCFromHandle(dc);dst=src.CreateCompatibleDC()
    _,_,w,v=g.GetClientRect(h)
    b=win32ui.CreateBitmap();b.CreateCompatibleBitmap(src,w,v);old=dst.SelectObject(b)
    try:
        assert ctypes.windll.user32.PrintWindow(h,dst.GetSafeHdc(),3)
        return Image.frombuffer('RGB',(w,v),b.GetBitmapBits(True),'raw','BGRX',0,1).copy()
    finally:
        dst.SelectObject(old);g.DeleteObject(b.GetHandle());dst.DeleteDC();g.ReleaseDC(h,dc)
def menu(pt,cmd,more=False):
    g.PostMessage(h,513 if more else 516,1 if more else 2,pt)
    g.PostMessage(h,514 if more else 517,0,pt)
    m=wait(lambda:window('#32768'),'popup',3)
    hm=send(m,0x01e1)
    ids=[g.GetMenuItemID(hm,i) for i in range(g.GetMenuItemCount(hm))]
    print('menu',ids,flush=True)
    if cmd:
        i=ids.index(cmd)
        g.PostMessage(m,256,c.VK_DOWN,0)
        time.sleep(.045)
        for j in range(i):
            g.PostMessage(m,256,c.VK_DOWN,0);time.sleep(.035)
    g.PostMessage(m,256,c.VK_RETURN if cmd else c.VK_ESCAPE,0)
    wait(lambda:not window('#32768'),'close',3)
    time.sleep(.15)
    return ids
def click(pt):
    send(h,513,1,pt);send(h,514,0,pt);time.sleep(.12)
def shutdown():
    if window('#32768'):
        g.PostMessage(window('#32768'),256,c.VK_ESCAPE,0);time.sleep(.12)
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
def start():
    global h,p
    p=run('--pdf',book)
    h=wait(lambda:window('PDFShelf.Reader'))
    wait(lambda:q(h,14) and q(h,61) and q(h,9)>=2)
    q(h,114,0)
start()
try:
    left,pw=q(h,50),q(h,51)
    def pt(x,y):return xy(left+round(pw*x/600),round(pw*y/600))
    orig=q(h,12)
    a,b=pt(59,95),pt(100,95)
    send(h,513,1,a);wait(lambda:q(h,7),'hold',1.5)
    assert q(h,8)==1
    send(h,512,1,b)
    assert q(h,8)==6,q(h,8)
    assert menu(b,701)==[701,700,703,704,708,705]
    send(h,514,0,b)
    wait(lambda:q(h,157) and q(h,2) and not q(h,24),'search selection')
    assert q(h,5)==72 and q(h,12)==orig and not q(h,7),(q(h,5),q(h,12))
    key(g.GetDlgItem(h,203),27);wait(lambda:not q(h,157) and q(h,61))
    send(h,513,1,b);send(h,512,1,a);send(h,514,0,a)
    click(wait(lambda:q(h,118,24)))
    wait(lambda:q(h,5)==72 and not q(h,24),'reverse selection')
    key(g.GetDlgItem(h,203),27);wait(lambda:not q(h,157) and q(h,61))
    q(h,27)
    drag(h,180,190,335,312)
    assert not q(h,118,24)
    assert menu(xy(225,221),0)==[700,702,706,707,708,705]
    assert 702 not in menu(xy(460,410),0)
    key(h,27)
    assert 701 not in menu(xy(200,190),0)
    print('PASS held right click, reverse palette, area and page commands')
    q(h,103,8300)
    wait(lambda:q(h,61) and q(h,19)>=2 and q(h,155,0),'boundary')
    time.sleep(.15)
    assert not q(h,155,1),'duplicate star'
    assert q(h,155,0)>>16 > 0
    q(h,55,1)
    wait(lambda:q(h,61) and q(h,155,0),'second page')
    assert not q(h,155,1)
    print('PASS one cross-page star, still reachable on page 2')
    normal=snapshot()
    white=(left+pw//2,round(pw*.1))
    assert normal.getpixel(white)==(255,255,255)
    key(h,c.VK_TAB)
    menu(q(h,67,10),510,True)
    green=snapshot()
    assert green.getpixel(white)==(223,239,219),green.getpixel(white)
    settings=json.loads((profile/'preferences-v1.json').read_text())
    assert not settings.get('eyeCare') and list(settings['eyeCareBooks'].values())==[True]
finally:shutdown()
start()
try:
    assert snapshot().getpixel(white)==(223,239,219)
    q(h,25)
    menu(q(h,68,25),510,True)
    assert snapshot().getpixel(white)==(255,255,255)
    menu(q(h,68,25),512,True)
    assert 'eyeCareBooks' not in json.loads((profile/'preferences-v1.json').read_text())
    print('PASS paper RGB, persisted on reopen and reset via search menu')
finally:shutdown()

# Visibility is a window-local preference. Check rendered pixels, not just flags.
def more(cmd):
    if not q(h,4):key(h,c.VK_TAB)
    ids=menu(wait(lambda:q(h,67,10)),cmd,True)
    if q(h,4):key(h,27)
    return ids
def settled():
    wait(lambda:q(h,61) and q(h,19) and not q(h,63))
    time.sleep(.1)
def area(button):
    q(h,27);drag(h,200,150,435,235)
    click(wait(lambda:q(h,118,button)))
    assert q(h,7)
    click(q(h,118,28))
    settled()
def textmark(button):
    send(h,513,1,a);send(h,512,1,b);send(h,514,0,b)
    wait(lambda:q(h,118,button))
    lt,rb=q(h,120),q(h,121)
    box=(lt&65535,lt>>16,rb&65535,(rb>>16)+4)
    if button==21:click(q(h,118,13))
    click(q(h,118,button))
    assert q(h,7)
    click(q(h,118,28));settled()
    return box
def editarea(pt,filled):
    unit=q(h,144,100)/100
    assert 710 in menu(pt,710)
    e=wait(lambda:window('PDFShelf.NoteEditor'))
    _,_,W,H=g.GetClientRect(e)
    for x,y in [(round((100 if filled else 180)*unit),round(58*unit)),(W-round(54*unit),H-round(30*unit))]:
        send(e,513,1,xy(x,y))
        if g.IsWindow(e):send(e,514,0,xy(x,y))
    wait(lambda:not window('PDFShelf.NoteEditor'));settled()
def fillcount():
    from contextlib import closing
    with closing(sqlite3.connect(profile/('annotations-v1-'+ident+'.sqlite3'))) as db:
        assert not db.execute('pragma foreign_key_check').fetchall()
        return db.execute('select count(*) from note_area_fills').fetchone()[0]
start()
try:
    q(h,55,0);settled()
    assert q(h,174)
    more(510)
    paper=(223,239,219)
    spot=(315,200)
    assert snapshot().getpixel(spot)==paper
    area(26)
    assert snapshot().getpixel(spot)==paper
    editarea(xy(*spot),True)
    blue=snapshot().getpixel(spot)
    assert blue[0]<paper[0]-25 and fillcount()==1,blue
    q(h,42);settled()
    assert snapshot().getpixel(spot)==paper and fillcount()==0
    q(h,42);settled()
    more(503)
    assert not q(h,174)
    box=textmark(10)
    assert q(h,174)
    marked=snapshot().crop(box)
    more(503)
    assert not q(h,174)
    from PIL import ImageChops
    assert ImageChops.difference(marked,snapshot().crop(box)).getbbox()
    textmark(21)
    assert q(h,174)
    def redline():
        return sum(n for n,(r,g,b) in snapshot().crop(box).getcolors(1000000) if r>160 and g<120 and b<130)
    assert redline()>60,redline()
    area(13)
    rose=snapshot().getpixel(spot)
    assert rose[1]<paper[1]-20 and fillcount()==1,rose
    ids=menu(xy(*spot),712)
    assert 503 not in ids and q(h,174) and snapshot().getpixel(spot)==paper and redline()>60
    assert 712 not in menu(xy(*spot),0)
    q(h,41);wait(lambda:q(h,143)==4)
    key(h,c.VK_HOME)
    px=lambda v:q(h,144,v)
    row=xy(q(h,142)-px(53),(q(h,132)>>16)+px(178))
    assert 807 in menu(row,807,True)
    key(h,27);settled()
    assert snapshot().getpixel(spot)==rose
    menu(xy(*spot),712)
    more(510)
    assert snapshot().getpixel(spot)==(255,255,255)
    more(511)
    assert snapshot().getpixel(spot)!=(255,255,255)
    more(510)
    assert snapshot().getpixel(spot)==rose
    editarea(xy(*spot),False)
    assert snapshot().getpixel(spot)==paper and fillcount()==0
    q(h,42);settled()
    assert snapshot().getpixel(spot)==rose and fillcount()==1
    print('PASS eye care, auto-reveal, individual hide, restore, outline and filled edits, undo')
    q(h,103,8300);settled()
    seam=q(h,52)
    q(h,27);drag(h,145,seam-76,310,seam+88)
    assert q(h,28)==2
    # The earlier edit remembered rose. Select blue for the cross-page pixel check.
    click(wait(lambda:q(h,118,12)))
    click(wait(lambda:q(h,118,25)))
    assert q(h,7)
    click(q(h,118,28));settled()
    points=[(230,seam-40),(230,seam+52)]
    assert all(snapshot().getpixel(pt)==blue for pt in points)
    assert q(h,155,0) and fillcount()==2
    menu(xy(*points[0]),712)
    assert all(snapshot().getpixel(pt)==paper for pt in points) and q(h,155,0)
    assert q(h,175,0) and q(h,175,1)
    with pymupdf.open(profile/'test.pdf') as doc:
        squares=[(a.colors,a.opacity) for pg in doc for a in pg.annots() if a.type[1]=='Square']
        assert len(squares)==3 and all(colors['fill'] and abs(alpha-.25)<.01 for colors,alpha in squares),squares
    assert (profile/'test.md').read_text('utf8').count('区域高亮')==2
    more(503)
    assert not q(h,174)
finally:shutdown()
start()
try:
    q(h,103,8300);settled()
    assert q(h,174) and all(snapshot().getpixel(pt)==blue for pt in points)
    print('PASS cross-page hide, export and reopen with all annotations visible')
finally:shutdown()
