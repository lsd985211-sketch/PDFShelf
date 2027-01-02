"""Private-desktop annotation color regression. Supply a JSON path to record
coordinates with the diagnostic build. Append a release exe to replay them."""
import sys,tempfile,json,sqlite3,hashlib,io
from pathlib import Path
from contextlib import closing
import pymupdf,win32ui
from PIL import Image

fixture=tempfile.TemporaryDirectory()
books=[]
for i in range(2):
    path=Path(fixture.name)/f'{i}.pdf'
    with pymupdf.open() as doc:
        page=doc.new_page(width=600,height=800)
        for y in range(70,250,30):
            page.insert_text((48,y),f'Color memory selection test {i}.',fontsize=16)
        png=io.BytesIO()
        Image.new('RGB',(800,250),(31,120,135)).save(png,format='PNG')
        page.insert_image((300,60,540,135),stream=png.getvalue())
        doc.save(path)
    books.append(path)
sys.argv.insert(1,str(books[0]))
import desktop_harness as lab
from desktop_harness import *
record=Path(sys.argv[2]) if len(sys.argv)>2 else None
release=len(sys.argv)>3
if release:lab.exe=Path(sys.argv[3]).resolve(strict=True)
coords=json.loads(record.read_text()) if release else {}
profile=Path(temp.name)/'CellBookViewer'
profile.mkdir()
prefs=profile/'preferences-v1.json'
original=dict(version=1,auto=False,remember=True,eyeCare=False,unknown={'keep':123},maximizedBooks={'test':True})
prefs.write_text(json.dumps(original),'utf8')
def data(): return json.loads(prefs.read_text('utf8'))
def rows():
    if not db.exists():return []
    with closing(sqlite3.connect(db.as_uri()+'?mode=ro',uri=True)) as con:
        return con.execute('select kind,color,note from notes order by rowid').fetchall()
def launch(i):
    global p,h,db,scale
    db=profile/('annotations-v1-'+hashlib.sha256(books[i].read_bytes()).hexdigest()+'.sqlite3')
    p=run('--pdf',books[i])
    h=wait(lambda:window('PDFShelf.Reader'))
    scale=ctypes.windll.user32.GetDpiForWindow(h)/96
    if release:time.sleep(.65)
    else:
        wait(lambda:q(h,14) and q(h,61) and q(h,9))
        coords['left']=q(h,50)
        coords['pw']=q(h,51)
def close():
    for win,cls,_,pid in windows():
        if pid!=p.pid:continue
        if cls=='#32768':g.PostMessage(win,256,27,0)
        if cls=='PDFShelf.NoteEditor':g.PostMessage(win,16,0,0)
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
def click(win,pt):
    send(win,513,1,pt);send(win,514,0,pt);time.sleep(.08)
def post(pt,right=False):
    g.PostMessage(h,516 if right else 513,2 if right else 1,pt)
    g.PostMessage(h,517 if right else 514,0,pt)
def menu(cmd):
    m=wait(lambda:window('#32768'),'popup')
    hm=send(m,0x1e1)
    ids=[g.GetMenuItemID(hm,i) for i in range(g.GetMenuItemCount(hm))]
    assert cmd in ids,ids
    for _ in range(ids.index(cmd)+1):
        g.PostMessage(m,256,c.VK_DOWN,0);time.sleep(.04)
    g.PostMessage(m,256,c.VK_RETURN,0)
    wait(lambda:not window('#32768'))
    time.sleep(.1)
def point(i):
    name=f'{case}/{i}'
    if not release:coords[name]=wait(lambda:q(h,118,i),'palette '+name)
    return coords[name]
def pixel(x):return round(x*coords['pw']/600)
def select(line=0):
    global case
    case=str(line)
    if line=='area':
        key(h,c.VK_F6)
        if not release:coords['more']=wait(lambda:q(h,67,10))
        post(coords['more'])
        menu(501)
        drag(h,220,160,410,238)
    else:
        y=pixel(63+30*line)
        drag(h,coords['left']+pixel(52),y,coords['left']+pixel(181),y)
    time.sleep(.10)
    for i in (10,11,12,13,22,28):point(i)
def ring(win,points,expected):
    # Check the actual white outline, not only the stored preference.
    dc=g.GetDC(win)
    s=win32ui.CreateDCFromHandle(dc)
    m=s.CreateCompatibleDC()
    w,v=g.GetClientRect(win)[2:]
    b=win32ui.CreateBitmap();b.CreateCompatibleBitmap(s,w,v)
    old=m.SelectObject(b)
    try:
        assert ctypes.windll.user32.PrintWindow(win,m.GetSafeHdc(),3)
        im=Image.frombuffer('RGB',(w,v),b.GetBitmapBits(True),'raw','BGRX',0,1)
        count=[]
        for pt in points:
            x,y=pt&65535,pt>>16
            r=round(15*scale)
            count.append(sum(n for n,rgb in im.crop((x-r,y-r,x+r,y+r)).getcolors(65536) if rgb==(236,240,245)))
        assert count[expected]>30 and count.index(max(count))==expected,(count,expected)
    finally:
        m.SelectObject(old);g.DeleteObject(b.GetHandle());m.DeleteDC();g.ReleaseDC(win,dc)
def palette(expected):ring(h,[point(i) for i in range(10,14)],expected)
def edit(expected,new,text):
    ed=wait(lambda:window('PDFShelf.NoteEditor'),'editor')
    field=wait(lambda:g.GetDlgItem(ed,501))
    time.sleep(.15)
    pts=[xy(round((77+i*38)*scale),round(27*scale)) for i in range(4)]
    ring(ed,pts,expected)
    if new!=expected:click(ed,pts[new])
    if text is None:
        g.PostMessage(ed,16,0,0)
        confirm=wait(lambda:window('#32770'))
        g.PostMessage(confirm,273,6,0)
    else:
        g.SendMessage(field,12,0,text)
        w,v=g.GetClientRect(ed)[2:]
        g.PostMessage(ed,513,1,xy(w-round(55*scale),v-round(30*scale)))
    wait(lambda:not window('PDFShelf.NoteEditor') and g.IsWindowEnabled(h),'editor closed')
    time.sleep(.18)
launch(0)
try:
    select();palette(0)
    click(h,point(11));key(h,27)
    assert data()==original and not rows()
    select();palette(0);click(h,point(11));click(h,point(28))
    assert rows()==[('highlight','mint','')]
    select(1);palette(1)
    post(point(22));edit(1,3,None)
    key(h,27)
    assert data()['textMarkColor']=='mint' and len(rows())==1
    select(1);palette(1);post(point(22));edit(1,3,'memo')
    assert rows()[-1]==('highlight','rose','memo')
    select(2);palette(3);click(h,point(21));click(h,point(28))
    assert rows()[-1]==('line','rose','')
    select('area');palette(2);click(h,point(11));click(h,point(28))
    assert rows()[-1]==('area','mint','')
    post(xy(coords['left']+pixel(410),pixel(100)),True);menu(722);edit(1,0,'figure')
    assert rows()[-1]==('area','gold','figure')
    post(xy(coords['left']+pixel(80),pixel(63)),True);menu(710);edit(1,2,'recolor')
    assert rows()[0]==('highlight','sky','recolor')
    assert data()==dict(original,textMarkColor='rose',areaMarkColor='gold'),data()
    print('PASS text, underline, draft cancel, editor, region, image, old note and unrelated preferences',flush=True)
finally:close()
launch(1)
try:
    select();palette(3);click(h,point(28))
    assert rows()==[('highlight','rose','')]
    select('area');palette(0);key(h,27)
    prefs.write_text(json.dumps(dict(data(),textMarkColor='sky',external='kept')),'utf8')
    select(1);palette(2);click(h,point(11));click(h,point(28))
    assert data()==dict(original,textMarkColor='mint',areaMarkColor='gold',external='kept')
    prefs.write_text('{"version":42}',encoding='utf8')
    select(2);click(h,point(13));click(h,point(28))
    assert data()=={'version':42} and rows()[-1]==('highlight','rose','')
    print('PASS restart, second book, external merge and incompatible preferences')
finally:close()
if record and not release:record.write_text(json.dumps(coords),'utf8')
