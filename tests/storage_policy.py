"""Exercise the staged release's real preflight and finalizer, entirely in temp."""
from pathlib import Path
import hashlib, json, os, shutil, subprocess, sys, tempfile, time
import win32file

stage=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else Path(__file__).resolve().parents[1]/'build/release-root/dist/PdfShelf'
M=1024**2
key='a'*64
def run(folder,*args):
    subprocess.run([folder/'PdfShelf.exe',*args],cwd=folder,env=env,check=True,timeout=80)

def age(p):
    t=time.time()-96*3600
    os.utime(p,(t,t))

def browser(sub):
    folder=profile/sub/'Default/Cache/Cache_Data'
    folder.mkdir(parents=True)
    for name in ('index','data_0','data_1','data_2','data_3','f_000001'):
        p=folder/name
        p.write_bytes(bytes.fromhex('c3ca03c1' if name=='index' else 'c3ca04c1'))
        age(p)
    return folder

def make_ready():
    run(stage,'--preflight',app)
    return updates/json.loads((updates/'prepared.json').read_text('utf8'))['folder']

with tempfile.TemporaryDirectory(prefix='shelf-store-') as work:
    local=Path(work)
    app=local/'Programs/PDFShelf'
    profile=local/'CellBookViewer'
    updates=profile/'updates'
    profile.mkdir()
    shutil.copytree(stage,app)
    env=dict(os.environ,LOCALAPPDATA=str(local))
    run(app,'--verify-only')
    shelf=profile/'shelf-v1.json'
    shelf.write_text('[]')
    protected=[shelf,profile/('custom-cover-'+key+'.jpg'),profile/('marks-v1-'+key+'.json')]
    # These deliberately invalid files are not personal records in the preflight.
    protected[1].write_bytes(b'\xff\xd8\xff\xe0\xff\xd9')
    protected[2].write_text('[]')
    cover=protected[1]
    cover.rename(local/'cover')
    root=make_ready()
    (local/'cover').rename(cover)
    run(app,'--finish-files')
    assert (root/'retired.json').exists()
    def clone(i):
        path=updates/f'before-20240101-0000{i:02d}-abcdef01'
        shutil.copytree(root,path)
        return path
    expired,previous,pinned,unknown,damaged,wrong,locked=[clone(i) for i in range(7)]
    (pinned/'KEEP').touch()
    (unknown/'data/other.txt').write_text('keep')
    (damaged/'data/shelf-v1.json').write_text('corrupt')
    (wrong/'manifest.json').write_text('{}')
    chrome=browser('Chrome')
    edge=browser('WebView2/EBWebView')
    (chrome/'my-file').touch()
    personal=chrome.parent.parent/'Local Storage'
    personal.mkdir()
    (personal/'keep').touch()
    protected.extend([personal/'keep',profile/'page-cache-v2-do-not-remove.bin',profile/'pdfjs-not-mine.json',
        profile/('glance-v1-'+key+'-1.bin'),profile/('find-v2-'+key+'.json'),profile/('layout-v1-'+key+'.bin')])
    for p in protected[4:]: p.write_text('not cache')
    stale=profile/('find-v2-'+'b'*64+'.json')
    stale.write_text('["lesson"]')
    alias=profile/('find-v2-'+'c'*64+'.json')
    alias.hardlink_to(stale)
    legacy=profile/('page-cache-v2-'+key+'-2.bin')
    legacy.write_bytes(b'1-2-3-4:5\n\xff\xd8\xff')
    cover.rename(local/'cover')
    fresh=make_ready()
    (local/'cover').rename(cover)
    before={p:p.read_bytes() for p in protected}
    assert expired.exists() and legacy.exists()
    # A pending link transaction suspends rotation. The original rollback point
    # and the new point may be in the same second, so use explicit older fixtures.
    (updates/'current.json').write_text('{"result":"retry"}')
    with (edge/'data_2').open('rb'):
        run(app,'--finish-files')
    assert expired.exists() and not legacy.exists() and stale.exists() and alias.exists()
    assert (edge/'index').exists() and (chrome/'index').exists()
    (updates/'current.json').write_text('{"result":"done"}')
    (chrome/'my-file').unlink()
    (chrome/'index').touch()
    alias.unlink()
    # Pin the two original points so only the two clean fixtures participate.
    (root/'KEEP').touch()
    (fresh/'KEEP').touch()
    cover.rename(local/'cover')
    last=make_ready()
    (local/'cover').rename(cover)
    with (locked/'app/PdfShelf.exe').open('rb'):
        run(app,'--finish-files')
    assert last.exists() and previous.exists() and not expired.exists()
    assert all(p.exists() for p in (pinned,unknown,damaged,wrong,locked,root,fresh))
    assert (chrome/'index').exists() and not list(edge.iterdir()) and not stale.exists()
    assert all(p.read_bytes()==v for p,v in before.items())
    print('PASS verified rotation, pin, unknown, corrupt, sharing, retry, stale/cache signatures, hardlinks and user content')
