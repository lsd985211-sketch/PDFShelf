"""Run with python -B tests/open_mode.py [path to a release PdfShelf.exe]."""
import sys, tempfile, json, hashlib, shutil
from pathlib import Path
import pymupdf
fixture=tempfile.TemporaryDirectory()
base=Path(fixture.name)
a,b,copy=base/'a'/'sample.pdf',base/'b'/'sample.pdf',base/'copy.pdf'
for count,path in enumerate((a,b),3):
    path.parent.mkdir()
    with pymupdf.open() as doc:
        for i in range(count):
            doc.new_page().insert_text((40,80),f"Book {count} Page {i+1}")
        doc.save(path)
ident=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
# Shelf groups are sorted by content key after identification.
if ident(a)>ident(b):
    aa,bb=a.read_bytes(),b.read_bytes()
    a.write_bytes(bb)
    b.write_bytes(aa)
shutil.copyfile(a,copy)
sys.argv.insert(1,str(a))
import desktop_harness as lab
from desktop_harness import *
release=len(sys.argv)>2
if release: lab.exe=Path(sys.argv[2]).resolve(strict=True)
profile=Path(temp.name)/'CellBookViewer'
profile.mkdir()
shelfFile=profile/'shelf-v1.json'
shelfFile.write_text(json.dumps([str(a),str(b)]),'utf8')
prefs=profile/'preferences-v1.json'
initial=dict(version=1,auto=False,remember=True,eyeCare=True,extra='keep')
prefs.write_text(json.dumps(initial),'utf8')
def saved():return json.loads(prefs.read_text('utf8'))
def modes():return saved().get('maximizedBooks',{})
def shelf():
    global sw,box
    p=run()
    sw=wait(lambda:window('PDFShelf.NativeShelf'),'shelf')
    box=wait(lambda:g.GetDlgItem(sw,102))
    wait(lambda:g.IsWindowVisible(box),'option')
    assert g.GetWindowText(box)=='以最大化窗口打开'
    return p
def check(v):
    wait(lambda:g.IsWindowVisible(box) and g.IsWindowEnabled(box),'box ready')
    assert send(box,240)==int(v),(saved(),send(box,240))
def close(h,p=None):
    g.PostMessage(h,c.WM_CLOSE,0,0)
    wait(lambda:not g.IsWindow(h),'close')
    if p:assert p.wait(8)==0
def context(v,row=False):
    point=xy(g.GetClientRect(sw)[2]-80,80)
    if row:
        scale=ctypes.windll.user32.GetDpiForWindow(sw)/96
        point=xy(round(110*scale),round(240*scale))
    g.PostMessage(sw,516,2,point)
    g.PostMessage(sw,517,0,point)
    m=wait(lambda:window('#32768'),'menu')
    hm=send(m,0x01e1)
    state=ctypes.windll.user32.GetMenuState(hm,102,0)
    assert state!=-1 and not state&3 and bool(state&8)==v,state
    for _ in range(4):
        g.PostMessage(m,256,c.VK_DOWN,0)
        time.sleep(.05)
    g.PostMessage(m,256,c.VK_RETURN,0)
    wait(lambda:not window('#32768'))
    wait(lambda:send(box,240)==int(not v) and g.IsWindowVisible(box),'changed')
def mode(h,maximized):
    def matches():
        style=g.GetWindowLong(h,c.GWL_STYLE)&0xffffffff
        if maximized:return ctypes.windll.user32.IsZoomed(h) and style&c.WS_CAPTION==c.WS_CAPTION and not style&c.WS_POPUP
        return bool(style&c.WS_POPUP) and not style&c.WS_CAPTION and not ctypes.windll.user32.IsZoomed(h)
    wait(matches,'window style')
    if not release:wait(lambda:q(h,22)==int(not maximized) and q(h,61),'render')
    time.sleep(.2)
    print('maximized' if maximized else 'fullscreen',g.GetWindowRect(h),g.GetClientRect(h),flush=True)
    assert matches()
def reader(maximized):
    h=wait(lambda:window('PDFShelf.Reader'),'reader')
    mode(h,maximized)
    return h
try:
    p=shelf()
    check(False)
    _,_,bw,bh=g.GetClientRect(box)
    send(box,513,1,xy(bw//2,bh//2))
    send(box,514,0,xy(bw//2,bh//2))
    check(True)
    assert modes()=={ident(a):True}
    assert not window('PDFShelf.Reader')
    key(sw,c.VK_DOWN)
    check(False)
    key(sw,c.VK_UP)
    check(True)
    context(False,True)
    assert modes()=={ident(a):True,ident(b):True}
    context(True)
    assert modes()=={ident(a):True}
    key(sw,c.VK_UP)
    check(True)
    edit=g.GetDlgItem(sw,101)
    g.SendMessage(edit,12,0,'no such title')
    wait(lambda:not g.IsWindowVisible(box))
    g.SendMessage(edit,12,0,'')
    check(True)
    close(sw,p)
    print('PASS checkbox, same title, right-click another row, cover, empty search',flush=True)
    p=shelf()
    check(True)
    key(sw,c.VK_RETURN)
    h=reader(True)
    assert p.wait(8)==0
    if not release:
        key(h,c.VK_TAB)
        pt=wait(lambda:q(h,67,10),'reader options')
        g.PostMessage(h,513,1,pt)
        g.PostMessage(h,514,0,pt)
        menu=wait(lambda:window('#32768'),'options')
        for vk in [c.VK_DOWN,c.VK_DOWN,c.VK_RETURN]:
            g.PostMessage(menu,256,vk,0)
            time.sleep(.05)
        wait(lambda:not window('#32768') and saved().get('eyeCareBooks')=={ident(a):False},'save book preference')
        assert saved()['eyeCare']
        initial['eyeCareBooks']={ident(a):False}
        assert modes()=={ident(a):True}
    key(h,c.VK_SPACE)
    mode(h,False)
    assert modes()=={ident(a):True}
    close(h)
    # A normal-window shortcut used to override the book preference on first show.
    p=run('--pdf',a,show=c.SW_SHOWNORMAL)
    h=reader(True)
    g.ShowWindow(h,c.SW_RESTORE)
    wait(lambda:not ctypes.windll.user32.IsZoomed(h),'manual restore')
    time.sleep(.25)
    assert not ctypes.windll.user32.IsZoomed(h)
    close(h,p)
    print('PASS shortcut startup and manual restore',flush=True)
    p=run('--pdf',copy)
    h=reader(True)
    key(h,c.VK_SPACE)
    mode(h,False)
    key(h,c.VK_SPACE)
    mode(h,True)
    close(h,p)
    p=run(str(b))
    h=reader(False)
    close(h,p)
    print('PASS reopen, identical copy, Space, other book default',flush=True)
    p=shelf()
    # The most recent book can sort to the top.
    if not send(box,240):key(sw,c.VK_DOWN)
    check(True)
    context(True)
    check(False)
    eye=g.GetDlgItem(sw,103)
    assert send(eye,240)==1
    for expected in [False,True]:
        send(eye,245)
        wait(lambda:saved()['eyeCare']==expected and send(eye,240)==int(expected))
    assert saved()==initial,saved()
    close(sw,p)
    p=run('--pdf',a,show=c.SW_SHOWNORMAL)
    close(reader(False),p)
    print('PASS cleared override, preserved other settings',flush=True)
finally:
    for h,cls,_,_ in windows():
        if cls=='#32768':g.PostMessage(h,256,c.VK_ESCAPE,0)
    for h,cls,_,_ in windows():
        if cls.startswith('PDFShelf.'):g.PostMessage(h,16,0,0)
    time.sleep(.25)

