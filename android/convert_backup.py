"""Convert a PDFShelf 2.4.1 manual backup folder. Never opens a live profile."""
from pathlib import Path
import sys, sqlite3, json, re, hashlib, zipfile, tempfile, shutil, argparse, contextlib

def need(condition, error):
    if not condition:
        raise ValueError(error)
def digest(b):
    return hashlib.sha256(b).hexdigest()
def convert(src,out):
    src=Path(src).resolve(strict=True)
    out=Path(out).resolve()
    need(not out.is_relative_to(src) and not out.exists(),"请指定备份目录外的新文件名")
    man=json.loads((src/'manifest.json').read_text(encoding='utf-8-sig'))
    need(man.get('format')==1,'需要电脑版手动备份目录及 manifest.json')
    data=[]; used=set(); total=0
    def view(pos,source):
        zoom=max(1,min(3,source.get("z",100)/100))
        center=source.get("u",0.5)
        need(0<=center<=1,"水平位置异常")
        return dict(pos=pos,zoom=zoom,pan=max(0,min(1-1/zoom,center-0.5/zoom)))
    def add(book,uid,value):
        need(len(json.dumps(value,ensure_ascii=False))<=250000,'单条笔记过大')
        data.append(dict(book=book,id=uid,value=value))
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        dest=Path(tmp)/'new.zip'
        with zipfile.ZipFile(dest,'w',zipfile.ZIP_DEFLATED) as z:
            for name,meta in man['files'].items():
                m=re.fullmatch(r'(position-v2|marks-v1|annotations-v1)-([0-9a-f]{64})\.(json|sqlite3)',name)
                if not m:continue
                kind,book,ext=m.groups()
                path=src/name
                need(path.resolve(strict=True).parent==src and not path.is_symlink(),'不支持链接')
                with path.open('rb') as f:
                    need(hashlib.file_digest(f,'sha256').hexdigest()==meta['sha256'],name+' 校验失败')
                if kind=='position-v2':
                    x=json.loads(path.read_text(encoding='utf-8-sig'))
                    need(x['book']==book and x['version']==2 and 0<=x['position']<1000000,'进度与原书不符')
                    add(book,'view',view(x['position'],x.get('view') or {}))
                elif kind=='marks-v1':
                    for mark in json.loads(path.read_text(encoding='utf-8-sig')):
                        need(mark['book']==book and 0<=mark['p']<1000000,'书签与原书不符')
                        uid='m-'+digest(mark['id'].encode())
                        add(book,uid,dict(id=uid,kind='mark',note=mark['name'],**view(mark['p'],mark)))
                else:
                    with contextlib.closing(sqlite3.connect(path.as_uri()+'?mode=ro&immutable=1',uri=True)) as db:
                        db.execute('PRAGMA trusted_schema=OFF')
                        db.execute('PRAGMA query_only=ON')
                        need(db.execute('PRAGMA quick_check').fetchone()==('ok',),'数据库异常')
                        need(db.execute('select book from identity').fetchall()==[(book,)],'笔记与原书不符')
                        tables={x[0] for x in db.execute("select name from sqlite_master where type='table'")}
                        stars={x[0] for x in db.execute("select id from note_stars")} if 'note_stars' in tables else set()
                        fills={x[0] for x in db.execute("select id from note_area_fills")} if 'note_area_fills' in tables else set()
                        for ident,typ,color,quote,note in db.execute("select id,kind,color,quote,note from notes order by updated"):
                            uid='n-'+digest(ident.encode())
                            parts=[]
                            for p,items in db.execute("select page,boxes from parts where id=? order by page",(ident,)):
                                boxes=json.loads(items)
                                need(1<=p<=1000000 and 0<len(boxes)<=5000 and all(0<=x<r<=1 and 0<=y<b<=1 for x,y,r,b in boxes),'批注范围异常')
                                parts.append(dict(page=p-1,boxes=boxes))
                            need(0<len(parts)<=100 and typ in ('line','highlight','area'),'批注类型或范围异常')
                            photos=[]
                            if 'photos' in tables:
                                for (raw,) in db.execute('select data from photos where id=? order by slot',(ident,)):
                                    ph=digest(raw);photos.append(ph)
                                    if ph not in used:
                                        total+=len(raw)
                                        need(len(used)<5000 and len(raw)<=12<<20 and total<=512<<20,'图片超过原型容量')
                                        used.add(ph);z.writestr('photos/'+ph,raw)
                            add(book,uid,dict(id=uid,kind=typ,color=color,quote=quote or '',note=note or '',parts=parts,photos=photos,star=ident in stars,filled=ident in fills))
            need(data,'备份中没有可转换的记录')
            raw=json.dumps(dict(format=1,items=data),ensure_ascii=False,separators=(',',':'),allow_nan=False).encode()
            need(len(raw)<=16<<20,'记录总量超过 16 MiB')
            z.writestr('records.json',raw);z.writestr('sha256.txt',digest(raw))
        with out.open('xb') as f,dest.open('rb') as source:shutil.copyfileobj(source,f)
    return len(data)
if __name__=='__main__':
    parser=argparse.ArgumentParser(description="把手动备份转换为安卓阅读记录包")
    parser.add_argument("backup",help="含 manifest.json 的备份目录")
    parser.add_argument("output",help="新建的 zip 路径")
    args=parser.parse_args()
    print("转换完成，共",convert(args.backup,args.output),"条记录")
