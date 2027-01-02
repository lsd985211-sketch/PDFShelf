"""Regression for locked notes, retry, filter ordering and stale callbacks."""
import sys, tempfile, json, hashlib, time, sqlite3, contextlib, win32file
from pathlib import Path
import pymupdf
fixture=tempfile.TemporaryDirectory()
pdf=Path(fixture.name)/'study.pdf'
with pymupdf.open() as f:
    for i in range(120):
        f.new_page().insert_text((55,88),f'Lesson {i}')
    f.save(pdf)
sys.argv.insert(1,str(pdf))
from desktop_harness import *

def seed(prof,doc,n):
 digest=hashlib.sha256(doc.read_bytes()).hexdigest()
 db=prof/('annotations-v1-'+digest+'.sqlite3')
 with contextlib.closing(sqlite3.connect(db)) as conn:
  conn.executescript('''
CREATE TABLE identity(book TEXT PRIMARY KEY);
CREATE TABLE notes(id TEXT PRIMARY KEY, rev TEXT NOT NULL, kind TEXT, color TEXT, quote TEXT, note TEXT, prefix TEXT, suffix TEXT, first INTEGER, last INTEGER, x REAL, y REAL, created REAL, updated REAL);
CREATE TABLE parts(id TEXT REFERENCES notes(id) ON DELETE CASCADE, page INTEGER, boxes TEXT NOT NULL, PRIMARY KEY(page,id));
CREATE INDEX by_note ON parts(id,page);
CREATE TABLE photos(id TEXT REFERENCES notes(id) ON DELETE CASCADE, digest TEXT, slot INTEGER, ext TEXT, size INTEGER, data BLOB NOT NULL, thumb BLOB NOT NULL, frames INTEGER NOT NULL DEFAULT 1, PRIMARY KEY(id,digest));
CREATE TABLE note_stars(id TEXT PRIMARY KEY REFERENCES notes(id) ON DELETE CASCADE);
''')
  conn.execute('insert into identity values(?)',(digest,))
  for i in range(n):
   idx=f'{i+1:032x}'
   page=1+i%120
   extra='marker' if i%10==0 else 'ordinary'
   text='the cell unit '+extra+' '+str(i+1)+' 细胞结构 蛋白质转运功能。'
   if i==0 and n>=100: end=3;text='unique spanning sample'
   else:end=page
   conn.execute('insert into notes values (?,?,?,?,?,?,?,?,?,?,?,?,?,?)',(idx,idx,'highlight','gold','sample',text,'','',page,end,.1,.68,i+100,i+100))
   for k in range(page,end+1):conn.execute('insert into parts values (?,?,?)',(idx,k,'[[0.1,0.68,0.2,0.69]]'))
   if i%10==0:conn.execute('insert into note_stars values(?)',(idx,))
  conn.commit()
 return db

prof=Path(temp.name)/'CellBookViewer'
prof.mkdir()
db=seed(prof,book,10000)
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
def until(fn,seconds=4):
    start=time.perf_counter()
    while time.perf_counter()-start<seconds:
        if fn():return round((time.perf_counter()-start)*1000,2)
        time.sleep(.002)
    raise AssertionError((windows(),q(h,20),q(h,213)))
try:
    until(lambda:q(h,14) and q(h,204))
    q(h,114,0)
    for delay,page in [(.08,6),(.5,12),(3,20)]:
        lock=win32file.CreateFile(str(db),win32file.GENERIC_READ,0,None,win32file.OPEN_EXISTING,0,None)
        try:
            q(h,55,page)
            until(lambda:q(h,1)==page and q(h,61))
            time.sleep(delay)
            assert not q(h,204)
        finally:
            lock.Close()
        ms=until(lambda:q(h,115),1)
        print('PASS highlight returned after lock',delay,ms,flush=True)
    q(h,41)
    until(lambda:q(h,210) and q(h,20)==60)
    ed=g.GetDlgItem(h,304)
    def enter(word):g.SendMessage(ed,c.WM_SETTEXT,0,word)
    with contextlib.closing(sqlite3.connect(db)) as con:
        con.execute('begin exclusive')
        t=time.perf_counter()
        enter('cell')
        elapsed=(time.perf_counter()-t)*1000
        time.sleep(.16)
        assert q(h,1)==20
        enter('wrong value')
        enter('unique')
        time.sleep(.32)
        con.rollback()
        until(lambda:q(h,210) and q(h,213)==1)
        print('PASS writer contention, last request wins',round(elapsed,2),flush=True)
        con.execute("update notes set note='different' where note like 'unique%'")
        con.commit()
    for word,n in [('marker',999),('unique',0),('细胞 蛋白质',9999),('ordinary',9000),('different',1)]:
        start=time.perf_counter()
        enter(word)
        until(lambda:q(h,210) and q(h,213)==n)
        print('PASS filter',word,n,round((time.perf_counter()-start)*1000,2),flush=True)
    enter('marker')
    send(h,256,27)
    time.sleep(.15)
    assert not q(h,20)
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(12)==0
