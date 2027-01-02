import sys, tempfile, json, sqlite3, zipfile, hashlib
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from convert_backup import convert,digest
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp);src=root/'backup';src.mkdir()
    k='a'*64
    p=src/f'position-v2-{k}.json';p.write_text(json.dumps(dict(version=2,book=k,position=2.32,view=dict(z=200,u=.6))))
    (src/f'marks-v1-{k}.json').write_text(json.dumps([dict(book=k,id="x",name="复习",p=3.66,z=150)]))
    db=sqlite3.connect(src/f'annotations-v1-{k}.sqlite3')
    db.executescript(f"""
    create table identity(book);insert into identity values('{k}');
    create table notes(id,kind,color,quote,note,updated);
    insert into notes values('n','highlight','gold','正文','批注',1);
    create table parts(id,page,boxes);
    insert into parts values('n',2,'[[0.1,0.2,0.6,0.3]]');
    insert into parts values('n',3,'[[0.2,0.3,0.6,0.4]]');
    create table photos(id,data,slot);insert into photos values('n',x'010203',0);
    create table note_stars(id);insert into note_stars values('n');
    """)
    db.close()
    def hashes():return {f.name:dict(sha256=digest(f.read_bytes())) for f in src.iterdir()}
    (src/'manifest.json').write_text(json.dumps(dict(format=1,files=hashes())))
    before=hashes()
    assert convert(src,root/'backup.zip')==3 and hashes()==before
    with zipfile.ZipFile(root/'backup.zip') as z:
        raw=z.read('records.json');assert digest(raw)==z.read('sha256.txt').decode()
        data=json.loads(raw)['items']
        assert next(o for o in data if o['id']=='view')['value']==dict(pos=2.32,zoom=2,pan=.35)
        n=next(o for o in data if o['id'].startswith('n-'))['value']
        assert n['star'] and n['parts'][1]['page']==2 and z.read("photos/"+n['photos'][0])==bytes([1,2,3])
        assert next(o for o in data if o['id'].startswith('m-'))['value']['note']=='复习'
    try:convert(src,root/'backup.zip');raise AssertionError()
    except ValueError:pass
    p.write_text('{}')
    try:convert(src,root/'broken.zip');raise AssertionError()
    except ValueError:pass
    assert not (root/'broken.zip').exists()
    print('migration, attachments, checksum, input preservation and overwrite guards passed')
