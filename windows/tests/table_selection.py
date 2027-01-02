"""Private desktop. Check both saved text and geometry; only synthetic data.
Run after -TestBuild. Optional arguments: recorded positions JSON and release exe.
"""
import sys, tempfile, sqlite3, json, hashlib
from pathlib import Path
from contextlib import closing
import pymupdf

fixture = tempfile.TemporaryDirectory()
sample = Path(fixture.name)/'selection.pdf'
kinds = ['grid','three','unruled','numeric','two columns','list','references','graphic','caption']
with pymupdf.open() as doc:
    for kind in kinds:
        page = doc.new_page(width=600,height=800)
        def put(x,y,s,size=11):
            page.insert_text((x,y),s,fontsize=size)
        put(45,66,'START reading here, text above the block.',14)
        put(45,225,'END resume reading here, below the block.',14)
        if kind=='caption':
            page.insert_text((170,110),'图 2-3 示意图',fontname='china-s',fontsize=10)
            page.insert_text((170,124),'箭头表示方向',fontname='china-s',fontsize=10)
            page.insert_text((48,164),'图 2-3 所示是正文',fontname='china-s',fontsize=12)
            continue
        if kind=='graphic':
            page.draw_rect((45,115,540,194))
            continue
        if kind in ('three','unruled'):put(190,106,'Table 3-1 Results')
        if kind=='references':put(45,100,'Table 2-1 shows a reference in ordinary prose.')
        if kind in ('grid','three'):
            for y in ([114,140,166,192] if kind=='grid' else [114,140,192]):
                for x in (45,210,375):page.draw_line((x,y),(x+165,y))
            if kind=='grid':
                for x in (45,210,375,540):page.draw_line((x,114),(x,192))
        for j,y in enumerate([132,158,184]):
            if kind=='references':
                put(60,y,'WORD - this is a continuous line of ordinary text.')
            elif kind=='two columns':
                put(60,y,'WORD in the left column.');put(315,y,'Text in the right column.')
            elif kind=='list':
                put(60,y,str(j+1));put(100,y,'WORD in book title');put(380,y,'edition 3')
            else:
                put(60,y,'WORD'+str(j));put(230,y,str(j+11));put(390,y,str(13*j))
    doc.save(sample)
sys.argv.insert(1,str(sample))
import desktop_harness as lab
from desktop_harness import *
record = Path(sys.argv[2]) if len(sys.argv)>2 else None
release = len(sys.argv)>3
if release: lab.exe=Path(sys.argv[3]).resolve(strict=True)
profile=Path(temp.name)/'CellBookViewer'
db=profile/('annotations-v1-'+hashlib.sha256(book.read_bytes()).hexdigest()+'.sqlite3')
buttons=json.loads(record.read_text()) if release else []
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
seq=0
def value():
    if not db.exists():return
    with closing(sqlite3.connect(db.as_uri()+'?mode=ro',uri=True)) as con:
        row=con.execute('SELECT notes.rowid,quote,boxes FROM notes JOIN parts ON notes.id=parts.id ORDER BY notes.rowid DESC LIMIT 1').fetchone()
        if row and row[0]>seq:return row
def select(a,b,ctrl=False,hold=False):
    global seq
    def point(x,y):return xy(left+int(x*scale),int(y*scale))
    flags=1|(8 if ctrl else 0)
    send(h,513,flags,point(*a))
    if hold:time.sleep(.48)
    for i in range(1,9):
        send(h,512,flags,point(*(x+(y-x)*i/8 for x,y in zip(a,b))))
        time.sleep(.012)
    send(h,514,flags-1,point(*b));time.sleep(.16)
    if release:z=buttons[seq]
    else:
        z=wait(lambda:q(h,118,28),'save button')
        buttons.append(z)
    send(h,513,1,z);send(h,514,0,z)
    seq,quote,raw=wait(value,'saved quote')
    return quote,json.loads(raw)
try:
    if release:time.sleep(.7)
    else:wait(lambda:q(h,14) and q(h,61) and q(h,9))
    left=8 if release else q(h,50)
    scale=((g.GetClientRect(h)[2]-16) if release else q(h,51))/600
    for i,kind in enumerate(kinds):
        if i:
            key(h,c.VK_RIGHT)
            if not release:wait(lambda:q(h,1)==i and q(h,61) and q(h,9) and not q(h,63))
            time.sleep(.34)
        a,b=(48,61),(167,220)
        text,boxes=select(a,b,hold=i==0)
        assert 'START' in text and 'END' in text,(kind,text)
        if kind=='caption':
            assert '示意图' not in text and '箭头' not in text and '所示' in text,(text,boxes)
            assert select(b,a)==(text,boxes)
            assert '示意图' in select((170,106),(256,121))[0]
        elif i<4 or kind=='graphic':
            assert 'WORD' not in text and 'Table' not in text and len(boxes)==2,(kind,text,boxes)
        else:
            assert text.count('WORD')==3,(kind,text)
        if kind=='grid':
            assert select(b,a)==(text,boxes)
            assert 'WORD1' in select(a,b,ctrl=True)[0]
            assert 'WORD1' in select((62,128),(397,180))[0]
            assert 'WORD1' in select(a,(397,180))[0]
        print('PASS',kind,flush=True)
    if record and not release:record.write_text(json.dumps(buttons))
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(10)==0
